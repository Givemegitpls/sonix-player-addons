// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
// compatibility helpers and English strings for the ported arcade pages.
#include "arcade_compat.h"

#include <stdio.h>
#include <string.h>

#include "src/addon/addon.h"
#include "src/gui/shell/scale.h"

static arcade_palette_t palette;
static char addon_id[ADDON_ID_MAX];
static char addon_dir[ADDON_PATH_MAX];

void arcade_compat_set_paths(const char *id, const char *dir) {
	snprintf(addon_id, sizeof(addon_id), "%s", id ? id : "");
	snprintf(addon_dir, sizeof(addon_dir), "%s", dir ? dir : "");
}

const char *arcade_addon_id(void) { return addon_id; }

const char *arcade_addon_dir(void) { return addon_dir; }

void arcade_register_screen(lv_obj_t *screen) {
	if (screen && addon_id[0]) {
		sonix_addon_own_screen(addon_id, screen);
	}
}

static int luma(lv_color_t c) { return (299 * c.red + 587 * c.green + 114 * c.blue) / 1000; }

const arcade_palette_t *arcade_theme(void) {
	const theme_palette_t *p = theme();
	palette.screen_bg = p->screen_bg;
	palette.surface = p->surface;
	palette.surface_pressed = p->surface_pressed;
	palette.panel = p->panel;
	palette.cover_bg = p->cover_bg;
	palette.text_primary = p->text_primary;
	palette.text_secondary = p->text_secondary;
	palette.accent = p->accent;
	palette.dark = p->dark;
	// Derived colours the fork's palette carries.  Dark themes lift surfaces
	// towards the text colour, light themes shade them down a little.
	palette.elevated = p->dark ? lv_color_mix(lv_color_white(), p->surface, 14)
							   : lv_color_mix(p->surface, p->panel, 180);
	palette.border = lv_color_mix(p->text_secondary, p->surface, p->dark ? 78 : 62);
	palette.accent_pressed = lv_color_darken(p->accent, 30);
	palette.highlight = lv_color_mix(lv_color_white(), p->accent, 65);
	palette.accent_ink = luma(p->accent) >= 155 ? lv_color_make(11, 14, 18) : lv_color_white();
	return &palette;
}

void arcade_bind_artwork(lv_obj_t *image, const lv_image_dsc_t *src) {
	if (image) {
		lv_image_set_src(image, src);
		// The generated atelier glyphs are 56x56, the size they are drawn on a
		// 480-pixel panel; the card and title badges shrink to SC(56)/SC(64)
		// on the 320x480 glass, so the glyph follows the panel scale.
		lv_image_set_scale(image, ui_image_scale());
	}
}

typedef struct {
	const char *key;
	const char *english;
} arcade_text_entry_t;

static const arcade_text_entry_t texts[] = {
	// Game titles and title-card descriptions/hints.
	{"game_blockmosaic", "Block Mosaic"},
	{"game_blockmosaic_desc", "Clear the jewel board"},
	{"game_blockmosaic_hint", "Drag a shape, or tap it and then its spot. Fill rows or columns to clear them."},
	{"game_breakwater", "Breakwater"},
	{"game_breakwater_desc", "Break the glass reef"},
	{"game_breakwater_hint", "Slide to aim, then release to serve. Drag the paddle for rebounds."},
	{"game_towerblast", "Tower Blast"},
	{"game_towerblast_desc", "Descend a rotating tower"},
	{"game_towerblast_hint",
	 "Drag sideways to turn the rings. Drop through gaps and avoid the striped amber tiles."},
	{"game_prism", "Prism"},
	{"game_prism_desc", "Match colours to pass"},
	{"game_prism_hint", "Tap to bounce, pass only matching colors"},
	{"game_ribbondrop", "Ribbon Drop"},
	{"game_ribbondrop_desc", "Squish jellies together"},
	{"game_ribbondrop_hint", "Slide to aim along the rail, release to drop. Matching jellies squish into bigger ones."},
	{"game_word", "Ribbon Word"},
	{"game_word_desc", "A daily five-letter puzzle"},
	{"game_word_hint",
	 "Guess an English word in six tries. Green marks the right spot. Gold means the letter belongs elsewhere."},

	// Shell chrome and callouts.
	{"arcade_play", "Play"},
	{"arcade_resume", "Resume"},
	{"arcade_restart", "Restart"},
	{"arcade_play_again", "Play Again"},
	{"arcade_new_game", "New Game"},
	{"arcade_exit", "Exit to Games"},
	{"arcade_paused", "Paused"},
	{"arcade_game_over", "Game Over"},
	{"arcade_score", "Score"},
	{"arcade_best", "Best"},
	{"arcade_new_best", "New Best"},
	{"arcade_perfect", "Perfect"},
	{"arcade_level", "Level %d"},
	{"arcade_level_clear", "Level Clear!"},
	{"arcade_lives", "%d Lives"},
	{"arcade_moves", "%d Moves"},
	{"arcade_combo", "Combo x%d"},
	{"arcade_board_cleared", "Board Cleared!"},
	{"arcade_power_wide", "Wide Paddle"},
	{"arcade_power_multi", "Multiball"},
	{"arcade_power_pierce", "Pierce Ball"},
	{"arcade_power_life", "+1 Life"},
	{"arcade_release_launch", "Release to serve"},
	{"arcade_classic", "Classic"},
	{"arcade_challenge", "Challenge"},
	{"arcade_daily", "Daily"},
	{"arcade_target", "Merge to"},
	{"arcade_swipe_hint", "Swipe anywhere to merge tiles"},

	// Block Mosaic goals.
	{"mosaic_goal_line", "Clear a line \xc2\xb7 +30"},
	{"mosaic_goal_double", "Clear two lines at once \xc2\xb7 +30"},
	{"mosaic_goal_prism", "Burst a prism \xc2\xb7 +30"},

	// Ribbon Drop nudge.
	{"ribbondrop_nudge", "Nudge"},

	// Word.
	{"word_daily", "Daily"},
	{"word_practice", "Practice"},
	{"word_short", "Enter five letters"},
	{"word_unknown", "Word outside the dictionary"},
	{"word_solved", "Word solved!"},
	{"word_finished", "The word was"},
	{"word_wins", "wins"},
	{"word_enter", "Enter"},
	{"word_series", "Three puzzles"},
	{"word_next_puzzle", "Next puzzle"},
	{"word_guesses_used", "Guesses"},

	// Hub headings.
	{"games_collection", "Games"},
	{"games_featured", "Classics"},
};

const char *arcade_text(const char *key) {
	if (!key) {
		return "";
	}
	for (size_t i = 0; i < sizeof(texts) / sizeof(texts[0]); i++) {
		if (strcmp(texts[i].key, key) == 0) {
			return texts[i].english;
		}
	}
	return key;
}
