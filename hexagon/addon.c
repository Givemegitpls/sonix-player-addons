#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "hexagon.h"

// Hexagon: a Super Hexagon-style game written for this repository, with an
// iPod-style click wheel for the controls. See README.txt and NOTICE.md.

static lv_obj_t *hexagon_addon_init(const sonix_addon_host_t *host) {
	hexagon_screen = lv_obj_create(NULL);
	hexagon_init(host);
	return hexagon_screen;
}

static bool hexagon_addon_stop(void) {
	hexagon_stop();
	return true;
}

static const sonix_addon_t hexagon = {
	.api = SONIX_ADDON_API,
	.title = "Hexagon",
	.init = hexagon_addon_init,
};

static const sonix_addon_stop_t hexagon_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = hexagon_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &hexagon : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &hexagon_lifecycle : NULL;
}
