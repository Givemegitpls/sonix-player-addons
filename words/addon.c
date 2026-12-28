// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/games/words.h"
#include "src/gui/games/highscore.h"

// Words, from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
// One screen, drawn into a canvas by the game itself; the best scores and
// settings live in <card>/Addons/words/settings.ini.

static lv_obj_t *words_addon_init(const sonix_addon_host_t *host) {
	highscore_init(host->dir);
	words_screen = lv_obj_create(NULL);
	words_init(host->cfg);
	return words_screen;
}

static bool words_addon_stop(void) {
	words_stop();
	return true;
}

static const sonix_addon_t words = {
	.api = SONIX_ADDON_API,
	.title = "Words",
	.init = words_addon_init,
};

static const sonix_addon_stop_t words_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = words_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &words : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &words_lifecycle : NULL;
}
