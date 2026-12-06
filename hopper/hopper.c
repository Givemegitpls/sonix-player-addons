#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/hopper/hopper.h"

// Hopper, from bidhata/bidhata-sonix-h1 (sonix-player/src/gui/hopper/*,
// GPL-3.0). The page is hopper.c beside this; the game is its own thread of
// timers and draws itself, so the addon is only the screen and the stop half.
// See README.txt.

static lv_obj_t *hopper_addon_init(const sonix_addon_host_t *host) {
	hopper_screen = lv_obj_create(NULL);
	hopper_init(host);
	return hopper_screen;
}

static bool hopper_addon_stop(void) {
	hopper_page_stop();
	return true;
}

static const sonix_addon_t hopper = {
	.api = SONIX_ADDON_API,
	.title = "Hopper",
	.init = hopper_addon_init,
};

static const sonix_addon_stop_t hopper_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = hopper_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &hopper : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &hopper_lifecycle : NULL;
}
