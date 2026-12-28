// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon: ported to the addon API and common/store settings.
// Ribbon Drop: drop jelly drops into a ribbon-tied glass jar; two of a kind
// squish together into the next, bigger jelly.
//
// One thumb plays it: drag anywhere on the glass -- the bottom thumb zone
// included -- to slide the jelly hanging from the ribbon rail, release to drop
// it. A guide line runs from the jelly to where it will land, so the finger
// never has to cover the jar to aim. Merges in quick succession chain into a
// score multiplier and fill the Nudge meter; a full meter lets the badge under
// the jar shake a deadlocked stack loose.
//
// The jellies are meant to feel soft and lively: drops fall from rest and
// bounce off the floor, the walls and each other; every hard contact sets a
// little spring in the jelly wobbling (squash and stretch); a merge pops the
// new jelly in with an overshoot and shoves its neighbours aside. They have
// faces -- wide-eyed while they fall, grinning when they merge, worried near
// the brim -- and once the jar comes to rest they doze off, which is also the
// moment the game reports itself idle and the shell's clock stops, so a
// settled jar costs nothing while music decodes.
//
// Physics runs on fixed 1/120 s substeps with position correction and normal
// impulses between at most RD_MAX_ORBS jellies, all in static arrays. The
// world is 240 x 400 logical units; it is drawn at the panel's full
// resolution from per-tier sprites rendered once when the game opens, over a
// cached backdrop, and only the band of rows that changed is recomposed.
//
// The rules (rd_*) are free of LVGL and tested in tests/ribbondrop_physics.c.

#include "game_ribbondrop.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "src/gui/arcade/arcade_scene.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/theme.h"
#include "arcade_config.h"
#include "arcade_compat.h"
#include "src/system/device/clock.h"

// ---------------------------------------------------------------------------
// World (logical 240 x 400)
// ---------------------------------------------------------------------------

#define RD_W 240
#define RD_H 400
#define RD_MAX_ORBS 64 // probes overflow the jar at <= 55; the cap is never what ends a run
#define RD_TIERS 10
#define RD_LEFT 16.0f
#define RD_RIGHT 224.0f
#define RD_RAIL_Y 66.0f
#define RD_DANGER_Y 92.0f
#define RD_FLOOR_Y 364.0f
#define RD_BADGE_Y 382
#define RD_GRAVITY 1000.0f
#define RD_SUBSTEP (1.0f / 120.0f)
#define RD_ITERS 3
#define RD_RESTITUTION 0.42f // jelly on jelly
#define RD_FLOOR_BOUNCE 0.45f
#define RD_WALL_BOUNCE 0.5f
#define RD_BOUNCE_MIN 55.0f // approach speed below which a contact rests instead of bouncing
#define RD_WOBBLE_K 900.0f	// squash spring: ~4.8 Hz
#define RD_WOBBLE_C 12.0f	// and its damping: a wobble rings for about half a second
#define RD_WOBBLE_MAX 0.32f
#define RD_POP_SECS 0.28f
#define RD_SLEEP_SPEED 7.0f
#define RD_SLEEP_SECS 0.45f
#define RD_CALM_SECS 1.2f // still this long, a jelly dozes off
#define RD_DANGER_SECS 1.8f
#define RD_SETTLE_AGE 1.1f
#define RD_DROP_COOLDOWN 0.38f
#define RD_CHAIN_WINDOW 0.9f
#define RD_NUDGE_FULL 10

static const float TIER_R[RD_TIERS] = {8, 11, 14, 17, 21, 25, 29, 33, 37, 42};
// Jelly flavours, small to big: cherry, tangerine, lemon, lime, mint, sky,
// grape, bubblegum, caramel, and the pearl at the top.
static const uint32_t TIER_RGB[RD_TIERS] = {0xFF3B5C, 0xFF8A3D, 0xFFD43D, 0x93E044, 0x2ED1A8,
											0x42A5FF, 0x8A5CFF, 0xFF6FB5, 0xD08C5A, 0xF4EEFF};

typedef struct {
	float x[RD_MAX_ORBS], y[RD_MAX_ORBS], vx[RD_MAX_ORBS], vy[RD_MAX_ORBS], age[RD_MAX_ORBS];
	float sq[RD_MAX_ORBS], sqv[RD_MAX_ORBS]; // squash (+ flat, - tall) and its rate
	float pop[RD_MAX_ORBS];					 // time left of the merge pop-in
	float calm[RD_MAX_ORBS];				 // how long the jelly has been still
	uint8_t tier[RD_MAX_ORBS];
	int count;
	int score;
	int cur, next; // tier of the jelly on the rail, and the one after it
	int meter;	   // nudge charge, 0..RD_NUDGE_FULL
	int chain;	   // merges in the current chain
	float chain_t; // time left to extend the chain
	float accum, still_t, danger_t, cooldown;
	int best_tier;
	bool asleep, over;
	uint32_t rng;
} rd_world_t;

typedef struct {
	int merges;
	int top_tier; // highest tier made this step, or -1
	float mx, my; // where the last merge happened
	bool pearls;  // two top-tier jellies met and vanished
	float impact; // hardest bounce this step (approach speed), for the boing
	int impact_tier;
} rd_events_t;

static float rd_r(int tier) { return TIER_R[tier < 0 ? 0 : (tier >= RD_TIERS ? RD_TIERS - 1 : tier)]; }

static uint32_t rd_rand(rd_world_t *w) {
	uint32_t x = w->rng ? w->rng : 0x2545F491u;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return w->rng = x;
}

// The rail only ever offers the four smallest tiers, weighted toward the
// smallest so the jar fills gradually.
static int rd_deal(rd_world_t *w) {
	static const uint8_t BAG[10] = {0, 0, 0, 1, 1, 1, 2, 2, 3, 3};
	return BAG[rd_rand(w) % 10u];
}

static void rd_new(rd_world_t *w, uint32_t seed) {
	memset(w, 0, sizeof(*w));
	w->rng = seed ? seed : 1u;
	w->cur = rd_deal(w);
	w->next = rd_deal(w);
	w->asleep = true;
}

static int rd_merge_points(int made_tier) { return made_tier * (made_tier + 1) / 2; }

static int rd_add(rd_world_t *w, float x, float y, int tier, float vx, float vy) {
	if (w->count >= RD_MAX_ORBS) return -1;
	int i = w->count++;
	float r = rd_r(tier);
	w->x[i] = fminf(fmaxf(x, RD_LEFT + r), RD_RIGHT - r);
	w->y[i] = y;
	w->vx[i] = vx;
	w->vy[i] = vy;
	w->age[i] = 0.0f;
	w->sq[i] = w->sqv[i] = w->pop[i] = w->calm[i] = 0.0f;
	w->tier[i] = (uint8_t)tier;
	w->asleep = false;
	w->still_t = 0.0f;
	return i;
}

static float rd_clamp_cursor(const rd_world_t *w, float x) {
	float r = rd_r(w->cur);
	return fminf(fmaxf(x, RD_LEFT + r), RD_RIGHT - r);
}

static bool rd_drop(rd_world_t *w, float x) {
	if (w->over || w->cooldown > 0.0f) return false;
	if (w->count >= RD_MAX_ORBS) {
		// A jar that cannot take another jelly is a full jar: end the run
		// rather than refuse the drop and leave the player stuck.
		w->over = true;
		return false;
	}
	// Released from rest, so it gathers speed on the way down and lands with
	// a bounce rather than being fired in.
	int i = rd_add(w, rd_clamp_cursor(w, x), RD_RAIL_Y + 2.0f, w->cur, 0.0f, 0.0f);
	if (i < 0) return false;
	w->sqv[i] = -3.0f; // a little stretch as it lets go
	w->cur = w->next;
	w->next = rd_deal(w);
	w->cooldown = RD_DROP_COOLDOWN;
	return true;
}

static bool rd_nudge(rd_world_t *w) {
	if (w->over || w->meter < RD_NUDGE_FULL || w->count == 0) return false;
	for (int i = 0; i < w->count; i++) {
		// Up and outward from the jar's centre line, so a wedged pair parts.
		float side = w->x[i] < (RD_LEFT + RD_RIGHT) * 0.5f ? -1.0f : 1.0f;
		w->vy[i] -= 230.0f + (float)(rd_rand(w) % 60u);
		w->vx[i] += side * (40.0f + (float)(rd_rand(w) % 50u));
		w->sqv[i] += 6.0f;
		w->calm[i] = 0.0f;
	}
	w->meter = 0;
	w->asleep = false;
	w->still_t = 0.0f;
	return true;
}

// A contact that arrives at `speed` sets the jelly wobbling, harder for a
// harder hit, up to a limit.
static void rd_kick(rd_world_t *w, int i, float speed) {
	w->sqv[i] += fminf(speed, 900.0f) * 0.014f;
}

static void rd_note_impact(rd_events_t *ev, float speed, int tier) {
	if (ev && speed > ev->impact) {
		ev->impact = speed;
		ev->impact_tier = tier;
	}
}

static void rd_substep(rd_world_t *w, float h, rd_events_t *ev) {
	int n = w->count;
	for (int i = 0; i < n; i++) {
		w->vy[i] += RD_GRAVITY * h;
		w->x[i] += w->vx[i] * h;
		w->y[i] += w->vy[i] * h;
		w->age[i] += h;
		// The jelly's spring, semi-implicit so it stays stable at this step.
		w->sqv[i] += (-RD_WOBBLE_K * w->sq[i] - RD_WOBBLE_C * w->sqv[i]) * h;
		w->sq[i] += w->sqv[i] * h;
		if (w->sq[i] > RD_WOBBLE_MAX) w->sq[i] = RD_WOBBLE_MAX, w->sqv[i] = 0.0f;
		if (w->sq[i] < -RD_WOBBLE_MAX) w->sq[i] = -RD_WOBBLE_MAX, w->sqv[i] = 0.0f;
		if (w->pop[i] > 0.0f) w->pop[i] -= h;
	}

	// Pairs that should fuse are collected first and fused after the
	// solver, so a jelly never takes part in two merges in one substep.
	int merge_a[RD_MAX_ORBS / 2], merge_b[RD_MAX_ORBS / 2], merges = 0;
	bool claimed[RD_MAX_ORBS] = {false};

	for (int it = 0; it < RD_ITERS; it++) {
		for (int i = 0; i < n; i++) {
			float ri = rd_r(w->tier[i]);
			for (int j = i + 1; j < n; j++) {
				float rj = rd_r(w->tier[j]);
				float dx = w->x[j] - w->x[i], dy = w->y[j] - w->y[i];
				float rr = ri + rj;
				float d2 = dx * dx + dy * dy;
				if (d2 >= rr * rr) continue;
				if (w->tier[i] == w->tier[j] && !claimed[i] && !claimed[j] && merges < RD_MAX_ORBS / 2) {
					claimed[i] = claimed[j] = true;
					merge_a[merges] = i;
					merge_b[merges] = j;
					merges++;
					continue;
				}
				if (claimed[i] || claimed[j]) continue;
				float d = sqrtf(d2);
				float nx, ny;
				if (d < 1e-4f) {
					nx = 0.0f;
					ny = 1.0f;
					d = 0.0f;
				} else {
					nx = dx / d;
					ny = dy / d;
				}
				float mi = ri * ri, mj = rj * rj, inv = 1.0f / (mi + mj);
				float overlap = rr - d;
				w->x[i] -= nx * overlap * mj * inv;
				w->y[i] -= ny * overlap * mj * inv;
				w->x[j] += nx * overlap * mi * inv;
				w->y[j] += ny * overlap * mi * inv;
				float vn = (w->vx[j] - w->vx[i]) * nx + (w->vy[j] - w->vy[i]) * ny;
				if (vn < 0.0f) {
					// A real hit bounces; a resting contact (gravity's few px/s
					// per substep) just holds, so stacks do not buzz.
					float e = vn < -RD_BOUNCE_MIN ? RD_RESTITUTION : 0.0f;
					float imp = -(1.0f + e) * vn / (1.0f / mi + 1.0f / mj);
					w->vx[i] -= imp / mi * nx;
					w->vy[i] -= imp / mi * ny;
					w->vx[j] += imp / mj * nx;
					w->vy[j] += imp / mj * ny;
					if (e > 0.0f) {
						// The lighter jelly takes more of the squish.
						rd_kick(w, i, -vn * 2.0f * mj * inv);
						rd_kick(w, j, -vn * 2.0f * mi * inv);
						rd_note_impact(ev, -vn, w->tier[i] > w->tier[j] ? w->tier[i] : w->tier[j]);
					}
					// A little tangential friction lets stacks come to rest.
					float tx = -ny, ty = nx;
					float vt = (w->vx[j] - w->vx[i]) * tx + (w->vy[j] - w->vy[i]) * ty;
					float f = vt * 0.08f;
					w->vx[i] += f * tx * mj * inv;
					w->vy[i] += f * ty * mj * inv;
					w->vx[j] -= f * tx * mi * inv;
					w->vy[j] -= f * ty * mi * inv;
				}
			}
		}
		for (int i = 0; i < n; i++) {
			float r = rd_r(w->tier[i]);
			if (w->x[i] < RD_LEFT + r) {
				w->x[i] = RD_LEFT + r;
				if (w->vx[i] < 0.0f) w->vx[i] = w->vx[i] < -40.0f ? -w->vx[i] * RD_WALL_BOUNCE : 0.0f;
			} else if (w->x[i] > RD_RIGHT - r) {
				w->x[i] = RD_RIGHT - r;
				if (w->vx[i] > 0.0f) w->vx[i] = w->vx[i] > 40.0f ? -w->vx[i] * RD_WALL_BOUNCE : 0.0f;
			}
			if (w->y[i] > RD_FLOOR_Y - r) {
				w->y[i] = RD_FLOOR_Y - r;
				if (w->vy[i] > 0.0f) {
					if (w->vy[i] > 70.0f) {
						rd_kick(w, i, w->vy[i]);
						rd_note_impact(ev, w->vy[i], w->tier[i]);
						w->vy[i] = -w->vy[i] * RD_FLOOR_BOUNCE;
					} else {
						w->vy[i] = 0.0f;
					}
				}
				w->vx[i] *= 0.94f;
			}
		}
	}

	// Fuse. Dead slots are compacted once, after every pair is handled, so no
	// index moves while merges are pending.
	for (int m = 0; m < merges; m++) {
		int a = merge_a[m], b = merge_b[m];
		int t = w->tier[a];
		float mx = (w->x[a] + w->x[b]) * 0.5f, my = (w->y[a] + w->y[b]) * 0.5f;
		float mvx = (w->vx[a] + w->vx[b]) * 0.5f, mvy = (w->vy[a] + w->vy[b]) * 0.5f;
		// b leaves; a becomes the fused jelly in place (or leaves too, for two
		// pearls). Reusing a's slot means a full jar never loses the result.
		w->tier[b] = 0xFF;
		w->chain = w->chain_t > 0.0f ? w->chain + 1 : 1;
		w->chain_t = RD_CHAIN_WINDOW;
		float mult = 1.0f + 0.5f * (float)(w->chain - 1);
		if (mult > 2.0f) mult = 2.0f;
		int pts;
		float nr;
		if (t + 1 >= RD_TIERS) {
			pts = 100; // two pearls: the jar's crown, and both leave it
			w->tier[a] = 0xFF;
			nr = rd_r(t);
			if (ev) ev->pearls = true;
		} else {
			pts = rd_merge_points(t + 1);
			// The bigger jelly is held inside the glass from the moment it forms.
			nr = rd_r(t + 1);
			w->x[a] = fminf(fmaxf(mx, RD_LEFT + nr), RD_RIGHT - nr);
			w->y[a] = fminf(my, RD_FLOOR_Y - nr);
			w->vx[a] = mvx;
			w->vy[a] = mvy - 90.0f; // a little hop as it pops in
			w->age[a] = RD_SETTLE_AGE; // a fused jelly is not "new" for the overflow rule
			w->sq[a] = 0.0f;
			w->sqv[a] = -5.0f;
			w->pop[a] = RD_POP_SECS;
			w->calm[a] = 0.0f;
			w->tier[a] = (uint8_t)(t + 1);
			if (t + 1 > w->best_tier) w->best_tier = t + 1;
			if (ev && t + 1 > ev->top_tier) ev->top_tier = t + 1;
		}
		// The pop shoves the neighbours aside -- harder for bigger merges.
		for (int k = 0; k < n; k++) {
			if (k == a || w->tier[k] == 0xFF) continue;
			float dx = w->x[k] - mx, dy = w->y[k] - my;
			float reach = nr + rd_r(w->tier[k]) + 6.0f;
			float d2 = dx * dx + dy * dy;
			if (d2 >= reach * reach || d2 < 1e-6f) continue;
			float d = sqrtf(d2);
			float push = (110.0f + 14.0f * (float)(t + 1)) * (1.0f - 0.5f * d / reach);
			w->vx[k] += dx / d * push;
			w->vy[k] += dy / d * push - 30.0f;
			rd_kick(w, k, push * 0.5f);
			w->calm[k] = 0.0f;
		}
		w->score += (int)lroundf((float)pts * mult);
		if (w->meter < RD_NUDGE_FULL) w->meter++;
		if (ev) {
			ev->merges++;
			ev->mx = mx;
			ev->my = my;
		}
		w->asleep = false;
		w->still_t = 0.0f;
	}
	if (merges) {
		int k = 0;
		for (int i = 0; i < w->count; i++) {
			if (w->tier[i] == 0xFF) continue;
			if (k != i) {
				w->x[k] = w->x[i];
				w->y[k] = w->y[i];
				w->vx[k] = w->vx[i];
				w->vy[k] = w->vy[i];
				w->age[k] = w->age[i];
				w->sq[k] = w->sq[i];
				w->sqv[k] = w->sqv[i];
				w->pop[k] = w->pop[i];
				w->calm[k] = w->calm[i];
				w->tier[k] = w->tier[i];
			}
			k++;
		}
		w->count = k;
	}
}

// Advances the world by `dt` seconds of wall time. Returns true while anything
// still moves (the shell keeps its clock running).
static bool rd_step(rd_world_t *w, float dt, rd_events_t *ev) {
	if (ev) {
		memset(ev, 0, sizeof(*ev));
		ev->top_tier = -1;
	}
	if (dt > 0.1f) dt = 0.1f;
	if (w->cooldown > 0.0f) w->cooldown -= dt;
	if (w->chain_t > 0.0f) {
		w->chain_t -= dt;
		if (w->chain_t <= 0.0f) w->chain = 0;
	}
	if (w->over) return false;
	if (w->asleep) return w->cooldown > 0.0f || w->chain_t > 0.0f;

	w->accum += dt;
	while (w->accum >= RD_SUBSTEP) {
		rd_substep(w, RD_SUBSTEP, ev);
		w->accum -= RD_SUBSTEP;
	}

	float vmax = 0.0f, wobble = 0.0f;
	bool danger = false;
	for (int i = 0; i < w->count; i++) {
		float v = fabsf(w->vx[i]) + fabsf(w->vy[i]);
		if (v > vmax) vmax = v;
		float wb = fabsf(w->sq[i]) * 30.0f + fabsf(w->sqv[i]);
		if (wb > wobble) wobble = wb;
		w->calm[i] = (v < 25.0f && wb < 0.8f) ? w->calm[i] + dt : 0.0f;
		if (w->age[i] >= RD_SETTLE_AGE && w->y[i] - rd_r(w->tier[i]) < RD_DANGER_Y) danger = true;
	}
	w->danger_t = danger ? w->danger_t + dt : 0.0f;
	if (w->danger_t >= RD_DANGER_SECS) {
		w->over = true;
		return false;
	}
	if (vmax < RD_SLEEP_SPEED && wobble < 0.6f) {
		w->still_t += dt;
		if (w->still_t >= RD_SLEEP_SECS && !danger) {
			for (int i = 0; i < w->count; i++) {
				w->vx[i] = w->vy[i] = w->sq[i] = w->sqv[i] = w->pop[i] = 0.0f;
				if (w->calm[i] < RD_CALM_SECS) w->calm[i] = RD_CALM_SECS; // and everyone dozes off
			}
			w->asleep = true;
			w->accum = 0.0f;
		}
	} else {
		w->still_t = 0.0f;
	}
	return true;
}

// Where a jelly dropped at x would come to rest first: the top of the stack
// beneath it, for the guide line.
static float rd_landing_y(const rd_world_t *w, float x) {
	float cr = rd_r(w->cur);
	float best = RD_FLOOR_Y - cr;
	for (int i = 0; i < w->count; i++) {
		float rr = rd_r(w->tier[i]) + cr;
		float dx = fabsf(w->x[i] - x);
		if (dx >= rr) continue;
		float y = w->y[i] - sqrtf(rr * rr - dx * dx);
		if (y < best) best = y;
	}
	return best;
}

// Checkpoint: each jelly packs into three characters of a URL-safe base64
// alphabet -- (y/2 * 120 + x/2) * 10 + tier is below 2^18. Two-pixel precision
// is plenty: a resumed stack re-settles under gravity. Three config values,
// each < 120 chars:
//   ribbondrop_meta "v1:score,rng,cur,next,meter,count"
//   ribbondrop_b0   "v1:" + up to 37 jellies
//   ribbondrop_b1   "v1:" + the rest (up to 27)
#define RD_B0_ORBS 37
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int b64_index(char c) {
	const char *p = c ? strchr(B64, c) : NULL;
	return p ? (int)(p - B64) : -1;
}

static void rd_pack_orbs(const rd_world_t *w, int from, int to, char *out, size_t out_sz) {
	size_t pos = (size_t)snprintf(out, out_sz, "v1:");
	for (int i = from; i < to && pos + 4 <= out_sz; i++) {
		int xq = (int)lroundf(fminf(fmaxf(w->x[i], 0.0f), 239.0f) * 0.5f);
		int yq = (int)lroundf(fminf(fmaxf(w->y[i], 0.0f), 399.0f) * 0.5f);
		if (xq > 119) xq = 119;
		if (yq > 199) yq = 199;
		uint32_t v = ((uint32_t)yq * 120u + (uint32_t)xq) * 10u + (w->tier[i] % RD_TIERS);
		out[pos++] = B64[(v >> 12) & 63];
		out[pos++] = B64[(v >> 6) & 63];
		out[pos++] = B64[v & 63];
	}
	out[pos] = '\0';
}

static bool rd_unpack_orbs(rd_world_t *w, const char *s, int expect) {
	if (!s || strncmp(s, "v1:", 3) != 0 || strlen(s) != 3 + (size_t)expect * 3) return false;
	s += 3;
	for (int k = 0; k < expect; k++, s += 3) {
		uint32_t v = 0;
		for (int c = 0; c < 3; c++) {
			int d = b64_index(s[c]);
			if (d < 0) return false;
			v = (v << 6) | (uint32_t)d;
		}
		int t = (int)(v % 10u);
		v /= 10u;
		int xq = (int)(v % 120u), yq = (int)(v / 120u);
		if (yq > 199 || w->count >= RD_MAX_ORBS) return false;
		int i = w->count++;
		w->x[i] = (float)(xq * 2);
		w->y[i] = (float)(yq * 2);
		w->vx[i] = w->vy[i] = 0.0f;
		w->sq[i] = w->sqv[i] = w->pop[i] = 0.0f;
		w->calm[i] = RD_CALM_SECS;
		w->age[i] = RD_SETTLE_AGE;
		w->tier[i] = (uint8_t)t;
		if (t > w->best_tier) w->best_tier = t;
	}
	return true;
}

static bool rd_format(const rd_world_t *w, char *meta, size_t meta_sz, char *b0, size_t b0_sz, char *b1,
					  size_t b1_sz) {
	int n = snprintf(meta, meta_sz, "v1:%d,%lu,%d,%d,%d,%d", w->score, (unsigned long)w->rng, w->cur, w->next,
					 w->meter, w->count);
	if (n <= 0 || (size_t)n >= meta_sz) return false;
	int split = w->count < RD_B0_ORBS ? w->count : RD_B0_ORBS;
	rd_pack_orbs(w, 0, split, b0, b0_sz);
	rd_pack_orbs(w, split, w->count, b1, b1_sz);
	return true;
}

static bool rd_parse(rd_world_t *out, const char *meta, const char *b0, const char *b1) {
	if (!meta || strncmp(meta, "v1:", 3) != 0) return false;
	rd_world_t w;
	memset(&w, 0, sizeof(w));
	unsigned long rng = 0;
	int count = 0, consumed = 0;
	if (sscanf(meta + 3, "%d,%lu,%d,%d,%d,%d%n", &w.score, &rng, &w.cur, &w.next, &w.meter, &count, &consumed) != 6 ||
		meta[3 + consumed] != '\0') {
		return false;
	}
	if (w.score < 0 || rng == 0 || rng > 0xffffffffUL || w.cur < 0 || w.cur > 3 || w.next < 0 || w.next > 3 ||
		w.meter < 0 || w.meter > RD_NUDGE_FULL || count < 0 || count > RD_MAX_ORBS) {
		return false;
	}
	w.rng = (uint32_t)rng;
	int split = count < RD_B0_ORBS ? count : RD_B0_ORBS;
	if (!rd_unpack_orbs(&w, b0, split) || !rd_unpack_orbs(&w, b1, count - split)) return false;
	w.asleep = false; // let the restored stack settle under gravity
	*out = w;
	return true;
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

typedef struct {
	int x1, y1, x2, y2; // inclusive; empty when x1 > x2
} rd_rect_t;

static const rd_rect_t RECT_NONE = {1, 1, 0, 0};

static bool rect_empty(rd_rect_t r) { return r.x1 > r.x2 || r.y1 > r.y2; }

static rd_rect_t rect_union(rd_rect_t a, rd_rect_t b) {
	if (rect_empty(a)) return b;
	if (rect_empty(b)) return a;
	return (rd_rect_t){LV_MIN(a.x1, b.x1), LV_MIN(a.y1, b.y1), LV_MAX(a.x2, b.x2), LV_MAX(a.y2, b.y2)};
}

// One jelly rendered once, at the panel's scale: colour plus coverage.
typedef struct {
	int d;		  // square side
	float r;	  // radius in panel pixels
	uint16_t *c;  // d*d colours
	uint8_t *a;	  // d*d alpha
} rd_sprite_t;

typedef enum { FACE_NORMAL, FACE_SLEEP, FACE_WHEE, FACE_HAPPY, FACE_WORRY } rd_face_t;

typedef struct {
	float cx, cy;	// centre on the panel
	float rx, ry;	// drawn radii, after squash and pop
	float lookx;	// eye offset, px
	float looky;
	rd_face_t face;
	int tier;
	rd_rect_t box;
} rd_orb_draw_t;

typedef struct {
	arcade_shell_t *shell;
	rd_world_t w;
	arcade_particles_t sparks;
	float cursor_x;
	float time_s;
	float bounce_sfx_t;
	bool dragging;
	bool press_on_badge;
	float press_x;
	bool daily;
	bool config_dirty;
	bool save_pending;
	bool scene_dirty;
	lv_obj_t *mode_btn, *mode_lbl;

	// Panel transform: logical (x, y) lands at (ox + x*k, oy + y*k).
	float k;
	float ox, oy;

	uint16_t *bg; // the backdrop with the jar, panel-sized; NULL if it did not fit
	int bg_w, bg_h;
	uint8_t *sprite_mem;
	rd_sprite_t spr[RD_TIERS];

	// What is on screen now, to find what changed.
	bool force_full;
	int drawn_count;
	uint64_t drawn_sig[RD_MAX_ORBS];
	rd_rect_t drawn_box[RD_MAX_ORBS];
	uint64_t rail_sig;
	rd_rect_t rail_box;
	int danger_drawn;
	uint32_t badge_sig;
	rd_rect_t particles_box;
} rd_ctx_t;

static rd_ctx_t g_rd;

static uint16_t rgb_to_565(uint32_t rgb) { return arcade_rgb565((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

static float SX(const rd_ctx_t *ctx, float lx) { return ctx->ox + lx * ctx->k; }
// The first panel row of the band being composed; the fb drawn into starts
// there. Every coordinate in the drawing code is an absolute panel coordinate
// and this offset is taken off only where a pixel is touched, as a whole
// number: computing in band-relative floats instead rounds differently from a
// full redraw, and leaves one-pixel seams where the two meet.
static int g_yo;

static float SY(const rd_ctx_t *ctx, float ly) { return ctx->oy + ly * ctx->k; }
// The fb row for a logical y. Floored, not truncated, so rows above the band
// stay consistent too.
static int IY(const rd_ctx_t *ctx, float ly) { return (int)floorf(SY(ctx, ly)) - g_yo; }
static int ROW(float y) { return (int)floorf(y) - g_yo; }

// Anti-aliased disc, for the small things a face is made of.
static void aa_disc(arcade_fb_t *fb, float cx, float cy, float r, uint16_t color, uint8_t alpha) {
	if (r <= 0.2f || alpha == 0) return;
	int y1 = LV_MAX(g_yo, (int)floorf(cy - r - 1)), y2 = LV_MIN(g_yo + fb->h - 1, (int)ceilf(cy + r + 1));
	int x1 = LV_MAX(0, (int)floorf(cx - r - 1)), x2 = LV_MIN(fb->w - 1, (int)ceilf(cx + r + 1));
	for (int y = y1; y <= y2; y++) {
		float dy = (float)y + 0.5f - cy;
		uint16_t *row = fb->pixels + (y - g_yo) * fb->w;
		for (int x = x1; x <= x2; x++) {
			float dx = (float)x + 0.5f - cx;
			float cov = r + 0.5f - sqrtf(dx * dx + dy * dy);
			if (cov <= 0.0f) continue;
			int a = cov >= 1.0f ? alpha : (int)(cov * (float)alpha);
			row[x] = arcade_blend565(row[x], color, (uint8_t)a);
		}
	}
}

// A thick anti-aliased stroke along an arc (y down: 0..pi is the bottom half).
static void aa_arc(arcade_fb_t *fb, float cx, float cy, float r, float th, float a0, float a1, uint16_t color,
				   uint8_t alpha) {
	int steps = LV_MAX(4, (int)(fabsf(a1 - a0) * r / 1.5f));
	for (int i = 0; i <= steps; i++) {
		float a = a0 + (a1 - a0) * (float)i / (float)steps;
		aa_disc(fb, cx + r * cosf(a), cy + r * sinf(a), th * 0.5f, color, alpha);
	}
}

// Nearest-neighbour scaled blit with per-pixel alpha, clipped to the fb.
static void blit_sprite(arcade_fb_t *fb, const rd_sprite_t *s, float cx, float cy, float rx, float ry) {
	float sx = rx / s->r, sy = ry / s->r;
	float half_w = (float)s->d * 0.5f * sx, half_h = (float)s->d * 0.5f * sy;
	int x1 = (int)floorf(cx - half_w), x2 = (int)ceilf(cx + half_w);
	int y1 = (int)floorf(cy - half_h), y2 = (int)ceilf(cy + half_h);
	int cx1 = LV_MAX(0, x1), cx2 = LV_MIN(fb->w - 1, x2);
	int cy1 = LV_MAX(g_yo, y1), cy2 = LV_MIN(g_yo + fb->h - 1, y2);
	if (cx1 > cx2 || cy1 > cy2) return;
	// 16.16 steps through the source along a row. The source row is worked
	// out afresh for every destination row, never accumulated: a band that
	// starts halfway down must pick exactly the rows a full redraw would.
	int32_t stepx = (int32_t)(65536.0f / sx);
	int32_t u0 = (int32_t)(((float)cx1 + 0.5f - (cx - half_w)) / sx * 65536.0f);
	float top = cy - half_h;
	for (int y = cy1; y <= cy2; y++) {
		int sv = (int)floorf(((float)y + 0.5f - top) / sy);
		if (sv < 0 || sv >= s->d) continue;
		const uint16_t *sc = s->c + sv * s->d;
		const uint8_t *sa = s->a + sv * s->d;
		uint16_t *row = fb->pixels + (y - g_yo) * fb->w;
		int32_t u = u0;
		for (int x = cx1; x <= cx2; x++, u += stepx) {
			int su = u >> 16;
			if (su < 0 || su >= s->d) continue;
			uint8_t a = sa[su];
			if (a) row[x] = arcade_blend565(row[x], sc[su], a);
		}
	}
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Glossy jelly: lit from the upper left, glowing from inside toward the
// bottom, darker at the rim with a thin backlit edge, and a candy-shine
// highlight. The pearl at the top shimmers pink to aqua across its face.
static void render_sprite(rd_sprite_t *s, int tier) {
	uint32_t rgb = TIER_RGB[tier];
	float br = (float)((rgb >> 16) & 0xFF) / 255.0f, bg = (float)((rgb >> 8) & 0xFF) / 255.0f,
		  bb = (float)(rgb & 0xFF) / 255.0f;
	float R = s->r, c = (float)(s->d - 1) * 0.5f;
	for (int y = 0; y < s->d; y++) {
		for (int x = 0; x < s->d; x++) {
			int i = y * s->d + x;
			float dx = ((float)x - c) / R, dy = ((float)y - c) / R;
			float dist = sqrtf(dx * dx + dy * dy);
			float cov = clampf(R + 0.5f - dist * R, 0.0f, 1.0f);
			if (cov <= 0.0f) {
				s->a[i] = 0;
				s->c[i] = 0;
				continue;
			}
			float nd = fminf(dist, 1.0f);
			float nz = sqrtf(fmaxf(0.0f, 1.0f - nd * nd));
			float r = br, g = bg, b = bb;
			if (tier == RD_TIERS - 1) {
				float t = clampf(0.5f + 0.6f * dx - 0.3f * dy, 0.0f, 1.0f);
				r = 1.0f - 0.18f * t;
				g = 0.86f + 0.1f * t;
				b = 0.95f + 0.05f * t;
			}
			float light = 0.5f + 0.5f * (-0.45f * dx - 0.55f * dy + 0.7f * nz);
			float shade = 0.5f + 0.62f * light;
			float cr = r * shade, cg = g * shade, cb = b * shade;
			// Inner glow toward the bottom: light passing through the jelly.
			float glow = clampf(0.55f * dy + 0.2f, 0.0f, 1.0f) * nz * 0.55f;
			cr += ((r + (1 - r) * 0.45f) - cr) * glow;
			cg += ((g + (1 - g) * 0.45f) - cg) * glow;
			cb += ((b + (1 - b) * 0.45f) - cb) * glow;
			// Rim: deeper colour, then a thin backlit edge along the bottom.
			float rim = clampf((nd - 0.8f) / 0.2f, 0.0f, 1.0f);
			cr += (r * 0.5f - cr) * rim * 0.55f;
			cg += (g * 0.5f - cg) * rim * 0.55f;
			cb += (b * 0.5f - cb) * rim * 0.55f;
			float back = rim * clampf(dy * 1.3f, 0.0f, 1.0f) * 0.6f;
			cr += ((r + (1 - r) * 0.6f) - cr) * back;
			cg += ((g + (1 - g) * 0.6f) - cg) * back;
			cb += ((b + (1 - b) * 0.6f) - cb) * back;
			// Candy shine: a soft-edged oval up and to the left, and a dot.
			float ex = (dx + 0.34f) / 0.34f, ey = (dy + 0.5f) / 0.19f;
			float e = ex * ex + ey * ey;
			float shine = e < 1.0f ? clampf((1.0f - e) * 2.6f, 0.0f, 1.0f) * 0.82f : 0.0f;
			float px = (dx - 0.46f) / 0.09f, py = (dy + 0.22f) / 0.09f;
			float dot = px * px + py * py;
			if (dot < 1.0f) shine = fmaxf(shine, clampf((1.0f - dot) * 2.0f, 0.0f, 1.0f) * 0.6f);
			cr += (1.0f - cr) * shine;
			cg += (1.0f - cg) * shine;
			cb += (1.0f - cb) * shine;
			s->c[i] = arcade_rgb565((uint8_t)(clampf(cr, 0, 1) * 255.0f), (uint8_t)(clampf(cg, 0, 1) * 255.0f),
									(uint8_t)(clampf(cb, 0, 1) * 255.0f));
			// The edge of the jelly is slightly see-through; the body is solid.
			s->a[i] = (uint8_t)(cov * (nd > 0.93f ? 225.0f : 255.0f));
		}
	}
}

static void free_caches(rd_ctx_t *ctx) {
	free(ctx->sprite_mem);
	ctx->sprite_mem = NULL;
	memset(ctx->spr, 0, sizeof(ctx->spr));
	free(ctx->bg);
	ctx->bg = NULL;
}

static bool build_sprites(rd_ctx_t *ctx) {
	size_t total = 0;
	int side[RD_TIERS];
	for (int t = 0; t < RD_TIERS; t++) {
		side[t] = 2 * (int)ceilf(TIER_R[t] * ctx->k) + 4;
		total += (size_t)side[t] * (size_t)side[t] * 3u;
	}
	ctx->sprite_mem = malloc(total);
	if (!ctx->sprite_mem) return false;
	uint8_t *p = ctx->sprite_mem;
	for (int t = 0; t < RD_TIERS; t++) {
		rd_sprite_t *s = &ctx->spr[t];
		s->d = side[t];
		s->r = TIER_R[t] * ctx->k;
		size_t n = (size_t)s->d * (size_t)s->d;
		s->c = (uint16_t *)p;
		p += n * 2u;
		s->a = p;
		p += n;
		render_sprite(s, t);
	}
	return true;
}

// A satin bow: two loops, two tails, a knot. `s` is its half-width.
static void draw_bow(arcade_fb_t *fb, float x, float y, float s, uint16_t color) {
	uint16_t dark = arcade_blend565(color, 0x0000, 90), light = arcade_blend565(color, 0xFFFF, 110);
	for (int side = -1; side <= 1; side += 2) {
		float tx[4] = {x, x + side * s * 0.35f, x + side * s * 0.55f, x + side * s * 0.1f};
		float ty[4] = {y - g_yo, y + s * 0.95f - g_yo, y + s * 0.8f - g_yo, y - g_yo};
		arcade_fb_fill_quad(fb, tx, ty, dark, 255);
		float lx[4] = {x, x + side * s, x + side * s * 0.92f, x};
		float ly[4] = {y - s * 0.1f - g_yo, y - s * 0.62f - g_yo, y + s * 0.5f - g_yo, y + s * 0.1f - g_yo};
		arcade_fb_fill_quad(fb, lx, ly, color, 255);
		aa_disc(fb, x + side * s * 0.78f, y - s * 0.06f, s * 0.42f, color, 255);
		aa_disc(fb, x + side * s * 0.7f, y - s * 0.26f, s * 0.14f, light, 200);
	}
	aa_disc(fb, x, y, s * 0.3f, dark, 255);
	aa_disc(fb, x - s * 0.08f, y - s * 0.1f, s * 0.11f, light, 220);
}

static uint16_t bow_color(int tier) {
	if (tier == RD_TIERS - 1) return rgb_to_565(0xFFC93C); // gold for the pearl
	if (tier == 7) return rgb_to_565(0xFFFFFF);			   // white on bubblegum
	return rgb_to_565(0xFF4FA0);
}

static void draw_face(arcade_fb_t *fb, const rd_orb_draw_t *o, float R) {
	const uint16_t ink = rgb_to_565(0x2A1430);
	float ex = R * 0.32f * (o->rx / R);
	float ey = o->cy - R * 0.06f * (o->ry / R) + o->looky;
	float cx = o->cx + o->lookx;
	float er = fmaxf(1.5f, R * 0.12f);
	float th = fmaxf(1.4f, R * 0.07f);
	float my = ey + R * 0.2f;

	if (o->tier >= 1) {
		uint16_t blush = rgb_to_565(0xFF7AA8);
		aa_disc(fb, cx - ex * 1.35f, my, R * 0.12f, blush, 90);
		aa_disc(fb, cx + ex * 1.35f, my, R * 0.12f, blush, 90);
	}
	switch (o->face) {
	case FACE_SLEEP:
		for (int s = -1; s <= 1; s += 2) aa_arc(fb, cx + s * ex, ey - er * 0.4f, er, th, 0.35f, 2.79f, ink, 230);
		aa_arc(fb, cx, my - R * 0.06f, R * 0.09f, th, 0.4f, 2.74f, ink, 220);
		break;
	case FACE_HAPPY:
		for (int s = -1; s <= 1; s += 2) aa_arc(fb, cx + s * ex, ey + er * 0.5f, er, th, 3.54f, 5.88f, ink, 240);
		// A wide open grin: a thick crescent, and a tongue.
		aa_arc(fb, cx, my - R * 0.08f, R * 0.11f, fmaxf(2.0f, R * 0.13f), 0.15f, 2.99f, ink, 255);
		aa_disc(fb, cx, my + R * 0.06f, R * 0.06f, rgb_to_565(0xFF6B8B), 255);
		break;
	case FACE_WHEE:
		for (int s = -1; s <= 1; s += 2) {
			aa_disc(fb, cx + s * ex, ey, er * 1.25f, ink, 255);
			aa_disc(fb, cx + s * ex - er * 0.4f, ey - er * 0.45f, er * 0.5f, 0xFFFF, 255);
		}
		aa_disc(fb, cx, my + R * 0.04f, R * 0.1f, ink, 255);
		break;
	case FACE_WORRY:
		for (int s = -1; s <= 1; s += 2) {
			aa_disc(fb, cx + s * ex, ey, er, ink, 255);
			aa_disc(fb, cx + s * ex - er * 0.35f, ey - er * 0.4f, er * 0.4f, 0xFFFF, 255);
		}
		aa_arc(fb, cx, my + R * 0.12f, R * 0.12f, th, 3.6f, 5.82f, ink, 230); // frown
		aa_disc(fb, o->cx + R * 0.62f, o->cy - R * 0.42f, R * 0.11f, rgb_to_565(0x9FE3FF), 230);
		break;
	default:
		for (int s = -1; s <= 1; s += 2) {
			aa_disc(fb, cx + s * ex, ey, er, ink, 255);
			aa_disc(fb, cx + s * ex - er * 0.35f, ey - er * 0.4f, er * 0.42f, 0xFFFF, 255);
		}
		aa_arc(fb, cx, my - R * 0.04f, R * 0.12f, th, 0.45f, 2.69f, ink, 235);
		break;
	}
}

// Where and how jelly i is drawn this frame (box in absolute panel rows).
static void orb_layout(const rd_ctx_t *ctx, int i, rd_orb_draw_t *o) {
	const rd_world_t *w = &ctx->w;
	int t = w->tier[i];
	float R = TIER_R[t] * ctx->k;
	float s = w->sq[i] * 0.75f;
	float grow = 1.0f;
	if (w->pop[i] > 0.0f) {
		float p = 1.0f - w->pop[i] / RD_POP_SECS; // 0 -> 1
		grow = 0.72f + 0.28f * p + 0.22f * sinf(3.14159f * p) * (1.0f - 0.3f * p);
	}
	o->tier = t;
	o->rx = R * (1.0f + s) * grow;
	o->ry = R / (1.0f + s) * grow;
	o->cx = ctx->ox + w->x[i] * ctx->k;
	o->cy = ctx->oy + w->y[i] * ctx->k + (R - o->ry); // squashed jellies sit on what holds them
	float speed = fabsf(w->vx[i]) + fabsf(w->vy[i]);
	o->lookx = clampf(w->vx[i] / 400.0f, -1.0f, 1.0f) * R * 0.06f;
	o->looky = clampf(w->vy[i] / 400.0f, -1.0f, 1.0f) * R * 0.06f;
	if (w->pop[i] > 0.0f) {
		o->face = FACE_HAPPY;
	} else if (w->danger_t > 0.0f && w->y[i] - rd_r(t) < RD_DANGER_Y + 14.0f) {
		o->face = FACE_WORRY;
	} else if (speed > 260.0f) {
		o->face = FACE_WHEE;
	} else if (w->calm[i] >= RD_CALM_SECS) {
		o->face = FACE_SLEEP;
		o->lookx = o->looky = 0.0f;
	} else {
		o->face = FACE_NORMAL;
	}
	// Snapped to the half-pixel grid the change signature uses, so a jelly
	// whose signature did not change is drawn exactly as it already is.
	o->cx = roundf(o->cx * 2.0f) * 0.5f;
	o->cy = roundf(o->cy * 2.0f) * 0.5f;
	o->rx = roundf(o->rx * 2.0f) * 0.5f;
	o->ry = roundf(o->ry * 2.0f) * 0.5f;
	o->lookx = roundf(o->lookx * 2.0f) * 0.5f;
	o->looky = roundf(o->looky * 2.0f) * 0.5f;
	float top = t >= 4 ? R * 0.7f : 0.0f; // room for the bow
	o->box = (rd_rect_t){(int)floorf(o->cx - o->rx) - 3, (int)floorf(o->cy - o->ry - top) - 3,
						 (int)ceilf(o->cx + o->rx) + 3, (int)ceilf(o->cy + o->ry) + 3};
}

static uint64_t orb_sig(const rd_orb_draw_t *o) {
	uint64_t x = (uint64_t)(lroundf(o->cx * 2.0f) & 0x7FF);
	uint64_t y = (uint64_t)(lroundf(o->cy * 2.0f) & 0x7FF);
	uint64_t rx = (uint64_t)(lroundf(o->rx * 2.0f) & 0x3FF);
	uint64_t ry = (uint64_t)(lroundf(o->ry * 2.0f) & 0x3FF);
	uint64_t look = (uint64_t)((lroundf(o->lookx * 2.0f) + 16) & 0x1F) << 5 | ((lroundf(o->looky * 2.0f) + 16) & 0x1F);
	return x | y << 11 | rx << 22 | ry << 32 | (uint64_t)o->face << 42 | (uint64_t)o->tier << 45 | look << 49;
}

static void draw_orb(rd_ctx_t *ctx, arcade_fb_t *fb, rd_orb_draw_t *o) {
	float R = TIER_R[o->tier] * ctx->k;
	float cy = o->cy;
	if (ctx->spr[o->tier].c) {
		blit_sprite(fb, &ctx->spr[o->tier], o->cx, cy, o->rx, o->ry);
	} else {
		aa_disc(fb, o->cx, cy, o->rx, rgb_to_565(TIER_RGB[o->tier]), 255);
	}
	draw_face(fb, o, fminf(o->rx, o->ry));
	if (o->tier >= 4) draw_bow(fb, o->cx + o->rx * 0.42f, cy - o->ry * 0.86f, R * 0.34f, bow_color(o->tier));
}

// The backdrop, drawn once per open: a night-time sweet-shop window -- deep
// plum to ink, warm out-of-focus lights, a satin ribbon sweeping behind --
// and the glass jar with its ribbon tied at the neck.
static void paint_backdrop(rd_ctx_t *ctx, arcade_fb_t *b) {
	int w = b->w, h = b->h;
	g_yo = 0;
	arcade_fb_fill_vgrad(b, 0, h - 1, rgb_to_565(0x2A1240), rgb_to_565(0x0C0F2A));

	static const struct {
		float x, y, r;
		uint32_t c;
	} BOKEH[] = {{0.08f, 0.10f, 34, 0xFFB86B}, {0.86f, 0.16f, 46, 0xFF6FB5}, {0.70f, 0.05f, 22, 0x7FE7FF},
				 {0.20f, 0.34f, 26, 0xB78CFF}, {0.94f, 0.42f, 30, 0xFFD43D}, {0.04f, 0.58f, 40, 0x42A5FF},
				 {0.90f, 0.70f, 36, 0xFF8A3D}, {0.14f, 0.84f, 30, 0x2ED1A8}, {0.80f, 0.92f, 44, 0xFF3B5C},
				 {0.48f, 0.97f, 28, 0xB78CFF}, {0.36f, 0.06f, 18, 0xFFFFFF}};
	for (size_t i = 0; i < sizeof(BOKEH) / sizeof(BOKEH[0]); i++) {
		float r = BOKEH[i].r * ctx->k * 0.5f;
		uint16_t c = rgb_to_565(BOKEH[i].c);
		int x = (int)(BOKEH[i].x * (float)w), y = (int)(BOKEH[i].y * (float)h);
		arcade_fb_fill_circle_alpha(b, x, y, (int)r, c, 26);
		arcade_fb_fill_circle_alpha(b, x, y, (int)(r * 0.82f), c, 24);
		arcade_fb_fill_circle_alpha(b, x, y, (int)(r * 0.6f), c, 22);
	}

	// Satin ribbon: a wide band along a lazy S, its shade following the fold.
	uint16_t deep = rgb_to_565(0x7A1E5C), sheen = rgb_to_565(0xFF9CCB);
	float prev_x[2] = {0}, prev_y[2] = {0};
	for (int i = 0; i <= 64; i++) {
		float t = (float)i / 64.0f;
		float x = -0.15f * (float)w + t * 1.3f * (float)w;
		float y = (float)h * (0.56f + 0.16f * sinf(t * 5.2f + 0.6f));
		float dydx = (float)h * 0.16f * 5.2f * cosf(t * 5.2f + 0.6f) / (1.3f * (float)w);
		float half = (float)w * (0.07f + 0.035f * sinf(t * 7.0f));
		float nl = sqrtf(1.0f + dydx * dydx);
		float nx = -dydx / nl * half, ny = 1.0f / nl * half;
		float cur_x[2] = {x - nx, x + nx}, cur_y[2] = {y - ny, y + ny};
		if (i > 0) {
			float fold = 0.5f + 0.5f * cosf(t * 11.0f);
			uint16_t col = arcade_blend565(deep, sheen, (uint8_t)(fold * 200.0f));
			float qx[4] = {prev_x[0], cur_x[0], cur_x[1], prev_x[1]};
			float qy[4] = {prev_y[0], cur_y[0], cur_y[1], prev_y[1]};
			arcade_fb_fill_quad(b, qx, qy, col, 120);
		}
		memcpy(prev_x, cur_x, sizeof(prev_x));
		memcpy(prev_y, cur_y, sizeof(prev_y));
	}

	// The jar.
	float k = ctx->k;
	int L = (int)lroundf(SX(ctx, RD_LEFT)), R = (int)lroundf(SX(ctx, RD_RIGHT));
	int top = (int)lroundf(SY(ctx, RD_DANGER_Y - 16.0f)), F = (int)lroundf(SY(ctx, RD_FLOOR_Y));
	int tw = LV_MAX(4, (int)lroundf(3.0f * k));
	uint16_t glass = rgb_to_565(0xD8E6FF);
	arcade_fb_fill_rect_alpha(b, L, top, R - L, F - top, rgb_to_565(0x0A0820), 150);
	arcade_fb_fill_rect_alpha(b, L + tw, top + (int)(10 * k), (int)(5 * k), F - top - (int)(40 * k), 0xFFFF, 22);
	arcade_fb_fill_rect_alpha(b, L + tw + (int)(7 * k), top + (int)(14 * k), (int)(2 * k), F - top - (int)(80 * k),
							  0xFFFF, 18);
	arcade_fb_fill_rect_alpha(b, L - tw, top, tw, F - top, glass, 95);
	arcade_fb_fill_rect_alpha(b, R, top, tw, F - top, glass, 95);
	arcade_fb_fill_rrect_alpha(b, L - tw, F, R - L + 2 * tw, tw + 2, tw / 2, glass, 130);
	arcade_fb_vline(b, L - tw, top, F, 0xFFFF, 120);
	arcade_fb_vline(b, R + tw - 1, top, F, 0xFFFF, 60);
	arcade_fb_vline(b, L - 1, top, F, 0xFFFF, 70);
	// Lip, then the ribbon tied round the neck with its bow on the right.
	int lip_h = LV_MAX(5, (int)(5 * k));
	arcade_fb_fill_rrect_alpha(b, L - tw - 4, top - lip_h, R - L + 2 * tw + 8, lip_h, lip_h / 2, glass, 170);
	arcade_fb_hline(b, L - tw, R + tw, top - lip_h + 1, 0xFFFF, 200);
	int band = LV_MAX(6, (int)(6 * k));
	uint16_t pink = rgb_to_565(0xFF4FA0);
	arcade_fb_fill_rect(b, L - tw, top, R - L + 2 * tw, band, pink);
	arcade_fb_hline(b, L - tw, R + tw, top + 1, rgb_to_565(0xFF9CCB), 255);
	arcade_fb_hline(b, L - tw, R + tw, top + band - 1, arcade_blend565(pink, 0x0000, 90), 255);
	draw_bow(b, (float)R - 30.0f * k, (float)top + (float)band * 0.5f, 13.0f * k, pink);
}

static bool build_backdrop(rd_ctx_t *ctx, arcade_fb_t *fb) {
	ctx->bg = malloc((size_t)fb->w * (size_t)fb->h * sizeof(uint16_t));
	if (!ctx->bg) return false;
	ctx->bg_w = fb->w;
	ctx->bg_h = fb->h;
	arcade_fb_t b;
	memset(&b, 0, sizeof(b));
	b.w = fb->w;
	b.h = fb->h;
	b.pixels = ctx->bg;
	paint_backdrop(ctx, &b);
	return true;
}

static void compute_layout(rd_ctx_t *ctx, arcade_fb_t *fb) {
	int sw = fb->w > 0 ? fb->w : 480, sh = fb->h > 0 ? fb->h : 800;
	ctx->k = fminf((float)sw / (float)RD_W, (float)sh / (float)RD_H);
	ctx->ox = ((float)sw - (float)RD_W * ctx->k) * 0.5f;
	ctx->oy = ((float)sh - (float)RD_H * ctx->k) * 0.5f;
}

static void ensure_caches(rd_ctx_t *ctx) {
	arcade_fb_t *fb = arcade_shell_fb(ctx->shell);
	if (!fb || !fb->pixels) return;
	if (ctx->bg && (ctx->bg_w != fb->w || ctx->bg_h != fb->h)) free_caches(ctx);
	compute_layout(ctx, fb);
	if (!ctx->sprite_mem && !build_sprites(ctx)) {
		fprintf(stderr, "ribbondrop: no memory for sprites, drawing plain discs\n");
	}
	if (!ctx->bg && !build_backdrop(ctx, fb)) {
		fprintf(stderr, "ribbondrop: no memory for the backdrop cache\n");
	}
	ctx->force_full = true;
}

static bool particles_alive(const arcade_particles_t *p) {
	for (int i = 0; i < ARCADE_PARTICLES_MAX; i++) {
		if (p->items[i].active) return true;
	}
	return false;
}

static rd_rect_t particles_rect(const arcade_particles_t *p) {
	rd_rect_t r = RECT_NONE;
	for (int i = 0; i < ARCADE_PARTICLES_MAX; i++) {
		const arcade_particle_t *pt = &p->items[i];
		if (!pt->active) continue;
		int s = (int)ceilf(pt->size) + 3;
		r = rect_union(r, (rd_rect_t){(int)pt->x - s, (int)pt->y - s, (int)pt->x + s, (int)pt->y + s});
	}
	return r;
}

// The rail, the hanging jelly, its guide line and the next-up preview.
// What the rail is drawn from, snapped so that equal signatures draw equally.
static float rail_cursor(const rd_ctx_t *ctx, bool playing) {
	float cx = playing ? rd_clamp_cursor(&ctx->w, ctx->cursor_x) : 120.0f;
	return roundf(cx * ctx->k) / ctx->k;
}
static float rail_land(const rd_ctx_t *ctx, float cx) { return roundf(rd_landing_y(&ctx->w, cx)); }
static float pulse_step(float pulse) { return floorf(pulse * 12.0f) / 12.0f; }

static void rail_layout(const rd_ctx_t *ctx, bool playing, float pulse, uint64_t *sig, rd_rect_t *box) {
	const rd_world_t *w = &ctx->w;
	float k = ctx->k;
	float cx = rail_cursor(ctx, playing);
	bool ready = w->cooldown <= 0.0f;
	bool show = !w->over;
	int land = playing ? (int)rail_land(ctx, cx) : 0;
	int pb = (int)(pulse_step(pulse) * 12.0f + 0.5f);
	*sig = (uint64_t)(lroundf(cx * k) & 0x3FF) | (uint64_t)(ready && show) << 10 | (uint64_t)w->cur << 11 |
		   (uint64_t)w->next << 15 | (uint64_t)ctx->dragging << 19 | (uint64_t)(land & 0x1FF) << 20 |
		   (uint64_t)playing << 29 | (uint64_t)(pb & 0x1F) << 30 | (uint64_t)show << 35;
	float bottom = playing && show ? (float)land + rd_r(w->cur) + 4.0f : RD_RAIL_Y + rd_r(w->cur) + 4.0f;
	*box = (rd_rect_t){(int)SX(ctx, RD_LEFT) - 6, (int)(ctx->oy + 20.0f * k),
					   (int)SX(ctx, RD_RIGHT) + 6, (int)(ctx->oy + bottom * k) + 4};
}

static void draw_rail(rd_ctx_t *ctx, arcade_fb_t *fb, bool playing, float pulse) {
	rd_world_t *w = &ctx->w;
	float k = ctx->k;
	pulse = pulse_step(pulse);
	float rail_y = SY(ctx, RD_RAIL_Y - 14.0f);
	uint8_t glow = (uint8_t)LV_CLAMP(110, 110 + (int)(pulse * 140.0f), 250);
	int th = LV_MAX(2, (int)lroundf(1.5f * k));
	arcade_fb_draw_line_thick(fb, (int)SX(ctx, RD_LEFT), ROW(rail_y), (int)SX(ctx, RD_RIGHT), ROW(rail_y), th,
							  rgb_to_565(0xFF7AB8), glow);
	aa_disc(fb, SX(ctx, RD_LEFT), rail_y, 2.5f * k, 0xFFFF, glow);
	aa_disc(fb, SX(ctx, RD_RIGHT), rail_y, 2.5f * k, 0xFFFF, glow);

	// Next up, small, in the clear gap between the Best pill and the score.
	float nx = SX(ctx, 86.0f), ny = SY(ctx, RD_RAIL_Y - 32.0f);
	aa_disc(fb, nx, ny, 10.0f * k, 0x0000, 90);
	const rd_sprite_t *ns = &ctx->spr[w->next];
	float nr = fminf(8.0f, rd_r(w->next) * 0.5f + 3.5f) * k;
	if (ns->c) {
		blit_sprite(fb, ns, nx, ny, nr, nr);
	} else {
		aa_disc(fb, nx, ny, nr, rgb_to_565(TIER_RGB[w->next]), 255);
	}

	if (w->over) return;
	float cx = rail_cursor(ctx, playing);
	float sx = SX(ctx, cx);
	float cr = rd_r(w->cur);
	if (playing) {
		float land = rail_land(ctx, cx);
		int y0 = IY(ctx, RD_RAIL_Y + cr + 4.0f), y1 = IY(ctx, land);
		int dash = (int)(4 * k), gap = (int)(3 * k);
		for (int y = y0; y < y1; y += dash + gap) {
			arcade_fb_draw_line_thick(fb, (int)sx, y, (int)sx, LV_MIN(y + dash, y1), LV_MAX(1, (int)k),
									  0xFFFF, ctx->dragging ? 170 : 90);
		}
		if (w->cooldown <= 0.0f && land > RD_RAIL_Y + cr) {
			aa_arc(fb, sx, SY(ctx, land), cr * k - 1.0f, LV_MAX(1.0f, k * 0.8f), 0.0f, 6.2832f, 0xFFFF, 60);
		}
	}
	if (w->cooldown > 0.0f && playing) return; // the next one is still being tied on
	// The jelly hangs from the rail by a short ribbon.
	float top = SY(ctx, RD_RAIL_Y) - cr * k;
	arcade_fb_draw_line_thick(fb, (int)sx, ROW(rail_y), (int)sx, ROW(top) + 2, LV_MAX(2, (int)k),
							  rgb_to_565(0xFF7AB8), 230);
	rd_orb_draw_t o;
	memset(&o, 0, sizeof(o));
	o.tier = w->cur;
	o.cx = sx;
	o.cy = SY(ctx, RD_RAIL_Y);
	o.rx = o.ry = cr * k;
	o.looky = cr * k * 0.07f; // looking down into the jar
	o.face = FACE_NORMAL;
	draw_orb(ctx, fb, &o);
}

static int danger_alpha(const rd_ctx_t *ctx) {
	if (ctx->w.danger_t <= 0.0f) return 60;
	return 140 + (int)(100.0f * fabsf(arcade_sin_ang(ctx->time_s * 9.0f)));
}

static rd_rect_t danger_rect(const rd_ctx_t *ctx) {
	int y = (int)(ctx->oy + RD_DANGER_Y * ctx->k);
	return (rd_rect_t){(int)SX(ctx, RD_LEFT), y - 3, (int)SX(ctx, RD_RIGHT), y + 3};
}

static rd_rect_t badge_rect(const rd_ctx_t *ctx) {
	float k = ctx->k;
	int y = (int)(ctx->oy + (float)RD_BADGE_Y * k);
	return (rd_rect_t){(int)SX(ctx, 120 - 40) - 2, y - 2, (int)SX(ctx, 120 + 40) + 2, y + (int)(14 * k) + 2};
}

static void draw_badge(rd_ctx_t *ctx, arcade_fb_t *fb, float pulse) {
	float k = ctx->k;
	pulse = pulse_step(pulse);
	int bx = (int)SX(ctx, 120 - 36), by = IY(ctx, (float)RD_BADGE_Y);
	int bw = (int)(72 * k), bh = (int)(12 * k);
	int fill = ctx->w.meter * (bw - 4) / RD_NUDGE_FULL;
	bool full_meter = ctx->w.meter >= RD_NUDGE_FULL;
	arcade_fb_fill_rrect_alpha(fb, bx, by, bw, bh, bh / 2, 0x0000, 150);
	uint16_t c = full_meter ? arcade_blend565(rgb_to_565(0xFF4FA0), 0xFFFF, (uint8_t)(60 + 120 * pulse))
							: rgb_to_565(0xB78CFF);
	if (fill > 0) arcade_fb_fill_rrect(fb, bx + 2, by + 2, LV_MAX(bh - 4, fill), bh - 4, (bh - 4) / 2, c);
	if (full_meter) draw_bow(fb, (float)(bx + bw / 2), (float)(by + g_yo) + (float)bh * 0.5f, 7.0f * k, rgb_to_565(0xFFC93C));
}

static void sync_hud(rd_ctx_t *ctx) { arcade_shell_set_score(ctx->shell, ctx->w.score); }

static void save_run(rd_ctx_t *ctx) {
	if (ctx->daily || ctx->w.over) return;
	char meta[64], b0[128], b1[128];
	if (!rd_format(&ctx->w, meta, sizeof(meta), b0, sizeof(b0), b1, sizeof(b1))) return;
	arcade_cfg_set("arcade", "ribbondrop_meta", meta);
	arcade_cfg_set("arcade", "ribbondrop_b0", b0);
	arcade_cfg_set("arcade", "ribbondrop_b1", b1);
	arcade_cfg_set_int("arcade", "ribbondrop_saved", 1);
	ctx->config_dirty = true;
}

static void clear_run(rd_ctx_t *ctx) {
	if (arcade_cfg_get_int("arcade", "ribbondrop_saved", 0) != 0) {
		arcade_cfg_set_int("arcade", "ribbondrop_saved", 0);
		arcade_cfg_set("arcade", "ribbondrop_meta", "");
		arcade_cfg_set("arcade", "ribbondrop_b0", "");
		arcade_cfg_set("arcade", "ribbondrop_b1", "");
		ctx->config_dirty = true;
	}
}

static bool load_run(rd_world_t *w) {
	if (arcade_cfg_get_int("arcade", "ribbondrop_saved", 0) == 0) return false;
	return rd_parse(w, arcade_cfg_get("arcade", "ribbondrop_meta", ""), arcade_cfg_get("arcade", "ribbondrop_b0", ""),
					arcade_cfg_get("arcade", "ribbondrop_b1", ""));
}

bool game_ribbondrop_has_saved(void) {
	rd_world_t w;
	return load_run(&w);
}

static float logical_x(const rd_ctx_t *ctx, int x) { return ((float)x - ctx->ox) / (ctx->k > 0 ? ctx->k : 2.0f); }

static int logical_y(const rd_ctx_t *ctx, int y) {
	return (int)(((float)y - ctx->oy) / (ctx->k > 0 ? ctx->k : 2.0f));
}

// --- shell callbacks -------------------------------------------------------

static void rd_on_step(arcade_shell_t *s, void *arg, float dt) {
	rd_ctx_t *ctx = arg;
	ctx->time_s += dt;
	if (ctx->bounce_sfx_t > 0.0f) ctx->bounce_sfx_t -= dt;
	arcade_particles_update(&ctx->sparks, dt);
	if (arcade_shell_state(s) != ARCADE_ST_PLAYING) {
		ctx->scene_dirty = true;
		return;
	}
	rd_events_t ev;
	bool was_asleep = ctx->w.asleep;
	rd_step(&ctx->w, dt, &ev);
	if (!was_asleep || ev.merges) ctx->scene_dirty = true;
	if (ctx->dragging || particles_alive(&ctx->sparks)) ctx->scene_dirty = true;
	// Merges compact the slots; the renderer compares slot by slot and redraws
	// both the old and the new box of every slot that changed, which covers it.
	if (ev.impact > 240.0f && ctx->bounce_sfx_t <= 0.0f && !ev.merges) {
		// Boing: big jellies sound lower.
		arcade_sfx_play_pitch(ARCADE_SFX_BOUNCE, 9 - ev.impact_tier);
		ctx->bounce_sfx_t = 0.12f;
	}
	if (ev.merges) {
		int tier = ev.top_tier >= 0 ? ev.top_tier : RD_TIERS - 1;
		uint16_t col = rgb_to_565(TIER_RGB[tier]);
		float px = ctx->ox + ev.mx * ctx->k, py = ctx->oy + ev.my * ctx->k;
		float k = ctx->k;
		arcade_sfx_play_pitch(ctx->w.chain > 1 ? ARCADE_SFX_COMBO : ARCADE_SFX_POP, LV_MIN(10, tier + ctx->w.chain));
		arcade_particles_spawn_ring(&ctx->sparks, px, py, rd_r(tier) * k * 0.7f, 150.0f * k * 0.5f, 0.32f, 0xFFFF);
		// Jelly droplets in the new flavour, and a few white sparkles.
		arcade_particles_spawn_burst(&ctx->sparks, px, py, ev.pearls ? 18 : 9, 60.0f * k, 170.0f * k, 420.0f * k,
									 2.6f * k, 0.5f, ev.pearls ? 0xFFFF : col, 0);
		arcade_particles_spawn_burst(&ctx->sparks, px, py, ev.pearls ? 10 : 4, 40.0f * k, 120.0f * k, 60.0f * k,
									 1.6f * k, 0.4f, 0xFFFF, 1);
		if (ctx->w.chain >= 2) {
			char buf[32];
			snprintf(buf, sizeof(buf), "Combo x%d", ctx->w.chain);
			arcade_shell_show_callout(s, buf, lv_color_hex(0xFF7AB8));
		}
		sync_hud(ctx);
		ctx->save_pending = true;
	}
	if (ctx->w.over) {
		arcade_sfx_play(ARCADE_SFX_MISS);
		clear_run(ctx);
		ctx->scene_dirty = true;
		arcade_shell_trigger_game_over(s, 450);
		return;
	}
	// Written once the jar has come to rest, never mid-tumble.
	if (ctx->save_pending && ctx->w.asleep) {
		ctx->save_pending = false;
		save_run(ctx);
	}
}

static bool rd_is_idle(const void *arg) {
	const rd_ctx_t *ctx = arg;
	return ctx->w.asleep && ctx->w.cooldown <= 0.0f && ctx->w.chain_t <= 0.0f && !ctx->dragging &&
		   !particles_alive(&ctx->sparks) && !ctx->save_pending;
}

static void rd_on_render(arcade_shell_t *s, void *arg, bool full) {
	rd_ctx_t *ctx = arg;
	arcade_fb_t *fb = arcade_shell_fb(s);
	if (!fb || !fb->pixels) return;
	if (!ctx->bg || ctx->bg_w != fb->w || ctx->bg_h != fb->h) ensure_caches(ctx);
	float pulse = arcade_shell_music_pulse(s);
	bool playing = arcade_shell_state(s) == ARCADE_ST_PLAYING;
	rd_world_t *w = &ctx->w;

	// Work out what changed since the last frame; only those rows are redrawn.
	static rd_orb_draw_t lay[RD_MAX_ORBS];
	bool whole = full || ctx->force_full || !ctx->bg;
	rd_rect_t band = RECT_NONE;
	for (int i = 0; i < w->count; i++) {
		orb_layout(ctx, i, &lay[i]);
		uint64_t sig = orb_sig(&lay[i]);
		if (i >= ctx->drawn_count || sig != ctx->drawn_sig[i]) {
			band = rect_union(band, lay[i].box);
			if (i < ctx->drawn_count) band = rect_union(band, ctx->drawn_box[i]);
		}
	}
	for (int i = w->count; i < ctx->drawn_count; i++) band = rect_union(band, ctx->drawn_box[i]);
	uint64_t rail_sig;
	rd_rect_t rail_box;
	rail_layout(ctx, playing, pulse, &rail_sig, &rail_box);
	if (rail_sig != ctx->rail_sig) band = rect_union(band, rect_union(rail_box, ctx->rail_box));
	int da = danger_alpha(ctx);
	if (da != ctx->danger_drawn) band = rect_union(band, danger_rect(ctx));
	bool full_meter = w->meter >= RD_NUDGE_FULL;
	uint32_t badge_sig = (uint32_t)playing | (uint32_t)w->meter << 1 | (uint32_t)(full_meter ? (int)(pulse_step(pulse) * 12.0f + 0.5f) : 0) << 6;
	if (badge_sig != ctx->badge_sig) band = rect_union(band, badge_rect(ctx));
	rd_rect_t pr = particles_rect(&ctx->sparks);
	band = rect_union(band, rect_union(pr, ctx->particles_box));

	if (whole) band = (rd_rect_t){0, 0, fb->w - 1, fb->h - 1};
	band.x1 = LV_MAX(0, band.x1);
	band.y1 = LV_MAX(0, band.y1);
	band.x2 = LV_MIN(fb->w - 1, band.x2);
	band.y2 = LV_MIN(fb->h - 1, band.y2);
	ctx->scene_dirty = false;
	if (rect_empty(band)) return;

	// Compose the band's rows through a view of the framebuffer that starts at
	// its first row, so everything drawn is clipped to it.
	arcade_fb_t view = *fb;
	view.pixels = fb->pixels + band.y1 * fb->w;
	view.h = band.y2 - band.y1 + 1;
	view.dirty_count = 0;
	view.full_dirty = true; // its own dirty list is not used
	g_yo = band.y1;
	if (ctx->bg) {
		memcpy(view.pixels, ctx->bg + band.y1 * fb->w, (size_t)view.h * fb->w * sizeof(uint16_t));
	} else {
		arcade_fb_fill_vgrad(&view, -band.y1, fb->h - 1 - band.y1, rgb_to_565(0x2A1240), rgb_to_565(0x0C0F2A));
	}

	// The overflow line, dashed across the jar's shoulder.
	{
		bool warn = w->danger_t > 0.0f;
		int y = IY(ctx, RD_DANGER_Y);
		int step = (int)(8 * ctx->k), dash = (int)(4 * ctx->k);
		for (int x = (int)SX(ctx, RD_LEFT); x < (int)SX(ctx, RD_RIGHT); x += step) {
			arcade_fb_hline(&view, x, x + dash, y, warn ? rgb_to_565(0xFF3B5C) : 0xFFFF, (uint8_t)da);
		}
	}
	for (int i = 0; i < w->count; i++) {
		if (lay[i].box.y2 >= band.y1 && lay[i].box.y1 <= band.y2) draw_orb(ctx, &view, &lay[i]);
	}
	if (rail_box.y2 >= band.y1 && rail_box.y1 <= band.y2) draw_rail(ctx, &view, playing, pulse);
	if (playing) draw_badge(ctx, &view, pulse);
	arcade_particles_draw(&ctx->sparks, &view, (float)band.y1);
	g_yo = 0;

	for (int i = 0; i < w->count; i++) {
		ctx->drawn_sig[i] = orb_sig(&lay[i]);
		ctx->drawn_box[i] = lay[i].box;
	}
	ctx->drawn_count = w->count;
	ctx->rail_sig = rail_sig;
	ctx->rail_box = rail_box;
	ctx->danger_drawn = da;
	ctx->badge_sig = badge_sig;
	ctx->particles_box = pr;
	ctx->force_full = false;

	if (whole) {
		arcade_fb_mark_full(fb);
	} else {
		arcade_fb_mark_dirty(fb, band.x1, band.y1, band.x2, band.y2);
	}
}

static void rd_on_touch(arcade_shell_t *s, void *arg, bool down, int x, int y) {
	rd_ctx_t *ctx = arg;
	if (ctx->w.over) return;
	float lx = logical_x(ctx, x);
	int ly = logical_y(ctx, y);
	if (down) {
		ctx->dragging = true;
		ctx->press_x = lx;
		ctx->press_on_badge = ly >= RD_BADGE_Y - 8 && fabsf(lx - 120.0f) <= 46.0f;
		if (!ctx->press_on_badge) ctx->cursor_x = rd_clamp_cursor(&ctx->w, lx);
		ctx->scene_dirty = true;
		arcade_shell_mark_dirty(s);
		return;
	}
	if (!ctx->dragging) return;
	ctx->dragging = false;
	ctx->scene_dirty = true;
	if (ctx->press_on_badge && fabsf(lx - ctx->press_x) < 8.0f) {
		if (rd_nudge(&ctx->w)) {
			arcade_sfx_play(ARCADE_SFX_SMASH);
			arcade_shell_show_callout(s, "Nudge", lv_color_hex(0xFF7AB8));
		} else {
			arcade_sfx_play(ARCADE_SFX_MISS);
		}
		arcade_shell_mark_dirty(s);
		return;
	}
	ctx->cursor_x = rd_clamp_cursor(&ctx->w, lx);
	if (rd_drop(&ctx->w, ctx->cursor_x)) {
		arcade_sfx_play_pitch(ARCADE_SFX_TAP, ctx->w.tier[ctx->w.count - 1]);
		ctx->save_pending = true;
	} else {
		arcade_sfx_play(ARCADE_SFX_MISS);
	}
	arcade_shell_mark_dirty(s);
}

static void rd_on_drag(arcade_shell_t *s, void *arg, int x, int y) {
	(void)y;
	rd_ctx_t *ctx = arg;
	if (!ctx->dragging || ctx->w.over) return;
	float lx = logical_x(ctx, x);
	if (ctx->press_on_badge && fabsf(lx - ctx->press_x) >= 8.0f) ctx->press_on_badge = false;
	if (ctx->press_on_badge) return;
	float cx = rd_clamp_cursor(&ctx->w, lx);
	if (fabsf(cx - ctx->cursor_x) >= 0.5f) {
		ctx->cursor_x = cx;
		ctx->scene_dirty = true;
		arcade_shell_mark_dirty(s);
	}
}

static void rd_on_cancel(arcade_shell_t *s, void *arg) {
	rd_ctx_t *ctx = arg;
	ctx->dragging = false;
	ctx->scene_dirty = true;
	arcade_shell_mark_dirty(s);
}

static unsigned local_day_id(void) {
	time_t now = time(NULL);
	struct tm t;
	localtime_r(&now, &t);
	return (unsigned)((t.tm_year + 1900) * 1000 + t.tm_yday + 1);
}

static void refresh_mode_pill(rd_ctx_t *ctx) {
	if (ctx->mode_lbl) lv_label_set_text(ctx->mode_lbl, arcade_text(ctx->daily ? "arcade_daily" : "arcade_classic"));
}

static void set_mode(rd_ctx_t *ctx, bool daily) {
	ctx->daily = daily;
	arcade_shell_set_score_id(ctx->shell, daily ? "ribbondrop_daily" : "ribbondrop");
	refresh_mode_pill(ctx);
}

static void mode_pill_cb(lv_event_t *e) {
	(void)e;
	rd_ctx_t *ctx = &g_rd;
	if (!ctx->daily && !clock_is_set()) {
		arcade_sfx_play(ARCADE_SFX_MISS);
		return;
	}
	arcade_sfx_play(ARCADE_SFX_TAP);
	set_mode(ctx, !ctx->daily);
}

// The title card's backdrop: a little pile of jellies, fast asleep.
static void showcase(rd_ctx_t *ctx) {
	rd_new(&ctx->w, 0x5EEDu);
	static const struct {
		float x, y;
		int t;
	} PILE[] = {{50, 336, 6}, {112, 342, 5}, {170, 333, 7}, {84, 296, 3}, {140, 300, 4}, {196, 280, 2}, {60, 270, 1}};
	for (size_t i = 0; i < LV_ARRAYLEN(PILE); i++) rd_add(&ctx->w, PILE[i].x, PILE[i].y, PILE[i].t, 0, 0);
	for (int i = 0; i < 240 && !ctx->w.asleep; i++) rd_step(&ctx->w, 1.0f / 30.0f, NULL);
	for (int i = 0; i < ctx->w.count; i++) {
		ctx->w.vx[i] = ctx->w.vy[i] = ctx->w.sq[i] = ctx->w.sqv[i] = ctx->w.pop[i] = 0.0f;
		ctx->w.calm[i] = RD_CALM_SECS;
	}
	ctx->w.asleep = true;
	ctx->w.score = 0;
	ctx->w.meter = 0;
	ctx->w.chain = 0;
	ctx->w.chain_t = 0;
}

static void reset_ui_state(rd_ctx_t *ctx) {
	arcade_particles_clear(&ctx->sparks);
	ctx->dragging = false;
	ctx->press_on_badge = false;
	ctx->save_pending = false;
	ctx->cursor_x = 120.0f;
	ctx->scene_dirty = true;
	ctx->force_full = true;
	ctx->drawn_count = 0;
	ctx->particles_box = RECT_NONE;
}

static void rd_on_enter(arcade_shell_t *s, void *arg) {
	(void)s;
	rd_ctx_t *ctx = arg;
	ensure_caches(ctx);
	set_mode(ctx, false);
	showcase(ctx);
	reset_ui_state(ctx);
}

static void rd_on_exit(arcade_shell_t *s, void *arg) {
	(void)s;
	rd_ctx_t *ctx = arg;
	if (ctx->save_pending && !ctx->w.over) save_run(ctx);
	ctx->save_pending = false;
	if (ctx->config_dirty) {
		arcade_cfg_save();
		ctx->config_dirty = false;
	}
	free_caches(ctx); // about 1 MiB, held only while the game is open
}

static void rd_on_start(arcade_shell_t *s, void *arg) {
	rd_ctx_t *ctx = arg;
	uint32_t seed;
	if (ctx->daily) {
		seed = local_day_id() * 2246822519u ^ 0x7F4Au;
	} else {
		clear_run(ctx);
		seed = arcade_rng_seed();
	}
	rd_new(&ctx->w, seed);
	reset_ui_state(ctx);
	sync_hud(ctx);
	arcade_shell_mark_dirty(s);
}

static bool rd_has_saved(const void *arg) {
	const rd_ctx_t *ctx = arg;
	return !ctx->daily && game_ribbondrop_has_saved();
}

static void rd_resume_saved(arcade_shell_t *s, void *arg) {
	rd_ctx_t *ctx = arg;
	if (!load_run(&ctx->w)) {
		rd_on_start(s, arg);
		return;
	}
	reset_ui_state(ctx);
	arcade_shell_restore_score(s, ctx->w.score);
	arcade_shell_mark_dirty(s);
}

static const arcade_game_ops_t RD_OPS = {
	.id = "ribbondrop",
	.title_tag = "game_ribbondrop",
	.subtitle_tag = "game_ribbondrop_desc",
	.hint_tag = "game_ribbondrop_hint",
	.icon = &arcade_icon_ribbondrop,
	.target_fps = 30,
	.use_framebuffer = true,
	.compact_scene = false, // full panel resolution; drawn from cached sprites
	.dark_backdrop = true,
	.music_reactive = true,
	.on_enter = rd_on_enter,
	.on_exit = rd_on_exit,
	.on_start = rd_on_start,
	.has_saved_run = rd_has_saved,
	.on_resume_saved = rd_resume_saved,
	.on_step = rd_on_step,
	.is_idle = rd_is_idle,
	.on_render = rd_on_render,
	.on_touch = rd_on_touch,
	.on_drag = rd_on_drag,
	.on_cancel = rd_on_cancel,
};

void game_ribbondrop_open(gui_config_t *cfg) {
	if (!g_rd.shell) {
		g_rd.shell = arcade_shell_create(cfg, &RD_OPS, &g_rd);
		lv_obj_t *extra = g_rd.shell ? arcade_shell_title_extra(g_rd.shell) : NULL;
		if (extra) {
			g_rd.mode_btn = lv_btn_create(extra);
			lv_obj_set_size(g_rd.mode_btn, LV_SIZE_CONTENT, SC(34));
			lv_obj_set_style_radius(g_rd.mode_btn, SC(17), 0);
			lv_obj_set_style_border_width(g_rd.mode_btn, 1, 0);
			lv_obj_set_style_pad_hor(g_rd.mode_btn, SC(16), 0);
			lv_obj_set_style_shadow_width(g_rd.mode_btn, 0, 0);
			lv_obj_add_style(g_rd.mode_btn, &theme_style_card, 0);
			lv_obj_set_ext_click_area(g_rd.mode_btn, SC(6));
			lv_obj_set_event_bubble(g_rd.mode_btn, false);
			lv_obj_add_event_cb(g_rd.mode_btn, mode_pill_cb, LV_EVENT_CLICKED, NULL);
			g_rd.mode_lbl = lv_label_create(g_rd.mode_btn);
			lv_obj_add_style(g_rd.mode_lbl, &theme_style_text, 0);
			lv_obj_set_style_text_font(g_rd.mode_lbl, &font_ui_16, 0);
			lv_obj_center(g_rd.mode_lbl);
			arcade_shell_set_title_extra_visible(g_rd.shell, true);
		}
	}
	if (g_rd.shell) arcade_shell_open(g_rd.shell);
}

void game_ribbondrop_shutdown(void) {
	free_caches(&g_rd);
	arcade_particles_clear(&g_rd.sparks);
	g_rd.shell = NULL;
	g_rd.mode_btn = NULL;
	g_rd.mode_lbl = NULL;
}
