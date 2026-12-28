// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/games/snake.h"
#include "src/gui/games/highscore.h"

// Snake, from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
// One screen, drawn into a canvas by the game itself; the best scores and
// settings live in <card>/Addons/snake/settings.ini.

static lv_obj_t *snake_addon_init(const sonix_addon_host_t *host) {
	highscore_init(host->dir);
	snake_screen = lv_obj_create(NULL);
	snake_init(host->cfg);
	return snake_screen;
}

static bool snake_addon_stop(void) {
	snake_stop();
	return true;
}

static const sonix_addon_t snake = {
	.api = SONIX_ADDON_API,
	.title = "Snake",
	.init = snake_addon_init,
};

static const sonix_addon_stop_t snake_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = snake_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &snake : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &snake_lifecycle : NULL;
}
