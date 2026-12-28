// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/games/mines.h"
#include "src/gui/games/highscore.h"

// Mines, from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
// One screen, drawn into a canvas by the game itself; the best scores and
// settings live in <card>/Addons/mines/settings.ini.

static lv_obj_t *mines_addon_init(const sonix_addon_host_t *host) {
	highscore_init(host->dir);
	mines_screen = lv_obj_create(NULL);
	mines_init(host->cfg);
	return mines_screen;
}

static bool mines_addon_stop(void) {
	mines_stop();
	return true;
}

static const sonix_addon_t mines = {
	.api = SONIX_ADDON_API,
	.title = "Mines",
	.init = mines_addon_init,
};

static const sonix_addon_stop_t mines_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = mines_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &mines : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &mines_lifecycle : NULL;
}
