// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/games/arcanoid.h"
#include "src/gui/games/highscore.h"

// Arcanoid (renamed from Breakout), from Simplyph0/sonix-plus
// (sonix-player/src/gui/games/*, GPL-3.0). One screen, drawn into a canvas by
// the game itself; the best scores and settings live in
// <card>/Addons/arcanoid/settings.ini.

static lv_obj_t *arcanoid_addon_init(const sonix_addon_host_t *host) {
	highscore_init(host->dir);
	arcanoid_screen = lv_obj_create(NULL);
	arcanoid_init(host->cfg);
	return arcanoid_screen;
}

static bool arcanoid_addon_stop(void) {
	arcanoid_stop();
	return true;
}

static const sonix_addon_t arcanoid = {
	.api = SONIX_ADDON_API,
	.title = "Arcanoid",
	.init = arcanoid_addon_init,
};

static const sonix_addon_stop_t arcanoid_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = arcanoid_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &arcanoid : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &arcanoid_lifecycle : NULL;
}
