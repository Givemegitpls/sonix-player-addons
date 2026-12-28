// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
// native RGB565 scenery loaded from assets/arcade/*.rgb565 at runtime (see
// arcade_scene_load); the rest of the drawing code is the fork's.
#include "arcade_scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arcade_compat.h"

const uint16_t *scene_cliffs, *scene_crystal, *scene_reef, *scene_enamel;
const uint16_t *stone_limestone, *stone_column;

static const struct {
	const char *file;
	size_t bytes;
} scene_assets[ARCADE_SCENE_COUNT] = {
	[ARCADE_SCENE_CLIFFS] = {"cliffs.rgb565", 480u * 800u * 2u},
	[ARCADE_SCENE_CRYSTAL] = {"crystal.rgb565", 480u * 800u * 2u},
	[ARCADE_SCENE_REEF] = {"reef.rgb565", 240u * 400u * 2u},
	[ARCADE_SCENE_ENAMEL] = {"enamel.rgb565", 240u * 400u * 2u},
	[ARCADE_SCENE_STONE_LIMESTONE] = {"limestone.rgb565", 480u * 133u * 2u},
	[ARCADE_SCENE_STONE_COLUMN] = {"column.rgb565", 111u * 160u * 2u},
};

static uint16_t *scene_slots[ARCADE_SCENE_COUNT];

static const uint16_t **scene_public_slot(int which) {
	switch (which) {
	case ARCADE_SCENE_CLIFFS:
		return &scene_cliffs;
	case ARCADE_SCENE_CRYSTAL:
		return &scene_crystal;
	case ARCADE_SCENE_REEF:
		return &scene_reef;
	case ARCADE_SCENE_ENAMEL:
		return &scene_enamel;
	case ARCADE_SCENE_STONE_LIMESTONE:
		return &stone_limestone;
	case ARCADE_SCENE_STONE_COLUMN:
		return &stone_column;
	default:
		return NULL;
	}
}

bool arcade_scene_load(int which) {
	if (which < 0 || which >= ARCADE_SCENE_COUNT) {
		return false;
	}
	const uint16_t **pub = scene_public_slot(which);
	if (*pub) {
		return true;
	}
	size_t bytes = scene_assets[which].bytes;
	uint16_t *buffer = calloc(1, bytes);
	if (!buffer) {
		fprintf(stderr, "arcade: no memory for scenery %s (%zu bytes)\n", scene_assets[which].file, bytes);
		return false;
	}
	char path[512];
	snprintf(path, sizeof(path), "%s/assets/arcade/%s", arcade_addon_dir(), scene_assets[which].file);
	FILE *f = fopen(path, "rb");
	if (f) {
		size_t got = fread(buffer, 1, bytes, f);
		fclose(f);
		if (got != bytes) {
			fprintf(stderr, "arcade: %s: short read (%zu of %zu bytes)\n", path, got, bytes);
		}
	} else {
		fprintf(stderr, "arcade: %s: missing, drawing a blank backdrop\n", path);
	}
	scene_slots[which] = buffer;
	*pub = buffer;
	return true;
}

void arcade_scene_release_all(void) {
	for (int i = 0; i < ARCADE_SCENE_COUNT; i++) {
		const uint16_t **pub = scene_public_slot(i);
		if (scene_slots[i]) {
			free(scene_slots[i]);
			scene_slots[i] = NULL;
		}
		if (pub) {
			*pub = NULL;
		}
	}
}

void scene_block(arcade_fb_t *fb, int x, int y, int w, int h, int depth, uint16_t color) {
	float top_x[] = {x, x + depth, x + w + depth, x + w};
	float top_y[] = {y, y - depth, y - depth, y};
	float side_x[] = {x + w, x + w + depth, x + w + depth, x + w};
	float side_y[] = {y, y - depth, y - depth + h, y + h};
	arcade_fb_fill_quad(fb, top_x, top_y, arcade_blend565(color, 0xffff, 76), 255);
	arcade_fb_fill_quad(fb, side_x, side_y, arcade_blend565(color, 0, 95), 255);
	arcade_fb_fill_rect(fb, x, y, w, h, color);
	arcade_fb_hline(fb, x, x + w - 1, y, 0xffff, 120);
}

void scene_orb(arcade_fb_t *fb, int x, int y, int radius, uint16_t color) {
	arcade_fb_fill_circle(fb, x, y, radius, arcade_blend565(color, 0, 90));
	arcade_fb_fill_circle(fb, x - 1, y - 1, radius - 1, color);
	arcade_fb_fill_circle(fb, x - radius / 3, y - radius / 3, radius / 3, 0xffff);
}

void scene_stars(arcade_fb_t *fb, int height) {
	for (int i = 0; i < 38; i++) {
		int x = (i * 67 + 7) % fb->w;
		int y = (i * i * 13 + i * 11 + 5) % height;
		arcade_fb_hline(fb, x, x + (i % 7 == 0), y, 0xd6ff, 90 + i * 4);
	}
}

// Native RGB565 paintings are mapped read-only. A dirty band needs only one copy.
void scene_backdrop(arcade_fb_t *fb, const uint16_t *art, int first_row, int last_row) {
	if (!art) {
		return;
	}
	bool compact = art == scene_reef || art == scene_enamel;
	int w = compact ? 240 : 480;
	int h = compact ? 400 : 800;
	first_row = LV_MAX(0, first_row);
	last_row = LV_MIN(fb->h - 1, last_row);
	if (last_row < first_row) return;
	if (fb->w == w && fb->h <= h) {
		int offset = (h - fb->h) / 2;
		memcpy(fb->pixels + first_row * w, art + (offset + first_row) * w,
			   (size_t)(last_row - first_row + 1) * w * sizeof(uint16_t));
	} else {
		for (int y = first_row; y <= last_row; y++)
			for (int x = 0; x < fb->w; x++)
				fb->pixels[y * fb->w + x] = art[(y * h / fb->h) * w + x * w / fb->w];
	}
}

void scene_sphere(arcade_fb_t *fb, int cx, int cy, int radius, uint16_t color) {
	for (int y = -radius; y <= radius; y++) {
		if (cy + y < 0 || cy + y >= fb->h) continue;
		for (int x = -radius; x <= radius; x++) {
			if (cx + x < 0 || cx + x >= fb->w) continue;
			float d = sqrtf((float)(x*x + y*y));
			float coverage = radius + 0.5f - d;
			if (coverage <= 0) continue;
			float z = sqrtf(fmaxf(0, radius*radius - d*d));
			float light = (0.72f*z - 0.42f*x - 0.55f*y) / radius;
			uint16_t c = arcade_blend565(0x0845, color, (uint8_t)LV_CLAMP(0, 75 + 180*light, 255));
			float shine = 1 - (fabsf(x + radius*0.32f) + 1.4f*fabsf(y + radius*0.45f)) / (radius*0.44f);
			if (shine > 0) c = arcade_blend565(c, 0xffff, (uint8_t)(shine*245));
			uint16_t *pixel = &fb->pixels[(cy+y)*fb->w + cx+x];
			*pixel = arcade_blend565(*pixel, c, (uint8_t)(255*fminf(1, coverage)));
		}
	}
	arcade_fb_mark_dirty(fb, cx-radius, cy-radius, cx+radius, cy+radius);
}
