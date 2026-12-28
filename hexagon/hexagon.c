// Hexagon: Super Hexagon-style game code written for this repository. No code
// or assets from Terry Cavanagh's Super Hexagon are used. The landscape game is
// drawn rotated 90 degrees on the portrait panel, controlled by taps on its
// physical top/bottom halves; music comes from the card through the player's
// own audio_play(). See NOTICE.md.

#include "hexagon.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "lvgl/lvgl.h"

#include "src/addon/addon.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/scale.h"
#include "src/gui/shell/topbar.h"
#include "src/system/audio/audio.h"
#include "src/system/device/power.h"
#include "src/system/library/library.h"

#include "common/store.h"

lv_obj_t *hexagon_screen;

// The 480-wide design scale() comes from (ipod/ipodmode.c).
#define DESIGN_W 480
#define WHEEL_INK 0xe7eef4

#define TICK_MS 16
#define OVER_DEBOUNCE_MS 600
#define PI_F 3.14159265359f
#define COS30 0.8660254f
#define SIN60 0.8660254f
#define MAX_WALLS 8
#define MUSIC_PATH_MAX 768
#define MUSIC_THREAD_STACK (96 * 1024)
#define MUSIC_DIR_DEPTH 8
#define MUSIC_POLL_TICKS 30 // status/completion poll, about twice a second

// The panel stands upright; the game is laid out in landscape and drawn turned
// a quarter turn: logical top is the physical right edge, logical left is the
// physical top half. That is the rotation of the graphics and the world angle.
#define VIEW_ROT (PI_F / 2.0f)
#define WALL_ROT VIEW_ROT // walls stay fixed; only the background spins
#define LANDSCAPE_ROTATION 900 // degrees * 10, clockwise
#define TURN_SPEED 2.6f		   // holding a side, radians per second
#define TURN_TAP_MIN (PI_F / 6.0f) // a short tap still turns at least 30 degrees

// Open Hexagon's mechanics at a gentler level than any stock OHex level (the
// board's panel is slow and OHex is punishing): speedMult 1.15, +0.06 every
// 20 s, max 2.4; delayMult 1.25, -0.005/increment; rotationSpeed 0.04, +0.02,
// max 0.35, direction flipped each increment. Rotation only turns the
// background; walls keep WALL_ROT (as in OHex).
#define OH_SPEED_START 1.15f
#define OH_SPEED_INC 0.06f
#define OH_SPEED_MAX 2.4f
#define OH_DELAY_START 1.25f
#define OH_DELAY_INC (-0.005f)
#define OH_DELAY_MIN 0.80f
#define OH_ROT_START 0.04f
#define OH_ROT_INC 0.02f
#define OH_ROT_MAX 0.35f
#define OH_INC_TIME 20.0f
#define OH_WALL_SPEED_UNIT (scale(60) / OH_SPEED_START)
#define OH_PATTERN_DELAY_MULT 6.3f // gentler than OHex pBarrageSpiral's 5.6
#define OH_BG_SPIN_SCALE 1.6f	   // rotationSpeed -> rad/s for the background
#define OH_BEAT_PULSE_FRAC 0.22f   // OHex beatPulseMax ~16/75 (~22%)
#define OH_BEAT_DECAY 0.72f		   // fraction/s; OHex 1.6*beatPulseSpeedMult (~0.45)
#define DEFAULT_BPM 140

typedef enum {
	ST_READY,
	ST_PLAYING,
	ST_PAUSED,
	ST_OVER,
} state_t;

typedef struct {
	float apothem; // centre to side distance, in panel pixels
	float speed;   // px/s fixed when the wall spawned, as in OHex
	int gap;	   // the missing side, 0..5
} wall_t;

static lv_obj_t *arena, *touchpad, *pause_btn, *music_btn;
static lv_obj_t *overlay, *overlay_title, *overlay_line1, *overlay_line2;
static lv_timer_t *tick_timer;
static store_t settings;

static char addon_dir[ADDON_PATH_MAX], card_root[ADDON_PATH_MAX];
static bool music_on = true;
static bool music_owned;   // the player's decoder is playing a file this game started
static bool music_pending; // a file request is with the scanner or waiting to start
static uint32_t music_play_ms, music_fail_count, music_poll_div;
static pthread_t music_thread;
static bool music_thread_started;
static pthread_mutex_t music_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t music_cond = PTHREAD_COND_INITIALIZER;
static bool music_want;
static atomic_bool music_quit_flag, music_busy_flag, music_ready_flag;
static char music_ready_path[MUSIC_PATH_MAX];
static int music_ready_bpm;

static int panel_w, panel_h;
static int arena_cx, arena_cy, arena_r;
static int orbit_r, wall_thick, player_collide, center_r_outer, center_r_inner;

static state_t state = ST_READY;
static wall_t walls[MAX_WALLS];
static int wall_count;
static float elapsed, world_rot, player_angle, spawn_timer;
static uint32_t last_tick_ms, over_since_ms;
static int score, best;
static bool best_unsaved, over_new_best;
static uint32_t rng_state = 1, idle_ticks;
static int last_gap = -1;

// OHex difficulty state (reset on every new game).
static float speed_mult = OH_SPEED_START;
static float delay_mult = OH_DELAY_START;
static float rot_speed = OH_ROT_START;
static int rot_dir = 1;
static float level_timer;

// Music-driven beat pulse: expands the player's orbit briefly on every beat.
static int setting_bpm = DEFAULT_BPM;
static float beat_bpm = DEFAULT_BPM;
static float beat_timer;
static float beat_pulse; // fraction of orbit_r, 0..OH_BEAT_PULSE_FRAC
static float beat_cooldown;
static float audio_low_avg, audio_low_prev;

static bool turn_active;
static int turn_dir; // -1 counter-clockwise, +1 clockwise (logical screen)
static float turn_applied;

static int scale(int value) { return (value * panel_w + DESIGN_W / 2) / DESIGN_W; }

static int iround(float value) { return (int)(value + 0.5f); }

static lv_obj_t *plain(lv_obj_t *parent) {
	lv_obj_t *obj = lv_obj_create(parent);
	lv_obj_remove_style_all(obj);
	lv_obj_set_clickable(obj, false);
	lv_obj_set_scrollable(obj, false);
	return obj;
}

static lv_obj_t *panel(lv_obj_t *parent, uint32_t color) {
	lv_obj_t *obj = plain(parent);
	lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	return obj;
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color) {
	lv_obj_t *label = lv_label_create(parent);
	lv_obj_set_style_text_font(label, font, 0);
	lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
	lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_text(label, "");
	return label;
}

// ---------------------------------------------------------------------------
// drawing helpers
// ---------------------------------------------------------------------------

static void fill(lv_layer_t *layer, int x1, int y1, int x2, int y2, int radius, uint32_t color, lv_opa_t opa) {
	if (x2 < x1 || y2 < y1) {
		return;
	}
	lv_draw_rect_dsc_t dsc;
	lv_draw_rect_dsc_init(&dsc);
	dsc.bg_color = lv_color_hex(color);
	dsc.bg_opa = opa;
	dsc.radius = radius;
	lv_area_t area = {x1, y1, x2, y2};
	lv_draw_rect(layer, &dsc, &area);
}

static void line(lv_layer_t *layer, int x1, int y1, int x2, int y2, int width, uint32_t color, lv_opa_t opa) {
	lv_draw_line_dsc_t dsc;
	lv_draw_line_dsc_init(&dsc);
	dsc.color = lv_color_hex(color);
	dsc.width = width;
	dsc.opa = opa;
	dsc.p1.x = (lv_value_precise_t)x1;
	dsc.p1.y = (lv_value_precise_t)y1;
	dsc.p2.x = (lv_value_precise_t)x2;
	dsc.p2.y = (lv_value_precise_t)y2;
	lv_draw_line(layer, &dsc);
}

static void triangle(lv_layer_t *layer, int x0, int y0, int x1, int y1, int x2, int y2, uint32_t color, lv_opa_t opa) {
	lv_draw_triangle_dsc_t dsc;
	lv_draw_triangle_dsc_init(&dsc);
	dsc.color = lv_color_hex(color);
	dsc.opa = opa;
	dsc.p[0].x = (lv_value_precise_t)x0;
	dsc.p[0].y = (lv_value_precise_t)y0;
	dsc.p[1].x = (lv_value_precise_t)x1;
	dsc.p[1].y = (lv_value_precise_t)y1;
	dsc.p[2].x = (lv_value_precise_t)x2;
	dsc.p[2].y = (lv_value_precise_t)y2;
	lv_draw_triangle(layer, &dsc);
}

// Vertices of a regular hexagon at angles rot + k*60 degrees.
static void hex_vertices(float cx, float cy, float radius, float rot, float x[6], float y[6]) {
	float c = cosf(rot), s = sinf(rot);
	for (int k = 0; k < 6; k++) {
		x[k] = cx + c * radius;
		y[k] = cy + s * radius;
		float nc = c * 0.5f - s * SIN60;
		float ns = s * 0.5f + c * SIN60;
		c = nc;
		s = ns;
	}
}

// A filled hexagon: a fan of six triangles from the centre.
static void hex_fill(lv_layer_t *layer, float cx, float cy, float radius, float rot, uint32_t color, lv_opa_t opa) {
	float x[6], y[6];
	hex_vertices(cx, cy, radius, rot, x, y);
	int cx_i = iround(cx), cy_i = iround(cy);
	for (int k = 0; k < 6; k++) {
		int n = (k + 1) % 6;
		triangle(layer, cx_i, cy_i, iround(x[k]), iround(y[k]), iround(x[n]), iround(y[n]), color, opa);
	}
}

static void hex_outline(lv_layer_t *layer, float cx, float cy, float radius, float rot, int width, uint32_t color,
						lv_opa_t opa) {
	float x[6], y[6];
	hex_vertices(cx, cy, radius, rot, x, y);
	for (int k = 0; k < 6; k++) {
		int n = (k + 1) % 6;
		line(layer, iround(x[k]), iround(y[k]), iround(x[n]), iround(y[n]), width, color, opa);
	}
}

static void arena_draw_cb(lv_event_t *e) {
	lv_obj_t *obj = lv_event_get_current_target(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	if (!layer) {
		return;
	}
	lv_area_t a;
	lv_obj_get_coords(obj, &a);

	// The dark field, with a thin rim.
	fill(layer, a.x1, a.y1, a.x2, a.y2, LV_RADIUS_CIRCLE, 0x2a2a48, LV_OPA_COVER);
	fill(layer, a.x1 + 2, a.y1 + 2, a.x2 - 2, a.y2 - 2, LV_RADIUS_CIRCLE, 0x101020, LV_OPA_COVER);

	const float cx = (float)arena_cx, cy = (float)arena_cy;

	// The world's faint rotating hex grid.
	float inner_x[6], inner_y[6], outer_x[6], outer_y[6];
	hex_vertices(cx, cy, (float)arena_r * 0.94f, world_rot, outer_x, outer_y);
	hex_vertices(cx, cy, (float)arena_r * 0.42f, world_rot, inner_x, inner_y);
	for (int k = 0; k < 6; k++) {
		int n = (k + 1) % 6;
		line(layer, iround(inner_x[k]), iround(inner_y[k]), iround(inner_x[n]), iround(inner_y[n]), 1, 0x21213a,
			 LV_OPA_COVER);
		line(layer, iround(outer_x[k]), iround(outer_y[k]), iround(outer_x[n]), iround(outer_y[n]), 1, 0x21213a,
			 LV_OPA_COVER);
		line(layer, iround(inner_x[k]), iround(inner_y[k]), iround(outer_x[k]), iround(outer_y[k]), 1, 0x1c1c32,
			 LV_OPA_COVER);
	}

	// Walls: regular hexagon rings with one side missing. Draw outer (newer)
	// walls first so the inner ones sit on top.
	for (int wi = wall_count - 1; wi >= 0; wi--) {
		const wall_t *w = &walls[wi];
		if (w->apothem <= 1.0f) {
			continue;
		}
		float ro = w->apothem / COS30;
		float ai = w->apothem - (float)wall_thick;
		if (ai < 0.0f) {
			ai = 0.0f;
		}
		float ri = ai / COS30;
		float ox[6], oy[6], ix[6], iy[6];
		hex_vertices(cx, cy, ro, WALL_ROT - PI_F / 6.0f, ox, oy);
		hex_vertices(cx, cy, ri, WALL_ROT - PI_F / 6.0f, ix, iy);
		for (int side = 0; side < 6; side++) {
			if (side == w->gap) {
				continue;
			}
			int k = side, n = (side + 1) % 6;
			int oxk = iround(ox[k]), oyk = iround(oy[k]);
			int oxn = iround(ox[n]), oyn = iround(oy[n]);
			int ixk = iround(ix[k]), iyk = iround(iy[k]);
			int ixn = iround(ix[n]), iyn = iround(iy[n]);
			triangle(layer, oxk, oyk, oxn, oyn, ixn, iyn, 0xff3d6e, LV_OPA_COVER);
			triangle(layer, oxk, oyk, ixn, iyn, ixk, iyk, 0xff3d6e, LV_OPA_COVER);
			line(layer, oxk, oyk, oxn, oyn, 2, 0xffc2d0, LV_OPA_COVER);
		}
	}

	// The centre hexagon; the beat pulse is mirrored on its outer edge.
	float beat_scale = 1.0f + beat_pulse * 1.5f;
	float center_rot = -world_rot * 1.6f;
	hex_fill(layer, cx, cy, (float)center_r_outer * beat_scale, center_rot, 0x1c1c36, LV_OPA_COVER);
	hex_outline(layer, cx, cy, (float)center_r_outer * beat_scale, center_rot, 1, 0x4a4a8c, LV_OPA_COVER);
	hex_fill(layer, cx, cy, (float)center_r_inner, -center_rot * 0.8f, 0x30305e, LV_OPA_COVER);

	// The player triangle, orbiting the centre on its small radius (expanded
	// by the beat pulse, as OHex does with beatPulse on status.radius).
	float orbit = (float)orbit_r * (1.0f + beat_pulse);
	float ca = cosf(player_angle), sa = sinf(player_angle);
	float px = cx + ca * orbit, py = cy + sa * orbit;
	float tx = -sa, ty = ca;
	float size = (float)scale(12);
	float ax = px + ca * size, ay = py + sa * size;
	float bx = px - ca * size * 0.62f + tx * size * 0.72f;
	float by = py - sa * size * 0.62f + ty * size * 0.72f;
	float dx = px - ca * size * 0.62f - tx * size * 0.72f;
	float dy = py - sa * size * 0.62f - ty * size * 0.72f;
	uint32_t player_color = state == ST_OVER ? 0xff4a5f : state == ST_PAUSED ? 0x9ad7ff : 0xf4f8ff;
	triangle(layer, iround(ax), iround(ay), iround(bx), iround(by), iround(dx), iround(dy), player_color, LV_OPA_COVER);
}

static void pause_draw_cb(lv_event_t *e) {
	lv_obj_t *obj = lv_event_get_current_target(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	if (!layer) {
		return;
	}
	lv_area_t a;
	lv_obj_get_coords(obj, &a);
	// The round dark button.
	fill(layer, a.x1, a.y1, a.x2, a.y2, LV_RADIUS_CIRCLE, 0x242424, LV_OPA_COVER);
	int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
	int w = a.x2 - a.x1 + 1;
	if (state == ST_PLAYING) {
		int bw = LV_MAX(2, w / 8);
		int bh = w * 3 / 8;
		fill(layer, cx - bw - 2, cy - bh / 2, cx - 2, cy + bh / 2, 1, WHEEL_INK, LV_OPA_COVER);
		fill(layer, cx + 2, cy - bh / 2, cx + 2 + bw, cy + bh / 2, 1, WHEEL_INK, LV_OPA_COVER);
	} else {
		int s = w * 3 / 8;
		triangle(layer, cx - s / 2, cy - s / 2 - 1, cx - s / 2, cy + s / 2 + 1, cx + s / 2 + 1, cy, WHEEL_INK,
				 LV_OPA_COVER);
	}
}

// ---------------------------------------------------------------------------
// music, played by the player's own decoder (audio_play): tracks from the
// card, no audio decoder in the addon
// ---------------------------------------------------------------------------

static bool music_stopping(void) { return atomic_load(&music_quit_flag); }

static uint32_t music_rand(uint32_t *state) {
	uint32_t x = *state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	if (!x) {
		x = 0x9e3779b9u;
	}
	*state = x;
	return x;
}

static bool audio_extension(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot) {
		return false;
	}
	static const char *const exts[] = {".mp3", ".flac", ".ogg", ".m4a", ".m4b", ".mp4", ".dsf",
									   ".dff", ".opus", ".wv",  ".ape", ".aac", ".wav", ".aif",
									   ".aiff", ".alac"};
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
		if (strcasecmp(dot, exts[i]) == 0) {
			return true;
		}
	}
	return false;
}

// A small BPM tag reader: FLAC/Vorbis "BPM=" / "TEMPO=" comments and ID3
// "TBPM" frames (the value follows the 10-byte frame header + encoding byte).
// Reads only the head of the file, on the music worker; no file content is
// logged. Returns 0 when no usable tag is found.
static int bpm_value_at(const char *p, size_t avail) {
	size_t i = 0;
	while (i < avail && (p[i] == ' ' || p[i] == '\t' || p[i] == '"' || p[i] == '\'' || p[i] == '=')) {
		i++;
	}
	int v = 0, digits = 0;
	while (i < avail && digits < 4 && isdigit((unsigned char)p[i])) {
		v = v * 10 + (p[i] - '0');
		digits++;
		i++;
	}
	if (digits == 0 && i < avail && p[i] == '\0') {
		// ID3 text encoding byte 0x00 may precede the digits.
		return bpm_value_at(p + i + 1, avail > i + 1 ? avail - i - 1 : 0);
	}
	return (digits >= 2 && v >= 40 && v <= 240) ? v : 0;
}

static int bpm_scan_buffer(const char *buf, size_t len) {
	for (size_t i = 0; i + 4 <= len; i++) {
		if (strncasecmp(buf + i, "BPM=", 4) == 0) {
			int v = bpm_value_at(buf + i + 4, len - i - 4);
			if (v) {
				return v;
			}
		} else if (i + 6 <= len && strncasecmp(buf + i, "TEMPO=", 6) == 0) {
			int v = bpm_value_at(buf + i + 6, len - i - 6);
			if (v) {
				return v;
			}
		} else if (i + 4 <= len && strncasecmp(buf + i, "TBPM", 4) == 0) {
			// TBPM + 4-byte size + 2 flags + one text-encoding byte.
			if (i + 12 <= len) {
				int v = bpm_value_at(buf + i + 11, len - i - 11);
				if (v) {
					return v;
				}
			}
		}
	}
	return 0;
}

static int music_bpm_from_file(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f) {
		return 0;
	}
	char buf[8192 + 32];
	size_t carry = 0;
	int found = 0;
	size_t limit = 128 * 1024;
	size_t done = 0;
	while (!found && done < limit) {
		size_t n = fread(buf + carry, 1, sizeof(buf) - carry, f);
		if (n == 0) {
			break;
		}
		size_t len = carry + n;
		done += n;
		found = bpm_scan_buffer(buf, len);
		if (found || done >= limit) {
			break;
		}
		carry = len > 24 ? 24 : len;
		memmove(buf, buf + len - carry, carry);
	}
	fclose(f);
	return found;
}

static void music_walk(const char *dir, int depth, uint32_t *rng, uint32_t *count, char *chosen) {
	if (depth > MUSIC_DIR_DEPTH || music_stopping()) {
		return;
	}
	DIR *d = opendir(dir);
	if (!d) {
		return;
	}
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (music_stopping()) {
			break;
		}
		if (e->d_name[0] == '.') {
			continue;
		}
		char path[MUSIC_PATH_MAX];
		int n = snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		if (n <= 0 || n >= (int)sizeof(path)) {
			continue;
		}
		struct stat st;
		if (lstat(path, &st) != 0) {
			continue;
		}
		if (S_ISDIR(st.st_mode)) {
			music_walk(path, depth + 1, rng, count, chosen);
		} else if (S_ISREG(st.st_mode) && audio_extension(e->d_name)) {
			(*count)++;
			// Reservoir sample: one path in memory, uniform over the walk.
			if (music_rand(rng) % *count == 0) {
				snprintf(chosen, MUSIC_PATH_MAX, "%s", path);
			}
		}
	}
	closedir(d);
}

typedef struct {
	uint32_t rng;
	uint32_t count;
	char chosen[MUSIC_PATH_MAX];
} library_pick_t;

static bool library_pick_cb(const char *name, const char *path, const char *artist, void *user) {
	(void)name;
	(void)artist;
	library_pick_t *pick = user;
	if (music_stopping()) {
		return false;
	}
	if (!path || !path[0] || !audio_extension(path)) {
		return true;
	}
	pick->count++;
	if (music_rand(&pick->rng) % pick->count == 0) {
		snprintf(pick->chosen, sizeof(pick->chosen), "%s", path);
	}
	return true;
}

static bool music_pick(char *out, size_t size) {
	out[0] = '\0';
	uint32_t rng = (uint32_t)time(NULL) ^ (uint32_t)(uintptr_t)out ^ 0xa5a5a5a5u;
	if (!rng) {
		rng = 1;
	}
	uint32_t count = 0;
	char dir[MUSIC_PATH_MAX];
	// A dedicated folder beside the addon wins, when it has tracks.
	if (addon_dir[0]) {
		snprintf(dir, sizeof(dir), "%s/music", addon_dir);
		music_walk(dir, 0, &rng, &count, out);
	}
	if (count == 0 && !music_stopping()) {
		// The player's own library index answers in one query; walking the card
		// takes tens of seconds on a full library and must not hold music up.
		library_pick_t pick;
		pick.rng = rng ? rng : 1;
		pick.count = 0;
		pick.chosen[0] = '\0';
		library_for_each(LIBRARY_LIST_TRACKS, LIBRARY_FILTER_NONE, NULL, library_pick_cb, &pick);
		count = pick.count;
		if (count > 0) {
			snprintf(out, size, "%s", pick.chosen);
		}
	}
	if (count == 0 || !out[0]) {
		return false;
	}
	if (strlen(out) >= size) {
		out[0] = '\0';
		return false;
	}
	return true;
}

static void *music_worker_main(void *arg) {
	(void)arg;
	for (;;) {
		pthread_mutex_lock(&music_lock);
		while (!music_want && !music_stopping()) {
			pthread_cond_wait(&music_cond, &music_lock);
		}
		if (music_stopping()) {
			pthread_mutex_unlock(&music_lock);
			break;
		}
		music_want = false;
		pthread_mutex_unlock(&music_lock);

		atomic_store(&music_busy_flag, true);
		char path[MUSIC_PATH_MAX];
		bool found = !music_stopping() && music_pick(path, sizeof(path));
		int bpm = found ? music_bpm_from_file(path) : 0;
		pthread_mutex_lock(&music_lock);
		if (!music_stopping()) {
			snprintf(music_ready_path, sizeof(music_ready_path), "%s", found ? path : "");
			music_ready_bpm = bpm;
			atomic_store(&music_ready_flag, true);
		}
		pthread_mutex_unlock(&music_lock);
		atomic_store(&music_busy_flag, false);
	}
	return NULL;
}

static void music_request_track(void) {
	if (music_stopping()) {
		return;
	}
	if (!music_thread_started) {
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		atomic_store(&music_busy_flag, false);
		atomic_store(&music_ready_flag, false);
		if (pthread_attr_setstacksize(&attr, MUSIC_THREAD_STACK) != 0) {
			pthread_attr_destroy(&attr);
			pthread_attr_init(&attr);
		}
		if (pthread_create(&music_thread, &attr, music_worker_main, NULL) == 0) {
			music_thread_started = true;
		}
		pthread_attr_destroy(&attr);
		if (!music_thread_started) {
			return;
		}
	}
	atomic_store(&music_busy_flag, true);
	pthread_mutex_lock(&music_lock);
	music_want = true;
	pthread_cond_signal(&music_cond);
	pthread_mutex_unlock(&music_lock);
}

static void music_maybe_start(void) {
	if (!music_on || music_pending || atomic_load(&music_busy_flag) || atomic_load(&music_ready_flag)) {
		return;
	}
	if (audio_get_status() == AUDIO_STATUS_PLAYING) {
		// Somebody else's track is playing: a game is not a soundtrack, leave it.
		music_owned = false;
		return;
	}
	// Stopped or paused (a paused previous track is replaced, so the game is
	// not silent by default).
	music_pending = true;
	music_request_track();
}

static void music_discard_pending(void) {
	music_pending = false;
	pthread_mutex_lock(&music_lock);
	atomic_store(&music_ready_flag, false);
	music_ready_path[0] = '\0';
	music_ready_bpm = 0;
	pthread_mutex_unlock(&music_lock);
}

static void music_stop_worker(void) {
	if (!music_thread_started) {
		return;
	}
	pthread_mutex_lock(&music_lock);
	music_want = false;
	atomic_store(&music_quit_flag, true);
	pthread_cond_broadcast(&music_cond);
	pthread_mutex_unlock(&music_lock);
	pthread_join(music_thread, NULL);
	music_thread_started = false;
}

// Called from the UI tick: take a scanned path, advance when a track ends.
static void music_tick(void) {
	if (music_poll_div++ % MUSIC_POLL_TICKS == 0) {
		if (state != ST_PAUSED && music_on) {
			if (music_owned) {
				bool ended = audio_take_completion();
				if (!ended && audio_get_status() == AUDIO_STATUS_STOPPED && lv_tick_get() - music_play_ms > 2500) {
					ended = true;
				}
				if (ended) {
					music_owned = false;
					music_fail_count++;
					if (music_fail_count < 4) {
						music_maybe_start();
					}
				}
			} else if (!music_pending && !atomic_load(&music_busy_flag) && !atomic_load(&music_ready_flag) &&
					   audio_get_status() == AUDIO_STATUS_STOPPED && music_fail_count < 4) {
				// Nothing plays now (a previous track ended or was stopped):
				// start the game's music.
				music_maybe_start();
			}
		}
	}
	if (!atomic_load(&music_ready_flag)) {
		return;
	}
	if (!music_on) {
		music_discard_pending();
		return;
	}
	if (state == ST_PAUSED) {
		return; // hold the chosen track until the game is resumed
	}
	char path[MUSIC_PATH_MAX];
	int bpm = 0;
	pthread_mutex_lock(&music_lock);
	snprintf(path, sizeof(path), "%s", music_ready_path);
	bpm = music_ready_bpm;
	music_ready_path[0] = '\0';
	music_ready_bpm = 0;
	atomic_store(&music_ready_flag, false);
	pthread_mutex_unlock(&music_lock);
	music_pending = false;
	if (!path[0]) {
		music_owned = false;
		music_fail_count++;
		return;
	}
	if (audio_get_status() == AUDIO_STATUS_PLAYING) {
		music_owned = false;
		return;
	}
	(void)audio_take_completion(); // drop a stale completion from an earlier track
	int rc = audio_play(path);
	if (rc == 0) {
		music_owned = true;
		music_play_ms = lv_tick_get();
		music_fail_count = 0;
		beat_bpm = (float)(bpm >= 40 && bpm <= 240 ? bpm : setting_bpm);
	} else {
		music_owned = false;
		music_fail_count++;
		if (music_fail_count < 4) {
			music_maybe_start();
		}
	}
}

static void music_set_enabled(bool on) {
	if (music_on == on) {
		return;
	}
	music_on = on;
	store_set_int(&settings, "music", on ? 1 : 0);
	store_save(&settings);
	if (!on) {
		music_pending = false;
		music_discard_pending();
		if (music_owned) {
			audio_stop();
			music_owned = false;
		}
		music_fail_count = 0;
	} else {
		music_fail_count = 0;
		music_maybe_start();
	}
	lv_obj_invalidate(music_btn);
}

static void music_btn_cb(lv_event_t *e) {
	(void)e;
	music_set_enabled(!music_on);
	lv_obj_invalidate(music_btn);
}

static void music_draw_cb(lv_event_t *e) {
	lv_obj_t *obj = lv_event_get_current_target(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	if (!layer) {
		return;
	}
	lv_area_t a;
	lv_obj_get_coords(obj, &a);
	fill(layer, a.x1, a.y1, a.x2, a.y2, LV_RADIUS_CIRCLE, 0x242424, LV_OPA_COVER);
	int cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
	int w = a.x2 - a.x1 + 1;
	int s = w * 3 / 8;
	int head_w = LV_MAX(3, s / 3), head_h = LV_MAX(2, s / 4);
	int stem_w = LV_MAX(2, w / 12);
	// One eighth note: stem, flag, head.
	fill(layer, cx - s / 4, cy + s / 6, cx - s / 4 + head_w, cy + s / 6 + head_h, LV_RADIUS_CIRCLE, WHEEL_INK,
		 LV_OPA_COVER);
	fill(layer, cx - s / 4 + head_w - stem_w, cy - s / 2, cx - s / 4 + head_w, cy + s / 6 + head_h / 2, 1,
		 WHEEL_INK, LV_OPA_COVER);
	triangle(layer, cx - s / 4 + head_w, cy - s / 2, cx - s / 4 + head_w, cy - s / 2 + s / 3,
			 cx - s / 4 + head_w + s / 3, cy - s / 2 + s / 8, WHEEL_INK, LV_OPA_COVER);
	if (!music_on) {
		line(layer, cx - s / 2, cy - s / 2, cx + s / 2, cy + s / 2, LV_MAX(2, w / 10), 0xff6b7a, LV_OPA_COVER);
	}
}

// ---------------------------------------------------------------------------
// game state
// ---------------------------------------------------------------------------

static uint32_t rng_next(void) {
	uint32_t x = rng_state;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	rng_state = x ? x : 1u;
	return rng_state;
}

static void fmt_score(char *out, size_t size, int tenths) {
	if (tenths < 0) {
		tenths = 0;
	}
	snprintf(out, size, "%d.%d", tenths / 10, tenths % 10);
}

static float wall_speed(void) { return OH_WALL_SPEED_UNIT * speed_mult; }

static float wall_interval(void) {
	// OHex perfect delay: travel its own thickness; pattern spacing factor and
	// delayMult as in pBarrageSpiral.
	float speed = wall_speed();
	if (speed < 1.0f) {
		speed = 1.0f;
	}
	float interval = ((float)wall_thick / speed) * OH_PATTERN_DELAY_MULT * delay_mult;
	if (interval < 0.35f) {
		interval = 0.35f;
	}
	if (interval > 2.4f) {
		interval = 2.4f;
	}
	return interval;
}

static void ohex_increment(void) {
	speed_mult += OH_SPEED_INC;
	if (speed_mult > OH_SPEED_MAX) {
		speed_mult = OH_SPEED_MAX;
	}
	delay_mult += OH_DELAY_INC;
	if (delay_mult < OH_DELAY_MIN) {
		delay_mult = OH_DELAY_MIN;
	}
	rot_speed += OH_ROT_INC;
	if (rot_speed > OH_ROT_MAX) {
		rot_speed = OH_ROT_MAX;
	}
	rot_dir = -rot_dir;
}

static int pick_gap(void) {
	int gap = (int)(rng_next() % 6u);
	if (gap == last_gap) {
		gap = (gap + 1 + (int)(rng_next() % 5u)) % 6;
	}
	last_gap = gap;
	return gap;
}

static void spawn_wall(void) {
	if (wall_count >= MAX_WALLS) {
		return;
	}
	walls[wall_count].apothem = (float)arena_r * 0.86f;
	walls[wall_count].speed = wall_speed();
	walls[wall_count].gap = pick_gap();
	wall_count++;
}

static bool player_collides(void) {
	float orbit = (float)orbit_r * (1.0f + beat_pulse);
	float pr = (float)player_collide;
	float margin = pr / orbit;
	for (int i = 0; i < wall_count; i++) {
		const wall_t *w = &walls[i];
		for (int side = 0; side < 6; side++) {
			if (side == w->gap) {
				continue;
			}
			float normal = WALL_ROT + (float)side * (PI_F / 3.0f);
			float delta = player_angle - normal;
			while (delta > PI_F) {
				delta -= 2.0f * PI_F;
			}
			while (delta < -PI_F) {
				delta += 2.0f * PI_F;
			}
			if (fabsf(delta) > PI_F / 6.0f + margin) {
				continue;
			}
			float d = orbit * cosf(delta);
			if (d >= w->apothem - (float)wall_thick - pr && d <= w->apothem + pr) {
				return true;
			}
		}
	}
	return false;
}

static void update_hud(void) {
	// The score and best stay in the status card; no HUD label over the arena.
}

static void update_overlay(void) {
	if (state == ST_PLAYING) {
		lv_obj_set_hidden(overlay, true);
		return;
	}
	lv_obj_set_hidden(overlay, false);
	char a[16], b[16], l1[64], l2[64];
	if (state == ST_READY) {
		lv_label_set_text(overlay_title, "HEXAGON");
		lv_label_set_text(overlay_line1, "Tap to start");
		if (best > 0) {
			fmt_score(b, sizeof(b), best);
			snprintf(l2, sizeof(l2), "Best %s", b);
			lv_label_set_text(overlay_line2, l2);
			lv_obj_set_hidden(overlay_line2, false);
		} else {
			lv_obj_set_hidden(overlay_line2, true);
		}
	} else if (state == ST_PAUSED) {
		lv_label_set_text(overlay_title, "Paused");
		lv_label_set_text(overlay_line1, "Tap to resume");
		lv_obj_set_hidden(overlay_line2, true);
	} else {
		lv_label_set_text(overlay_title, over_new_best ? "New best!" : "Game over");
		fmt_score(a, sizeof(a), score);
		fmt_score(b, sizeof(b), best);
		snprintf(l1, sizeof(l1), "Score %s  Best %s", a, b);
		lv_label_set_text(overlay_line1, l1);
		lv_label_set_text(overlay_line2, "Tap to retry");
		lv_obj_set_hidden(overlay_line2, false);
	}
}

static void update_wheel_label(void) {
	// Kept as the place that refreshes the corner controls; no ring any more.
	if (pause_btn) {
		lv_obj_invalidate(pause_btn);
	}
	if (music_btn) {
		lv_obj_invalidate(music_btn);
	}
	lv_obj_invalidate(arena);
}

static void save_best(void) {
	if (!best_unsaved) {
		return;
	}
	best_unsaved = false;
	store_set_int(&settings, "best", best);
	store_save(&settings);
}

static void reset_difficulty(void) {
	speed_mult = OH_SPEED_START;
	delay_mult = OH_DELAY_START;
	rot_speed = OH_ROT_START;
	rot_dir = 1;
	level_timer = 0.0f;
	beat_pulse = 0.0f;
	beat_cooldown = 0.0f;
	audio_low_avg = 0.0f;
	audio_low_prev = 0.0f;
	float interval = 60.0f / (beat_bpm > 1.0f ? beat_bpm : (float)setting_bpm);
	beat_timer = interval;
}

static void reset_ready(void) {
	state = ST_READY;
	wall_count = 0;
	elapsed = 0.0f;
	score = 0;
	world_rot = 0.0f;
	player_angle = VIEW_ROT;
	spawn_timer = 0.0f;
	over_since_ms = 0;
	over_new_best = false;
	turn_active = false;
	turn_dir = 0;
	turn_applied = 0.0f;
	reset_difficulty();
	update_hud();
	update_overlay();
	update_wheel_label();
}

static void start_game(void) {
	wall_count = 0;
	elapsed = 0.0f;
	score = 0;
	world_rot = 0.0f;
	player_angle = VIEW_ROT;
	spawn_timer = 0.0f;
	last_gap = -1;
	over_new_best = false;
	turn_active = false;
	turn_dir = 0;
	turn_applied = 0.0f;
	reset_difficulty();
	// Align the first beat with the track's playback position when Hexagon
	// owns the music (arbitrary files start on a beat in practice).
	if (music_on && music_owned) {
		double cur = 0.0, total = 0.0;
		audio_get_progress(&cur, &total);
		float interval = 60.0f / (beat_bpm > 1.0f ? beat_bpm : (float)setting_bpm);
		float phase = fmodf((float)cur, interval);
		beat_timer = interval - phase;
		if (beat_timer < 0.05f) {
			beat_timer = interval;
		}
	}
	state = ST_PLAYING;
	rng_state ^= (uint32_t)time(NULL) * 2654435761u + lv_tick_get() + 0x9e3779b9u;
	if (!rng_state) {
		rng_state = 1;
	}
	spawn_wall();
	spawn_timer = wall_interval();
	last_tick_ms = lv_tick_get();
	update_hud();
	update_overlay();
	update_wheel_label();
}

static void pause_game(void) {
	if (state != ST_PLAYING) {
		return;
	}
	state = ST_PAUSED;
	turn_active = false;
	turn_dir = 0;
	if (music_on && music_owned && audio_get_status() == AUDIO_STATUS_PLAYING) {
		audio_pause();
	}
	update_overlay();
	update_wheel_label();
}

static void resume_game(void) {
	if (state != ST_PAUSED) {
		return;
	}
	state = ST_PLAYING;
	if (music_on && music_owned && audio_get_status() == AUDIO_STATUS_PAUSED) {
		audio_resume();
	}
	last_tick_ms = lv_tick_get();
	update_overlay();
	update_wheel_label();
}

static void game_over(void) {
	if (state != ST_PLAYING) {
		return;
	}
	state = ST_OVER;
	over_since_ms = lv_tick_get();
	beat_pulse = 0.0f;
	score = (int)(elapsed * 10.0f);
	over_new_best = score > best;
	if (over_new_best) {
		best = score;
		best_unsaved = true;
		store_set_int(&settings, "best", best);
	}
	update_hud();
	update_overlay();
	update_wheel_label();
}

static void game_action(void) {
	uint32_t now = lv_tick_get();
	switch (state) {
	case ST_READY:
		start_game();
		break;
	case ST_PLAYING:
		pause_game();
		break;
	case ST_PAUSED:
		resume_game();
		break;
	case ST_OVER:
		if (now - over_since_ms >= OVER_DEBOUNCE_MS) {
			start_game();
		}
		break;
	}
}

static void update_game(float dt) {
	elapsed += dt;
	int new_score = (int)(elapsed * 10.0f);
	if (new_score != score) {
		score = new_score;
	}
	level_timer += dt;
	while (level_timer >= OH_INC_TIME) {
		level_timer -= OH_INC_TIME;
		ohex_increment();
	}
	// Only the background spins (OHex backgroundCamera); wall angles stay
	// fixed at WALL_ROT.
	world_rot += (float)rot_dir * rot_speed * OH_BG_SPIN_SCALE * dt;

	// Beat pulse: extends the player's orbit briefly on every beat. With live
	// audio the low-band energy picks the onsets (so it follows the actual
	// track, no BPM tag needed); with no level available it falls back to the
	// tag/140-BPM clock.
	int level = audio_get_level();
	if (audio_get_status() == AUDIO_STATUS_PLAYING && level > 2) {
		int low = audio_get_low_level();
		float k = dt / 0.22f;
		if (k > 1.0f) {
			k = 1.0f;
		}
		audio_low_avg += ((float)low - audio_low_avg) * k;
		if (beat_cooldown > 0.0f) {
			beat_cooldown -= dt;
		}
		if (beat_cooldown <= 0.0f && low >= 45 && low > audio_low_prev + 18.0f &&
			(float)low > audio_low_avg * 1.28f) {
			beat_pulse = OH_BEAT_PULSE_FRAC;
			beat_cooldown = 0.18f;
		}
		audio_low_prev = (float)low;
	} else {
		audio_low_avg = 0.0f;
		audio_low_prev = 0.0f;
		float beat_interval = 60.0f / (beat_bpm > 1.0f ? beat_bpm : (float)DEFAULT_BPM);
		beat_timer -= dt;
		if (beat_timer <= 0.0f) {
			beat_timer += beat_interval;
			if (beat_timer <= 0.0f) {
				beat_timer = beat_interval;
			}
			beat_pulse = OH_BEAT_PULSE_FRAC;
		}
	}
	if (beat_pulse > 0.0f) {
		beat_pulse -= OH_BEAT_DECAY * dt;
		if (beat_pulse < 0.0f) {
			beat_pulse = 0.0f;
		}
	}

	for (int i = 0; i < wall_count;) {
		walls[i].apothem -= walls[i].speed * dt;
		if (walls[i].apothem <= 1.0f) {
			walls[i] = walls[wall_count - 1];
			wall_count--;
			continue;
		}
		i++;
	}
	if (player_collides()) {
		game_over();
		return;
	}
	spawn_timer -= dt;
	if (spawn_timer <= 0.0f) {
		spawn_wall();
		spawn_timer += wall_interval();
		if (spawn_timer <= 0.0f) {
			spawn_timer = wall_interval();
		}
	}
}

static void turn_apply(float delta) {
	if (state != ST_PLAYING && state != ST_READY) {
		return;
	}
	player_angle += delta;
	if (player_angle > PI_F) {
		player_angle -= 2.0f * PI_F;
	}
	if (player_angle < -PI_F) {
		player_angle += 2.0f * PI_F;
	}
	lv_obj_invalidate(arena);
	if (state == ST_PLAYING && player_collides()) {
		game_over();
	}
}

static void tick_cb(lv_timer_t *timer) {
	(void)timer;
	uint32_t now = lv_tick_get();
	uint32_t elapsed_ms = now - last_tick_ms;
	last_tick_ms = now;
	if (state == ST_PLAYING && elapsed_ms > 250) {
		elapsed_ms = 0; // stalled or just woke from standby: do not jump
	}
	if (elapsed_ms > 60) {
		elapsed_ms = 60;
	}
	if (turn_active && (state == ST_PLAYING || state == ST_READY) && elapsed_ms > 0) {
		float d = (float)elapsed_ms / 1000.0f * TURN_SPEED;
		turn_apply((float)turn_dir * d);
		turn_applied += d;
	}
	if (state == ST_PLAYING) {
		if (elapsed_ms > 0) {
			update_game((float)elapsed_ms / 1000.0f);
		}
		update_hud();
		lv_obj_invalidate(arena);
	} else if (state == ST_READY || state == ST_OVER) {
		world_rot += 0.25f * (float)elapsed_ms / 1000.0f;
		idle_ticks++;
		if ((idle_ticks & 1u) == 0u) {
			lv_obj_invalidate(arena);
		}
	}
	music_tick();
}

// ---------------------------------------------------------------------------
// touch: taps on the physical top/bottom halves (logical left/right)
// ---------------------------------------------------------------------------

static void turn_release(void) {
	if (turn_active && turn_dir != 0 && state != ST_OVER && state != ST_PAUSED) {
		if (turn_applied < TURN_TAP_MIN) {
			turn_apply((float)turn_dir * (TURN_TAP_MIN - turn_applied));
		}
	}
	turn_active = false;
	turn_dir = 0;
	turn_applied = 0.0f;
}

static void turn_event(lv_event_t *e) {
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_PRESS_LOST) {
		turn_active = false;
		turn_dir = 0;
		turn_applied = 0.0f;
		return;
	}
	if (code == LV_EVENT_RELEASED) {
		turn_release();
		return;
	}
	if (code != LV_EVENT_PRESSED) {
		return;
	}
	if (state != ST_PLAYING && state != ST_READY) {
		turn_active = false;
		return;
	}
	lv_indev_t *indev = lv_indev_active();
	if (!indev) {
		turn_active = false;
		return;
	}
	lv_point_t p;
	lv_indev_get_point(indev, &p);
	// Logical left is the physical top half, logical right the bottom half.
	turn_dir = p.y < panel_h / 2 ? -1 : 1;
	turn_active = true;
	turn_applied = 0.0f;
}

static void landscape_rotate(lv_obj_t *obj) {
	lv_obj_set_style_transform_pivot_x(obj, lv_pct(50), 0);
	lv_obj_set_style_transform_pivot_y(obj, lv_pct(50), 0);
	lv_obj_set_style_transform_rotation(obj, LANDSCAPE_ROTATION, 0);
}

static void pause_btn_cb(lv_event_t *e) {
	(void)e;
	game_action();
	lv_obj_invalidate(pause_btn);
}

static void overlay_cb(lv_event_t *e) {
	(void)e;
	if (state != ST_PLAYING) {
		game_action();
	}
}

static void screen_loaded_cb(lv_event_t *e) {
	(void)e;
	topbar_set_hidden(true);
	reset_ready();
	last_tick_ms = lv_tick_get();
	if (tick_timer) {
		lv_timer_resume(tick_timer);
		lv_timer_ready(tick_timer);
	}
	music_maybe_start();
	lv_obj_invalidate(arena);
}

static void screen_unloaded_cb(lv_event_t *e) {
	(void)e;
	save_best();
	turn_active = false;
	turn_dir = 0;
	if (tick_timer) {
		lv_timer_pause(tick_timer);
	}
	topbar_set_hidden(false);
}

void hexagon_init(const sonix_addon_host_t *host) {
	panel_w = (int)host->cfg->screen_width;
	panel_h = (int)host->cfg->screen_height;
	snprintf(addon_dir, sizeof(addon_dir), "%s", host->dir);
	snprintf(card_root, sizeof(card_root), "%s", host->sd_root ? host->sd_root : "");
	atomic_store(&music_quit_flag, false);
	atomic_store(&music_busy_flag, false);
	atomic_store(&music_ready_flag, false);
	music_ready_path[0] = '\0';
	music_ready_bpm = 0;
	music_owned = false;
	music_pending = false;
	music_fail_count = 0;
	music_poll_div = 0;
	music_thread_started = false;

	char path[STORE_PATH_MAX];
	snprintf(path, sizeof(path), "%s/settings.ini", host->dir);
	store_init(&settings, path);
	store_load(&settings);
	best = store_get_int(&settings, "best", 0);
	if (best < 0) {
		best = 0;
	}
	music_on = store_get_int(&settings, "music", 1) != 0;
	setting_bpm = store_get_int(&settings, "bpm", DEFAULT_BPM);
	if (setting_bpm < 40) {
		setting_bpm = 40;
	}
	if (setting_bpm > 240) {
		setting_bpm = 240;
	}
	beat_bpm = (float)setting_bpm;
	best_unsaved = false;
	score = 0;
	over_new_best = false;
	wall_count = 0;
	elapsed = 0.0f;
	world_rot = 0.0f;
	player_angle = VIEW_ROT;
	spawn_timer = 0.0f;
	last_gap = -1;
	turn_active = false;
	turn_dir = 0;
	turn_applied = 0.0f;

	// Full-page circle on the portrait panel; the card and controls are turned
	// a quarter turn so the game reads in landscape.
	arena_r = LV_MIN(panel_w, panel_h) / 2 - scale(10);
	if (arena_r < 20) {
		arena_r = 20;
	}
	arena_cx = panel_w / 2;
	arena_cy = panel_h / 2;
	orbit_r = scale(50);
	if (orbit_r > arena_r / 3) {
		orbit_r = arena_r / 3;
	}
	if (orbit_r < 4) {
		orbit_r = 4;
	}
	wall_thick = scale(15);
	if (wall_thick < 3) {
		wall_thick = 3;
	}
	player_collide = scale(7);
	if (player_collide < 2) {
		player_collide = 2;
	}
	center_r_outer = scale(24);
	if (center_r_outer > arena_r / 4) {
		center_r_outer = arena_r / 4;
	}
	center_r_inner = center_r_outer * 3 / 5;

	lv_obj_set_style_bg_color(hexagon_screen, lv_color_hex(0x08080f), 0);
	lv_obj_set_style_bg_opa(hexagon_screen, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(hexagon_screen, false);

	// The whole page receives taps; the card and buttons are created after it
	// and stay on top, so they take their own clicks.
	touchpad = plain(hexagon_screen);
	lv_obj_set_pos(touchpad, 0, 0);
	lv_obj_set_size(touchpad, panel_w, panel_h);
	lv_obj_set_clickable(touchpad, true);
	lv_obj_set_press_lock(touchpad, true);
	lv_obj_add_event_cb(touchpad, turn_event, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(touchpad, turn_event, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(touchpad, turn_event, LV_EVENT_PRESS_LOST, NULL);

	arena = plain(hexagon_screen);
	lv_obj_set_pos(arena, arena_cx - arena_r, arena_cy - arena_r);
	lv_obj_set_size(arena, arena_r * 2 + 1, arena_r * 2 + 1);
	lv_obj_add_event_cb(arena, arena_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

	// The status card in the middle, turned for the landscape view.
	int ow = scale(390);
	int max_w = panel_w - scale(32);
	if (ow > max_w) {
		ow = max_w;
	}
	int oh = scale(216);
	overlay = panel(hexagon_screen, 0x07070c);
	lv_obj_set_clickable(overlay, true);
	lv_obj_add_event_cb(overlay, overlay_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_style_bg_opa(overlay, 210, 0);
	lv_obj_set_style_radius(overlay, scale(18), 0);
	lv_obj_set_size(overlay, ow, oh);
	lv_obj_set_pos(overlay, (panel_w - ow) / 2, (panel_h - oh) / 2);
	lv_obj_set_style_pad_all(overlay, scale(10), 0);
	lv_obj_set_style_pad_row(overlay, scale(4), 0);
	lv_obj_set_flex_flow(overlay, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(overlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	overlay_title = make_label(overlay, &font_ui_24, 0xffffff);
	overlay_line1 = make_label(overlay, &font_ui_20, 0xd8e2ff);
	overlay_line2 = make_label(overlay, &font_ui_16, 0x9aa6c8);
	landscape_rotate(overlay);

	// The pause / play button and the music switch, at the logical top-right
	// (physical bottom-right on the portrait panel), turned like the text.
	int btn_d = scale(48);
	int btn_x = panel_w - btn_d - scale(12);
	int pause_y = panel_h - btn_d - scale(12);
	pause_btn = plain(hexagon_screen);
	lv_obj_set_size(pause_btn, btn_d, btn_d);
	lv_obj_set_pos(pause_btn, btn_x, pause_y);
	lv_obj_set_clickable(pause_btn, true);
	lv_obj_add_event_cb(pause_btn, pause_btn_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_add_event_cb(pause_btn, pause_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
	landscape_rotate(pause_btn);

	music_btn = plain(hexagon_screen);
	lv_obj_set_size(music_btn, btn_d, btn_d);
	lv_obj_set_pos(music_btn, btn_x, pause_y - btn_d - scale(8));
	lv_obj_set_clickable(music_btn, true);
	lv_obj_add_event_cb(music_btn, music_btn_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_add_event_cb(music_btn, music_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
	landscape_rotate(music_btn);

	lv_obj_add_event_cb(hexagon_screen, screen_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	lv_obj_add_event_cb(hexagon_screen, screen_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, NULL);

	tick_timer = lv_timer_create(tick_cb, TICK_MS, NULL);
	lv_timer_pause(tick_timer);
	power_pause_in_standby(tick_timer);

	state = ST_READY;
	reset_ready();
	last_tick_ms = lv_tick_get();
	lv_obj_invalidate(arena);
}

void hexagon_stop(void) {
	save_best();
	turn_active = false;
	turn_dir = 0;
	turn_applied = 0.0f;
	atomic_store(&music_quit_flag, true);
	if (music_owned) {
		audio_stop();
		music_owned = false;
	}
	music_stop_worker();
	music_pending = false;
	music_discard_pending();
	if (tick_timer) {
		power_forget_timer(tick_timer);
		lv_timer_delete(tick_timer);
		tick_timer = NULL;
	}
	hexagon_screen = NULL;
	arena = touchpad = pause_btn = music_btn = NULL;
	overlay = overlay_title = overlay_line1 = overlay_line2 = NULL;
	state = ST_READY;
	wall_count = 0;
}
