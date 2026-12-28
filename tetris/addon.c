// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/games/tetris.h"
#include "src/gui/games/highscore.h"

// Tetris, renamed from blocks in Simplyph0/sonix-plus
// (sonix-player/src/gui/games/*, GPL-3.0). One screen, drawn into a canvas by
// the game itself; the best scores and settings live in
// <card>/Addons/tetris/settings.ini.

static lv_obj_t *tetris_addon_init(const sonix_addon_host_t *host) {
	highscore_init(host->dir);
	tetris_screen = lv_obj_create(NULL);
	tetris_init(host->cfg);
	return tetris_screen;
}

static bool tetris_addon_stop(void) {
	tetris_stop();
	return true;
}

static const sonix_addon_t tetris = {
	.api = SONIX_ADDON_API,
	.title = "Tetris",
	.init = tetris_addon_init,
};

static const sonix_addon_stop_t tetris_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = tetris_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &tetris : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &tetris_lifecycle : NULL;
}
