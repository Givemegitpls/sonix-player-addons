// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon: ported to the addon API and common/store settings.
#include "arcade_scene.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/theme.h"
#include "arcade_config.h"
#include "arcade_compat.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROWS 6
#define COLS 6
#define PADDLE_Y 341
#define BALL_R 4
#define MAX_BALLS 3
#define MAX_DROPS 3
#define MAX_LIVES 5
#define BALL_LEFT 12.0f
#define BALL_RIGHT 228.0f

typedef enum {
	BRICK_NONE = 0,
	BRICK_GLASS = 1,
	BRICK_ARMOR = 2,   // 2-HP reinforced silver-rimmed brick
	BRICK_CRACKED = 3, // 1-HP damaged reinforced brick
	BRICK_PRISM = 4,   // Explosive 3x3 reef core
} brick_kind_t;

typedef enum {
	DROP_WIDE = 0,
	DROP_MULTI = 1,
	DROP_PIERCE = 2,
	DROP_LIFE = 3,
} drop_kind_t;

typedef struct {
	float x, y, vx, vy;
	bool active;
} bw_ball_t;

typedef struct {
	float x, y;
	drop_kind_t kind;
	bool active;
} bw_drop_t;

typedef struct {
	uint8_t bricks[ROWS][COLS];
	bw_ball_t balls[MAX_BALLS];
	bw_drop_t drops[MAX_DROPS];
	int remaining, wave, lives, chain;
	uint8_t stage_order[8];
	float paddle, target;
	float wide_t, pierce_t, time_s;
	bool served, lost, aiming_serve;
	bool config_dirty;
	float serve_start_x;
	// Wave checkpoint: the RNG as the current wave was racked and the score it
	// opened with. Re-racking from these rebuilds the identical reef.
	uint32_t wave_rng;
	int wave_score;
	arcade_particles_t sparks;
	uint32_t rng;
} breaker_t;

static breaker_t game;
static arcade_shell_t *shell;
static const uint16_t glass[] = {0x659c, 0x3519, 0x3d7a, 0x3478, 0x451a, 0x563b};

// 8 handcrafted symmetric reef layouts ('1'=glass, '2'=2-HP armor, 'P'=explosive prism, '.'=open)
static const char *const REEF_STAGES[8][ROWS] = {
	{
		".1111.",
		"111111",
		"11PP11",
		"111111",
		"1.11.1",
		"......",
	},
	{
		"21..12",
		"111111",
		"1P11P1",
		"112211",
		".1111.",
		"......",
	},
	{
		"..22..",
		".2112.",
		"21PP12",
		".2112.",
		"11..11",
		".1111.",
	},
	{
		"12.121",
		"12.121",
		"1P.1P1",
		"11.111",
		"22.222",
		"......",
	},
	{
		"111111",
		"1P22P1",
		"111111",
		"222222",
		".1111.",
		"......",
	},
	{
		"2P11P2",
		"121121",
		".1PP1.",
		"121121",
		"21..12",
		".1111.",
	},
	{
		"22..22",
		"122221",
		".1PP1.",
		"..22..",
		".1111.",
		"11..11",
	},
	{
		"2P22P2",
		"211112",
		"12PP21",
		"211112",
		"122221",
		".1PP1.",
	},
};

static float paddle_half_w(const breaker_t *b) { return b->wide_t > 0.0f ? 38.0f : 26.0f; }

static float ball_speed(const breaker_t *b) {
	return 142.0f + fminf(92.0f, (float)b->wave * 8.5f + (float)(32 - LV_MIN(32, b->remaining)) * 0.9f);
}

static bool particles_alive(const arcade_particles_t *p) {
	for (int i = 0; i < ARCADE_PARTICLES_MAX; i++) {
		if (p->items[i].active) return true;
	}
	return false;
}

static bool drops_alive(const breaker_t *b) {
	for (int i = 0; i < MAX_DROPS; i++) {
		if (b->drops[i].active) return true;
	}
	return false;
}

static void sync_hud(arcade_shell_t *s, const breaker_t *b) {
	if (!s || arcade_shell_state(s) == ARCADE_ST_TITLE) return;
	char lvl[32], liv[32], sub[80];
	snprintf(lvl, sizeof(lvl), "Level %d", b->wave + 1);
	snprintf(liv, sizeof(liv), "%d Lives", b->lives);
	snprintf(sub, sizeof(sub), "%s  ·  %s", lvl, liv);
	arcade_shell_set_sub_hud(s, sub);
}

static void park_single_ball(breaker_t *b) {
	memset(b->balls, 0, sizeof(b->balls));
	b->served = false;
	b->aiming_serve = false;
	b->chain = 0;
	b->balls[0] = (bw_ball_t){.x = b->paddle, .y = PADDLE_Y - 9.0f, .active = true};
}

static void rack(breaker_t *b) {
	b->wave_rng = b->rng;
	b->remaining = 0;
	memset(b->bricks, 0, sizeof(b->bricks));
	memset(b->drops, 0, sizeof(b->drops));
	if (b->wave % 8 == 0) {
		for (int i = 0; i < 8; i++) b->stage_order[i] = i;
		// Shuffle the four introductory reefs and the four armored reefs independently.
		for (int i = 0; i < 8; i++) {
			int j = i + arcade_rng_next(&b->rng) % (4 - i % 4);
			uint8_t swap = b->stage_order[i];
			b->stage_order[i] = b->stage_order[j];
			b->stage_order[j] = swap;
		}
	}
	int stage_idx = b->stage_order[b->wave % 8];
	bool mirror = arcade_rng_next(&b->rng) & 1;
	bool ng_plus = b->wave >= 8;

	for (int r = 0; r < ROWS; r++) {
		const char *line = REEF_STAGES[stage_idx][r];
		for (int c = 0; c < COLS; c++) {
			char ch = line[mirror ? COLS - 1 - c : c];
			uint8_t k = BRICK_NONE;
			if (ch == '1') k = (ng_plus && ((r + c) % 4 == 0)) ? BRICK_ARMOR : BRICK_GLASS;
			else if (ch == '2') k = BRICK_ARMOR;
			else if (ch == 'P') k = BRICK_PRISM;
			b->bricks[r][c] = k;
			if (k != BRICK_NONE) b->remaining++;
		}
	}
	// Put a prism at the first exposed brick on a side wall for an optional bank shot.
	int wall = (arcade_rng_next(&b->rng) & 1) ? COLS - 1 : 0;
	for (int r = ROWS - 1; r >= 0; r--) {
		if (b->bricks[r][wall] != BRICK_NONE) {
			b->bricks[r][wall] = BRICK_PRISM;
			break;
		}
	}
	park_single_ball(b);
}

// Wave checkpoint, one config value well under the 127-char limit:
//   breakwater_run "v1:wave,lives,score,rng,order"   e.g. "v1:9,2,4410,3141592653,30127564"
// A resumed run re-racks the wave it was on from its saved RNG, with the score
// it opened with and the lives left when the player stepped away.
static bool format_checkpoint(const breaker_t *b, char *buf, size_t len) {
	char order[9];
	for (int i = 0; i < 8; i++) order[i] = (char)('0' + b->stage_order[i]);
	order[8] = '\0';
	int n = snprintf(buf, len, "v1:%d,%d,%d,%lu,%s", b->wave, b->lives, b->wave_score, (unsigned long)b->wave_rng,
					 order);
	return n > 0 && (size_t)n < len;
}

static bool parse_checkpoint(const char *p, breaker_t *b) {
	int wave, lives, score, used = -1;
	unsigned long rng;
	char order[9];
	if (!p || strncmp(p, "v1:", 3) != 0) return false;
	if (sscanf(p + 3, "%d,%d,%d,%lu,%8[0-7]%n", &wave, &lives, &score, &rng, order, &used) != 5 || used < 0 ||
		p[3 + used] != '\0') {
		return false;
	}
	if (wave < 1 || wave > 100000 || lives < 1 || lives > MAX_LIVES || score < 0 || rng == 0 || rng > UINT32_MAX ||
		strlen(order) != 8) {
		return false;
	}
	bool seen[8] = {false};
	for (int i = 0; i < 8; i++) {
		int v = order[i] - '0';
		if (seen[v]) return false; // must be a permutation of the eight reefs
		seen[v] = true;
		b->stage_order[i] = (uint8_t)v;
	}
	b->wave = wave;
	b->lives = lives;
	b->wave_score = score;
	b->rng = (uint32_t)rng;
	return true;
}

static void write_checkpoint(breaker_t *b) {
	char buf[64];
	bool ok = b->wave >= 1 && !b->lost && format_checkpoint(b, buf, sizeof(buf));
	arcade_cfg_set("arcade", "breakwater_run", ok ? buf : "");
	arcade_cfg_set_int("arcade", "breakwater_saved", ok ? 1 : 0);
	b->config_dirty = true;
}

static void clear_checkpoint(breaker_t *b) {
	if (arcade_cfg_get_int("arcade", "breakwater_saved", 0) != 0 || arcade_cfg_get("arcade", "breakwater_run", "")[0]) {
		arcade_cfg_set("arcade", "breakwater_run", "");
		arcade_cfg_set_int("arcade", "breakwater_saved", 0);
		b->config_dirty = true;
	}
}

bool game_breakwater_has_saved(void) {
	breaker_t probe = {0};
	return arcade_cfg_get_int("arcade", "breakwater_saved", 0) != 0 &&
		   parse_checkpoint(arcade_cfg_get("arcade", "breakwater_run", ""), &probe);
}

static bool has_saved(const void *ctx) {
	(void)ctx;
	return game_breakwater_has_saved();
}

static void cancel_serve(arcade_shell_t *s, void *ctx);

static void enter_attract(arcade_shell_t *s, void *ctx) {
	(void)s;
	breaker_t *b = ctx;
	arcade_scene_load(ARCADE_SCENE_REEF);
	*b = (breaker_t){.paddle = 120.0f, .target = 120.0f, .lives = 3, .rng = arcade_rng_seed()};
	arcade_particles_clear(&b->sparks);
	rack(b);
}

static void start_run(arcade_shell_t *s, void *ctx) {
	breaker_t *b = ctx;
	*b = (breaker_t){.paddle = 120.0f, .target = 120.0f, .lives = 3, .rng = arcade_rng_seed()};
	arcade_particles_clear(&b->sparks);
	clear_checkpoint(b);
	rack(b);
	sync_hud(s, b);
}

static void resume_run(arcade_shell_t *s, void *ctx) {
	breaker_t *b = ctx;
	breaker_t saved = {0};
	if (!parse_checkpoint(arcade_cfg_get("arcade", "breakwater_run", ""), &saved)) {
		start_run(s, ctx);
		return;
	}
	*b = (breaker_t){.paddle = 120.0f, .target = 120.0f, .lives = saved.lives, .wave = saved.wave, .rng = saved.rng};
	memcpy(b->stage_order, saved.stage_order, sizeof(b->stage_order));
	arcade_particles_clear(&b->sparks);
	rack(b);
	b->wave_score = saved.wave_score;
	arcade_shell_restore_score(s, saved.wave_score);
	sync_hud(s, b);
}

static void leave(arcade_shell_t *s, void *ctx) {
	breaker_t *b = ctx;
	arcade_scene_release_all();
	cancel_serve(s, ctx);
	// Keep the lives as they stand now, so stepping away can't refill them.
	if (s && arcade_shell_state(s) != ARCADE_ST_TITLE && !b->lost && b->wave >= 1) write_checkpoint(b);
	if (b->config_dirty) {
		arcade_cfg_save();
		b->config_dirty = false;
	}
}

static void serve(breaker_t *b, float angle) {
	b->served = true;
	b->aiming_serve = false;
	float spd = ball_speed(b);
	b->balls[0].active = true;
	b->balls[0].vx = spd * arcade_sin_ang(angle);
	b->balls[0].vy = -spd * arcade_cos_ang(angle);
}

static void demo_serve(breaker_t *b) {
	uint32_t r = arcade_rng_next(&b->rng);
	float sign = (r & 1u) ? 1.0f : -1.0f;
	serve(b, sign * (0.22f + 0.01f * (float)((r >> 1) % 22u)));
}

static float touch_target(const breaker_t *b, int x, int width) {
	float hw = paddle_half_w(b);
	return LV_CLAMP(8.0f + hw, (float)x * 240.0f / (float)width, 232.0f - hw);
}

static float serve_angle(const breaker_t *b) {
	if (!b->aiming_serve) return 0.0f;
	return LV_CLAMP(-0.65f, (b->paddle - b->serve_start_x) * 0.015f, 0.65f);
}

static void aim(arcade_shell_t *s, void *ctx, int x, int y) {
	(void)y;
	breaker_t *b = ctx;
	if (!b->served && !b->aiming_serve) return;
	float target = touch_target(b, x, arcade_shell_width(s));
	if (target == b->target && (b->served || target == b->paddle)) return;
	b->target = target;
	if (b->aiming_serve) {
		// Keep the preview and even a quick tap/release on the same origin.
		b->paddle = target;
		for (int i = 0; i < MAX_BALLS; ++i)
			if (b->balls[i].active) b->balls[i].x = target;
	}
	arcade_shell_mark_dirty(s);
}

static void touch(arcade_shell_t *s, void *ctx, bool down, int x, int y) {
	breaker_t *b = ctx;
	if (b->lost) return;
	if (down) {
		if (!b->served) {
			b->serve_start_x = touch_target(b, x, arcade_shell_width(s));
			b->aiming_serve = true;
		}
		aim(s, ctx, x, y);
	} else if (b->aiming_serve && !b->served) {
		aim(s, ctx, x, y);
		serve(b, serve_angle(b));
		arcade_sfx_play(ARCADE_SFX_BOUNCE);
		arcade_shell_mark_dirty(s);
	}
}

static void cancel_serve(arcade_shell_t *s, void *ctx) {
	breaker_t *b = ctx;
	if (b->aiming_serve) {
		b->aiming_serve = false;
		arcade_shell_mark_dirty(s);
	}
}

static bool waiting_for_serve(const void *ctx) {
	const breaker_t *b = ctx;
	return !b->served && fabsf(b->target - b->paddle) < 0.01f && !particles_alive(&b->sparks) && !drops_alive(b) &&
		   b->wide_t <= 0.0f && b->pierce_t <= 0.0f;
}

static void maybe_spawn_drop(breaker_t *b, float x, float y) {
	if ((arcade_rng_next(&b->rng) % 100u) >= 19u) return;
	int slot = -1;
	for (int i = 0; i < MAX_DROPS; i++) {
		if (!b->drops[i].active) {
			slot = i;
			break;
		}
	}
	if (slot < 0) return;

	uint32_t pick = arcade_rng_next(&b->rng) % 100u;
	drop_kind_t kind = DROP_WIDE;
	if (pick < 34u) kind = DROP_WIDE;
	else if (pick < 66u) kind = DROP_MULTI;
	else if (pick < 88u || b->lives >= MAX_LIVES) kind = DROP_PIERCE;
	else kind = DROP_LIFE;

	b->drops[slot] = (bw_drop_t){.x = x, .y = y, .kind = kind, .active = true};
}

static void apply_powerup(arcade_shell_t *s, breaker_t *b, drop_kind_t kind) {
	arcade_sfx_play(ARCADE_SFX_POWERUP);
	arcade_shell_set_score(s, arcade_shell_score(s) + 5);

	switch (kind) {
	case DROP_WIDE:
		b->wide_t = 14.0f;
		b->target = LV_CLAMP(8.0f + paddle_half_w(b), b->target, 232.0f - paddle_half_w(b));
		arcade_shell_show_callout(s, "Wide Paddle", lv_color_hex(0x4CE0B8));
		break;
	case DROP_MULTI: {
		arcade_shell_show_callout(s, "Multiball", lv_color_hex(0xF7C552));
		int src = -1;
		for (int i = 0; i < MAX_BALLS; i++) {
			if (b->balls[i].active) {
				src = i;
				break;
			}
		}
		if (src < 0) {
			park_single_ball(b);
			src = 0;
		}
		float spd = ball_speed(b);
		static const float fan[2] = {-0.48f, 0.48f};
		int spawned = 0;
		for (int i = 0; i < MAX_BALLS && spawned < 2; i++) {
			if (!b->balls[i].active) {
				float a = fan[spawned++];
				b->balls[i] = (bw_ball_t){
					.x = b->balls[src].x,
					.y = b->balls[src].y,
					.vx = spd * arcade_sin_ang(a),
					.vy = -spd * arcade_cos_ang(a),
					.active = true,
				};
			}
		}
		// A capsule can arrive just after a lost life. Its extra balls
		// stay on the paddle for the next deliberate serve.
		break;
	}
	case DROP_PIERCE:
		b->pierce_t = 9.0f;
		arcade_shell_show_callout(s, "Pierce Ball", lv_color_hex(0xFF647C));
		break;
	case DROP_LIFE:
		if (b->lives < MAX_LIVES) b->lives++;
		sync_hud(s, b);
		arcade_shell_show_callout(s, "+1 Life", lv_color_hex(0x68E898));
		break;
	}
}

static void damage_brick(arcade_shell_t *s, breaker_t *b, int row, int col, bool demo, int *pts_accum) {
	uint8_t k = b->bricks[row][col];
	if (k == BRICK_NONE) return;

	float cx = (float)(14 + col * 36 + 15);
	float cy = (float)(92 + row * 18 + 6);

	if (k == BRICK_ARMOR && b->pierce_t <= 0.0f) {
		b->bricks[row][col] = BRICK_CRACKED;
		if (!demo) {
			*pts_accum += 1;
			arcade_sfx_play(ARCADE_SFX_BOUNCE);
		}
		arcade_particles_spawn_burst(&b->sparks, cx, cy, 5, 14.0f, 52.0f, 75.0f, 1.8f, 0.30f, 0xDF1E, 1);
		return;
	}

	b->bricks[row][col] = BRICK_NONE;
	if (b->remaining > 0) b->remaining--;
	b->chain++;

	uint16_t spark_c = (k == BRICK_PRISM) ? 0xFFE6 : glass[(row + b->wave) % LV_ARRAYLEN(glass)];
	arcade_particles_spawn_burst(&b->sparks, cx, cy, k == BRICK_PRISM ? 14 : 7, 15.0f, 65.0f, 75.0f, 2.2f, 0.42f,
								 spark_c, 1);

	if (!demo) {
		int loop_bonus = 1 + (b->wave / 8);
		*pts_accum += LV_MIN(8, b->chain) * loop_bonus;
		maybe_spawn_drop(b, cx, cy);
	}

	if (k == BRICK_PRISM) {
		if (!demo) arcade_sfx_play(ARCADE_SFX_SMASH);
		arcade_particles_spawn_ring(&b->sparks, cx, cy, 5.0f, 130.0f, 0.34f, 0xFFE6);
		for (int dr = -1; dr <= 1; dr++) {
			for (int dc = -1; dc <= 1; dc++) {
				int nr = row + dr, nc = col + dc;
				if (nr >= 0 && nr < ROWS && nc >= 0 && nc < COLS && b->bricks[nr][nc] != BRICK_NONE) {
					damage_brick(s, b, nr, nc, demo, pts_accum);
				}
			}
		}
	} else if (!demo) {
		arcade_sfx_play_pitch(ARCADE_SFX_POP, LV_MIN(7, b->chain - 1));
	}
}

static void advance_one_ball(arcade_shell_t *s, breaker_t *b, bw_ball_t *ball, float dt, bool demo) {
	float old_x = ball->x, old_y = ball->y;
	ball->x += ball->vx * dt;
	ball->y += ball->vy * dt;
	if (ball->x < BALL_LEFT) {
		ball->x = BALL_LEFT;
		ball->vx = fabsf(ball->vx);
	}
	if (ball->x > BALL_RIGHT) {
		ball->x = BALL_RIGHT;
		ball->vx = -fabsf(ball->vx);
	}
	if (ball->y < 79.0f) {
		ball->y = 79.0f;
		ball->vy = fabsf(ball->vy);
	}

	float hw = paddle_half_w(b);
	if (ball->vy > 0.0f && old_y + BALL_R <= PADDLE_Y && ball->y + BALL_R >= PADDLE_Y &&
		fabsf(ball->x - b->paddle) <= hw + BALL_R) {
		float offset = fmaxf(-1.0f, fminf(1.0f, (ball->x - b->paddle) / hw));
		float spd = ball_speed(b);
		ball->vx = spd * arcade_sin_ang(offset * 1.12f);
		ball->vy = -spd * arcade_cos_ang(offset * 1.12f);
		ball->y = PADDLE_Y - BALL_R;
		b->chain = 0;
		if (!demo) arcade_sfx_play(ARCADE_SFX_BOUNCE);
	}

	for (int row = 0; row < ROWS; row++) {
		int y = 92 + row * 18;
		if (ball->y + BALL_R < (float)y || ball->y - BALL_R > (float)(y + 12)) continue;
		for (int col = 0; col < COLS; col++) {
			int x = 14 + col * 36;
			uint8_t k = b->bricks[row][col];
			if (k == BRICK_NONE || ball->x + BALL_R < (float)x || ball->x - BALL_R > (float)(x + 30)) continue;

			bool pierce = (b->pierce_t > 0.0f);
			if (!pierce) {
				if (old_x + BALL_R <= (float)x || old_x - BALL_R >= (float)(x + 30)) {
					ball->vx = -ball->vx;
					ball->x = old_x;
				} else {
					ball->vy = -ball->vy;
					ball->y = old_y;
				}
			}

			int pts = 0;
			damage_brick(s, b, row, col, demo, &pts);
			if (!demo && pts > 0) {
				arcade_shell_set_score(s, arcade_shell_score(s) + pts);
			}

			if (b->remaining <= 0) {
				b->wave++;
				if (!demo) {
					arcade_sfx_play(ARCADE_SFX_WIN);
					arcade_shell_set_score(s, arcade_shell_score(s) + 15 * b->wave);
					arcade_shell_show_callout(s, "Level Clear!", lv_color_hex(0x4CE0B8));
				}
				rack(b);
				if (!demo) {
					b->wave_score = arcade_shell_score(s);
					write_checkpoint(b); // in memory; flushed to the card on exit
				}
				sync_hud(s, b);
				if (demo) demo_serve(b);
			}
			return;
		}
	}

	if (ball->y > 399.0f) {
		ball->active = false;
	}
}

static void step(arcade_shell_t *s, void *ctx, float dt) {
	breaker_t *b = ctx;
	bool demo = arcade_shell_state(s) == ARCADE_ST_TITLE;
	if (b->lost) {
		arcade_particles_update(&b->sparks, dt);
		return;
	}
	b->time_s += dt;

	if (b->wide_t > 0.0f) {
		b->wide_t = fmaxf(0.0f, b->wide_t - dt);
	}
	if (b->pierce_t > 0.0f) {
		b->pierce_t = fmaxf(0.0f, b->pierce_t - dt);
	}

	if (demo) {
		float lead_x = b->balls[0].active ? b->balls[0].x : 120.0f;
		float lead_y = b->balls[0].active ? b->balls[0].y : 200.0f;
		b->target = fmaxf(34.0f, fminf(206.0f, lead_x + arcade_sin_ang(lead_y * 0.03f) * 13.0f));
		if (!b->served) demo_serve(b);
	}

	float hw = paddle_half_w(b);
	b->target = fminf(232.0f - hw, fmaxf(8.0f + hw, b->target));
	b->paddle += (b->target - b->paddle) * fminf(1.0f, dt * 20.0f);
	arcade_particles_update(&b->sparks, dt);

	// Update falling power-up capsules
	for (int i = 0; i < MAX_DROPS; i++) {
		bw_drop_t *d = &b->drops[i];
		if (!d->active) continue;
		d->y += 76.0f * dt;
		if (d->y >= PADDLE_Y - 5.0f && d->y <= PADDLE_Y + 10.0f && fabsf(d->x - b->paddle) <= hw + 8.0f) {
			d->active = false;
			if (!demo) apply_powerup(s, b, d->kind);
		} else if (d->y > 402.0f) {
			d->active = false;
		}
	}

	if (!b->served) {
		for (int i = 0; i < MAX_BALLS; ++i) {
			if (b->balls[i].active) b->balls[i].x = b->paddle;
		}
		return;
	}

	int substeps = 1 + (int)(dt * ball_speed(b) / 3.0f);
	for (int st = 0; st < substeps && b->served && !b->lost; st++) {
		float sub_dt = dt / (float)substeps;
		for (int i = 0; i < MAX_BALLS && b->served; i++) {
			if (b->balls[i].active) {
				advance_one_ball(s, b, &b->balls[i], sub_dt, demo);
			}
		}
	}

	if (b->served) {
		int alive = 0;
		for (int i = 0; i < MAX_BALLS; i++) {
			if (b->balls[i].active) alive++;
		}
		if (alive == 0) {
			if (demo) {
				enter_attract(s, b);
			} else {
				b->lives--;
				b->wide_t = 0.0f;
				b->pierce_t = 0.0f;
				arcade_sfx_play(ARCADE_SFX_MISS);
				if (b->lives <= 0) {
					b->lost = true;
					clear_checkpoint(b);
					sync_hud(s, b);
					arcade_shell_trigger_game_over(s, 180);
				} else {
					park_single_ball(b);
					sync_hud(s, b);
					arcade_shell_show_callout(s, "Release to serve",
											   arcade_theme()->dark ? arcade_theme()->accent : arcade_theme()->highlight); // the scene is dark in both themes
				}
			}
		}
	}
}

static uint16_t drop_color(drop_kind_t k) {
	switch (k) {
	case DROP_WIDE:
		return 0x4F17;
	case DROP_MULTI:
		return 0xFE2A;
	case DROP_PIERCE:
		return 0xFB2F;
	case DROP_LIFE:
	default:
		return 0x6753;
	}
}

static void render(arcade_shell_t *s, void *ctx, bool full) {
	(void)full;
	breaker_t *b = ctx;
	arcade_fb_t *fb = arcade_shell_fb(s);
	arcade_fb_mark_full(fb);

	scene_backdrop(fb, scene_reef, 0, fb->h - 1);
	arcade_fb_vline(fb, 6, 76, 354, 0xa757, 130);
	arcade_fb_vline(fb, 234, 76, 354, 0xa757, 130);

	// Life pips along top-left reef rim
	if (arcade_shell_state(s) != ARCADE_ST_TITLE) {
		for (int i = 0; i < b->lives; i++) {
			arcade_fb_fill_circle(fb, 15 + i * 9, 82, 2, 0x7FF9);
		}
	}

	for (int row = 0; row < ROWS; row++) {
		for (int col = 0; col < COLS; col++) {
			uint8_t k = b->bricks[row][col];
			if (k == BRICK_NONE) continue;
			int x = 14 + col * 36, y = 92 + row * 18;
			if (k == BRICK_ARMOR) {
				arcade_fb_fill_rrect(fb, x, y, 32, 13, 4, 0xaeba);
				arcade_fb_hline(fb, x + 7, x + 24, y + 8, 0x5370, 255);
				arcade_fb_hline(fb, x + 2, x + 27, y + 2, 0xFFFF, 190);
				arcade_fb_fill_circle(fb, x + 5, y + 6, 1, 0xE73C);
				arcade_fb_fill_circle(fb, x + 24, y + 6, 1, 0xE73C);
			} else if (k == BRICK_CRACKED) {
				scene_block(fb, x, y, 30, 12, 3, 0x6410);
				arcade_fb_draw_line_thick(fb, x + 8, y + 2, x + 15, y + 7, 1, 0x2104, 220);
				arcade_fb_draw_line_thick(fb, x + 15, y + 7, x + 22, y + 10, 1, 0x2104, 220);
			} else if (k == BRICK_PRISM) {
				uint8_t shimmer = (uint8_t)(120.0f + 90.0f * arcade_sin_ang(b->time_s * 5.0f + (float)col));
				uint16_t pc = arcade_blend565(0xEC2E, 0xFFE8, shimmer);
				arcade_fb_fill_rrect(fb, x, y, 32, 12, 5, pc);
				float qx[4] = {(float)(x + 15), (float)(x + 19), (float)(x + 15), (float)(x + 11)};
				float qy[4] = {(float)(y + 2), (float)(y + 6), (float)(y + 10), (float)(y + 6)};
				arcade_fb_fill_quad(fb, qx, qy, 0xFFFF, 235);
			} else {
				arcade_fb_fill_rrect_alpha(fb, x, y, 32, 13, 2, glass[(row + b->wave) % LV_ARRAYLEN(glass)], 208);
				arcade_fb_hline(fb, x+2, x+29, y+1, 0xbfff, 250);
				arcade_fb_hline(fb, x + 3, x + 13, y + 3, 0xFFFF, 140);
			}
		}
	}

	// Falling power-up capsules
	for (int i = 0; i < MAX_DROPS; i++) {
		const bw_drop_t *d = &b->drops[i];
		if (!d->active) continue;
		uint16_t dc = drop_color(d->kind);
		int dx = (int)lroundf(d->x), dy = (int)lroundf(d->y);
		arcade_fb_fill_rrect_alpha(fb, dx - 9, dy - 5, 18, 10, 4, dc, 80);
		arcade_fb_fill_rrect(fb, dx - 7, dy - 3, 14, 7, 3, dc);
		arcade_fb_hline(fb, dx - 4, dx + 4, dy - 2, 0xFFFF, 200);
	}

	int pw = (int)lroundf(paddle_half_w(b) * 2.0f);
	int px = (int)lroundf(b->paddle) - pw / 2;

	// Thumb track: steer down here, below the paddle, and the incoming
	// capsules above it stay in view. A grip marks where the paddle sits.
	if (arcade_shell_state(s) == ARCADE_ST_PLAYING) {
		const int track_y = PADDLE_Y + 34;
		for (int x = (int)BALL_LEFT; x <= (int)BALL_RIGHT; x += 6) {
			arcade_fb_hline(fb, x, x + 2, track_y, 0xBEFB, 70);
		}
		int gx = (int)lroundf(b->paddle);
		arcade_fb_fill_rrect_alpha(fb, gx - 12, track_y - 2, 24, 5, 2, 0xBEFB, 150);
	}
	uint16_t pad_c = b->pierce_t > 0.0f ? 0xFB2F : (b->wide_t > 0.0f ? 0x4F17 : 0x6e17);
	arcade_fb_fill_rrect(fb, px + 1, PADDLE_Y + 11, pw + 2, 4, 2, 0x116a);
	arcade_fb_fill_rrect(fb, px, PADDLE_Y - 2, pw, 9, 4, pad_c);
	arcade_fb_hline(fb, px+4, px+pw-5, PADDLE_Y, 0xffff, 210);

	// Active power-up duration bars beneath paddle
	if (b->wide_t > 0.0f) {
		int bw_px = LV_MAX(2, (int)lroundf((b->wide_t / 14.0f) * (float)pw));
		arcade_fb_fill_rect(fb, px, PADDLE_Y + 16, bw_px, 2, 0x4F17);
	}
	if (b->pierce_t > 0.0f) {
		int bp_px = LV_MAX(2, (int)lroundf((b->pierce_t / 9.0f) * (float)pw));
		arcade_fb_fill_rect(fb, px, PADDLE_Y + 19, bp_px, 2, 0xFB2F);
	}

	uint16_t ball_c = b->pierce_t > 0.0f ? 0xFD20 : 0xff77;
	if (!b->served && !b->lost && arcade_shell_state(s) == ARCADE_ST_PLAYING) {
		float angle = serve_angle(b);
		float dx = arcade_sin_ang(angle), dy = -arcade_cos_ang(angle);
		for (int d = 9; d <= 57; d += 8) {
			float x = b->balls[0].x + d * dx;
			if (x < BALL_LEFT) x = 2.0f * BALL_LEFT - x;
			if (x > BALL_RIGHT) x = 2.0f * BALL_RIGHT - x;
			int y = (int)lroundf(b->balls[0].y + d * dy);
			arcade_fb_fill_circle(fb, (int)lroundf(x), y, d == 57 ? 3 : 1, ball_c);
		}
	}
	for (int i = 0; i < MAX_BALLS; i++) {
		if (!b->balls[i].active) continue;
		int bx = (int)lroundf(b->balls[i].x), by = (int)lroundf(b->balls[i].y);
		if (b->pierce_t > 0.0f) {
			arcade_fb_fill_circle_alpha(fb, bx, by, BALL_R + 3, 0xFB00, 120);
		}
		scene_orb(fb, bx, by, BALL_R, ball_c);
	}

	arcade_particles_draw(&b->sparks, fb, 0.0f);
}

void game_breakwater_open(gui_config_t *cfg) {
	static const arcade_game_ops_t ops = {
		.id = "breakwater",
		.title_tag = "game_breakwater",
		.subtitle_tag = "game_breakwater_desc",
		.hint_tag = "game_breakwater_hint",
		.icon = &arcade_icon_breakwater,
		.use_framebuffer = true,
		.compact_scene = true,
		.dark_backdrop = true,
		.on_enter = enter_attract,
		.on_exit = leave,
		.on_start = start_run,
		.has_saved_run = has_saved,
		.on_resume_saved = resume_run,
		.on_step = step,
		.is_idle = waiting_for_serve,
		.on_render = render,
		.on_touch = touch,
		.on_drag = aim,
		.on_cancel = cancel_serve,
	};
	if (!shell) shell = arcade_shell_create(cfg, &ops, &game);
	arcade_shell_open(shell);
}

void game_breakwater_shutdown(void) {
	arcade_particles_clear(&game.sparks);
	shell = NULL;
	memset(&game, 0, sizeof(game));
}
