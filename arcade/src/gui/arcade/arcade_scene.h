// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
// scenery is loaded at runtime from the addon's assets/arcade/*.rgb565 files
// instead of .incbin in scenery.S (the addon build compiles only C sources).
#ifndef ARCADE_SCENE_H
#define ARCADE_SCENE_H

#include "arcade_shell.h"

enum {
	ARCADE_SCENE_CLIFFS = 0,
	ARCADE_SCENE_CRYSTAL,
	ARCADE_SCENE_REEF,
	ARCADE_SCENE_ENAMEL,
	ARCADE_SCENE_STONE_LIMESTONE,
	ARCADE_SCENE_STONE_COLUMN,
	ARCADE_SCENE_COUNT,
};

extern const uint16_t *scene_cliffs, *scene_crystal, *scene_reef, *scene_enamel;
extern const uint16_t *stone_limestone, *stone_column;

bool arcade_scene_load(int which);
void arcade_scene_release_all(void);

void scene_backdrop(arcade_fb_t *fb, const uint16_t *art, int first_row, int last_row);
void scene_sphere(arcade_fb_t *fb, int cx, int cy, int radius, uint16_t color);

// Logical pixels on the compact 240 x 400 scenery layer.
void scene_block(arcade_fb_t *fb, int x, int y, int w, int h, int depth, uint16_t color);
void scene_orb(arcade_fb_t *fb, int x, int y, int radius, uint16_t color);
void scene_stars(arcade_fb_t *fb, int height);
void game_towerblast_open(gui_config_t *cfg);
void game_blockmosaic_open(gui_config_t *cfg);
bool game_blockmosaic_has_saved(void);
bool game_towerblast_has_saved(void);
void game_breakwater_open(gui_config_t *cfg);
bool game_breakwater_has_saved(void);
void game_blockmosaic_shutdown(void);
void game_breakwater_shutdown(void);
void game_towerblast_shutdown(void);

#endif // ARCADE_SCENE_H
