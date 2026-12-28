// Addon wrapper written for this repository around the ported fork game.
#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "src/gui/crossyroad/crossyroad.h"

// Crossy Road, from davidcharles283-collab/sonix-player (branch
// feat/crossy-road, GPL-3.0). One screen built in init(); the game draws its
// own world and keeps its scores and unlocks in <card>/Addons/crossyroad/settings.ini.

static lv_obj_t *crossyroad_addon_init(const sonix_addon_host_t *host) {
	crossyroad_screen = lv_obj_create(NULL);
	crossyroad_init(host->cfg, host->dir);
	crossyroad_open();
	return crossyroad_screen;
}

static bool crossyroad_addon_stop(void) {
	crossyroad_stop();
	return true;
}

static const sonix_addon_t crossyroad = {
	.api = SONIX_ADDON_API,
	.title = "Crossy Road",
	.init = crossyroad_addon_init,
};

static const sonix_addon_stop_t crossyroad_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = crossyroad_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &crossyroad : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &crossyroad_lifecycle : NULL;
}
