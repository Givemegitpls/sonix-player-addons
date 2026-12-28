// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/games/rally.h"
#include "src/gui/games/highscore.h"

// Air Hockey, from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
// One screen, drawn into a canvas by the game itself; the best scores and
// settings live in <card>/Addons/airhockey/settings.ini.

static lv_obj_t *airhockey_addon_init(const sonix_addon_host_t *host) {
	highscore_init(host->dir);
	airhockey_screen = lv_obj_create(NULL);
	airhockey_init(host->cfg);
	return airhockey_screen;
}

static bool airhockey_addon_stop(void) {
	airhockey_stop();
	return true;
}

static const sonix_addon_t airhockey = {
	.api = SONIX_ADDON_API,
	.title = "Air Hockey",
	.init = airhockey_addon_init,
};

static const sonix_addon_stop_t airhockey_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = airhockey_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &airhockey : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &airhockey_lifecycle : NULL;
}
