// Source: original addon glue for the youtube addon, shaped like
// addons/youtubemusic/addon.c and addons/subsonic/subsonic.c (GPL-3.0).
#include "src/addon/addon.h"

#include <stdio.h>

#include "common/addonfs.h"

#include "src/gui/streaming/ytpage.h"
#include "src/system/streaming/yt.h"
#include "src/system/streaming/ytcache.h"
#include "src/system/streaming/ytconf.h"
#include "src/system/streaming/ythistory.h"
#include "src/system/streaming/ytservice.h"

// Regular YouTube, as a streaming service addon speaking InnerTube directly.
// Anonymous only: no OAuth keys and no account state.
//
// Manifest ("service": true): the player asks sonix_addon_service_entry()
// about <card>/Addons/youtube/cache/ (owns_paths/cache_path), so sleep/Wi-Fi,
// USB export and factory reset treat it as any other service cache. Note that
// the player never unloads a service addon when its page is left even though
// "unload": "leave" is present; that key is kept for consistency with the
// other addons and would apply if the addon were ever made an app.
//
// The proxy is the player's global http_proxy_set() slot; it is applied here
// in init() and cleared in stop(). Keep the addon loaded while relying on it.

static lv_obj_t *youtube_addon_init(const sonix_addon_host_t *host) {
	ytconf_init(host->dir, host->sd_root);
	if (!yt_proxy_apply()) {
		fprintf(stderr, "youtube: proxy setting is invalid; YouTube requests will fail\n");
	}
	yt_init();
	ythistory_init(host->dir);

	char cache[ADDON_PATH_MAX];
	if (!addon_cache_dir(host, cache, sizeof(cache))) {
		fprintf(stderr, "youtube: no cache folder on the card; playback needs one\n");
	}
	ytcache_set_root(host->dir);
	ytpage_init(host->cfg, host->id, host->dir);
	return yt_screen;
}

static bool youtube_addon_stop(void) {
	bool ok = ytpage_stop();
	yt_proxy_clear();
	ytservice_clear_gui();
	ythistory_forget();
	yt_forget();
	return ok;
}

static const sonix_addon_t youtube_addon = {
	.api = SONIX_ADDON_API,
	.title = "YouTube",
	.init = youtube_addon_init,
};

static const sonix_addon_stop_t youtube_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = youtube_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &youtube_addon : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &youtube_lifecycle : NULL;
}

const sonix_addon_service_t *sonix_addon_service_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? ytservice_table() : NULL;
}
