// Source: original addon glue for the youtubemusic addon, shaped like
// addons/qobuz/addon.c and addons/soundcloud/addon.c; the implementation is
// trianayulianto/sonix-ap80 main be54bfd15e356512c387aefed83d00f074f52f0a.
// GPL-3.0.
#include "src/addon/addon.h"

#include <stdio.h>

#include "common/addonfs.h"

#include "src/gui/streaming/ytmpage.h"
#include "src/system/streaming/ytm.h"
#include "src/system/streaming/ytmcache.h"
#include "src/system/streaming/ytmconf.h"
#include "src/system/streaming/ytmservice.h"
#include "src/system/streaming/ytmsync.h"

// YouTube Music, as a streaming service addon: the page is sonix_addon_entry();
// sonix_addon_service_entry() is the table the player asks about the cache and
// the account (ytmservice.c, registered as soon as the library is open).
// Anonymous search, browse and playback work without any key or account; OAuth
// device-code sign-in is optional and uses a user-supplied client id/secret
// from Addons/youtubemusic/settings.ini.
//
// The addon's settings and OAuth session live in host->dir; the track cache in
// host->dir/cache (declared in addon.json as owns_paths/cache_path for the
// player's USB export, sleep timer and factory reset). The page plays cached
// tracks through the player's file queue, so queueing, seeking, tags and covers
// work as on the built-in services.

static const char *addon_dir;

static lv_obj_t *youtubemusic_addon_init(const sonix_addon_host_t *host) {
	addon_dir = host->dir;
	ytmconf_init(host->dir, host->sd_root);

	char cache[ADDON_PATH_MAX];
	if (!addon_cache_dir(host, cache, sizeof(cache))) {
		fprintf(stderr, "youtubemusic: no cache folder on the card; playback needs one\n");
	}
	ytmcache_set_root(host->dir);
	ytm_init();

	// Builds the screens, registers every one with sonix_addon_own_screen()
	// under host->id, and fills the service-independent page hooks.
	ytmpage_init(host->cfg, host->id, host->dir);
	return ytm_screen;
}

static bool youtubemusic_addon_stop(void) {
	bool page_ok = ytmpage_stop();
	bool sync_ok = ytmsync_stop();
	ytmservice_clear_gui();
	ytmsync_forget();
	ytmcache_set_slow_start_cb(NULL);
	if (page_ok && sync_ok) {
		ytm_forget();
	}
	return page_ok && sync_ok;
}

static const sonix_addon_t youtubemusic_addon = {
	.api = SONIX_ADDON_API,
	.title = "YouTube Music",
	.init = youtubemusic_addon_init,
};

static const sonix_addon_stop_t youtubemusic_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = youtubemusic_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &youtubemusic_addon : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &youtubemusic_lifecycle : NULL;
}

// The service half: the table the player asks about the cache and the account
// (ytmservice.c). The loader registers it as soon as the library is open,
// before init(), which is why every function survives the cache being unset.
const sonix_addon_service_t *sonix_addon_service_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? ytmservice_table() : NULL;
}
