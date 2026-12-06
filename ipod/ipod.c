#include <stdbool.h>

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

#include "ipodmode.h"

// iPod: a skin of the player in the shape of a classic iPod -- an LCD panel, a
// sleeve with its reflection, and a click wheel that scrolls the library, plays
// and changes the volume. The page itself is in ipodmode.c; this is only the
// addon entry.
//
// Taken from Rage-os (hkhrithik007/Rage-os,
// sonix-player/src/gui/nowplaying/ipodmode.*, GPL-3.0). See README.txt.

static lv_obj_t *ipod_screen;

static lv_obj_t *ipod_init(const sonix_addon_host_t *host) {
	ipod_screen = ipod_page_build(host);
	return ipod_screen;
}

// No threads, no files, no registrations: only the page's two lv_timers, which
// ipod_page_stop() deletes. Then the shell deletes the screens and dlclose()s
// the library.
static bool ipod_stop(void) {
	bool ok = ipod_page_stop();
	ipod_screen = NULL;
	return ok;
}

static const sonix_addon_t ipod = {
	.api = SONIX_ADDON_API,
	.title = "iPod",
	.init = ipod_init,
};

static const sonix_addon_stop_t ipod_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = ipod_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &ipod : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &ipod_lifecycle : NULL;
}
