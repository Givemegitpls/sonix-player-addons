// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/games/sudoku.h"
#include "src/gui/games/highscore.h"

// Sudoku, from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
// One screen, drawn into a canvas by the game itself; the best scores and
// settings live in <card>/Addons/sudoku/settings.ini.

static lv_obj_t *sudoku_addon_init(const sonix_addon_host_t *host) {
	highscore_init(host->dir);
	sudoku_screen = lv_obj_create(NULL);
	sudoku_init(host->cfg);
	return sudoku_screen;
}

static bool sudoku_addon_stop(void) {
	sudoku_stop();
	return true;
}

static const sonix_addon_t sudoku = {
	.api = SONIX_ADDON_API,
	.title = "Sudoku",
	.init = sudoku_addon_init,
};

static const sonix_addon_stop_t sudoku_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = sudoku_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &sudoku : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &sudoku_lifecycle : NULL;
}
