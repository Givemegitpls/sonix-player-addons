// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
// local compatibility layer for the player API differences (palette fields,
// plain English text instead of tr(), artwork binding, addon screen registry).
#ifndef ARCADE_COMPAT_H
#define ARCADE_COMPAT_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl/lvgl.h"

#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/theme.h"
#include "src/gui/arcade/arcade_config.h"
#include "src/gui/arcade/arcade_icons.h"

// Constants from the fork's theme.h that the current player header does not
// define.
#define THEME_RADIUS_CARD 16
#define THEME_RADIUS_CONTROL 12
#define THEME_SPACE_SECTION 16

// The fork's palette has a few more derived colours than this player's
// theme_palette_t.  arcade_theme() builds the full palette from the active
// player palette each time it is asked.
typedef struct {
	lv_color_t screen_bg;
	lv_color_t surface;
	lv_color_t surface_pressed;
	lv_color_t elevated;
	lv_color_t border;
	lv_color_t panel;
	lv_color_t cover_bg;
	lv_color_t text_primary;
	lv_color_t text_secondary;
	lv_color_t accent;
	lv_color_t accent_pressed;
	lv_color_t highlight;
	lv_color_t accent_ink;
	bool dark;
} arcade_palette_t;

const arcade_palette_t *arcade_theme(void);
void arcade_bind_artwork(lv_obj_t *image, const lv_image_dsc_t *src);

// Plain-English lookups for the handful of dynamic text keys the ported pages
// still pass through tr() in the fork.  Addons have no tr().
const char *arcade_text(const char *key);

// Addon lifecycle helpers (implemented in addon.c / arcade_compat.c).
void arcade_compat_set_paths(const char *id, const char *dir);
const char *arcade_addon_id(void);
const char *arcade_addon_dir(void);
void arcade_register_screen(lv_obj_t *screen);

#endif // ARCADE_COMPAT_H
