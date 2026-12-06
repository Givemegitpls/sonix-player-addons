#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/tower/tower.h"

// Tower, from bidhata/bidhata-sonix-h1 (sonix-player/src/gui/tower/*,
// GPL-3.0). The page is tower.c beside this; the game draws itself and owns a
// sky buffer, so stop frees it. See README.txt.

static lv_obj_t *tower_addon_init(const sonix_addon_host_t *host) {
	tower_screen = lv_obj_create(NULL);
	tower_init(host);
	return tower_screen;
}

static bool tower_addon_stop(void) {
	tower_page_stop();
	return true;
}

static const sonix_addon_t tower = {
	.api = SONIX_ADDON_API,
	.title = "Tower",
	.init = tower_addon_init,
};

static const sonix_addon_stop_t tower_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = tower_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &tower : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &tower_lifecycle : NULL;
}
