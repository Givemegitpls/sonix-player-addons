// Source: CookieCaptainD/sonix-player, branch feat/soundcloud-17, commit 7010f05cc/30ad720185; adapted for soundcloud addon: service addon entry points and lifecycle,
// settings/session/cache under Addons/soundcloud/, bounded worker stops.
#include "src/addon/addon.h"

#include <stdio.h>

#include "common/addonfs.h"

#include "src/gui/streaming/soundcloudpage.h"
#include "src/system/streaming/soundcloud.h"
#include "src/system/streaming/soundcloudcache.h"
#include "src/system/streaming/soundcloudservice.h"
#include "src/system/streaming/soundcloudsync.h"

// SoundCloud, as a service addon -- the same shape as addons/tidal and
// addons/qobuz.
//
// Two entry points: sonix_addon_entry() is the page (init() on the first tap
// with the host's own folder), sonix_addon_service_entry() is the table the
// player asks about files it did not create. The loader registers the table as
// soon as the library is open, before init() runs.
//
// What the player answers before this library is opened -- is the path
// SoundCloud's, may the device sleep, is there a cache to empty -- comes from
// the manifest's owns_paths/cache_path.

static lv_obj_t *soundcloud_addon_init(const sonix_addon_host_t *host) {
	// The addon's settings and session come first: settings.ini holds the
	// SoundCloud application pair, session.ini the OAuth tokens.
	soundcloud_init(host->dir);

	// The move out of the .local/ tree the player owns is attempted before the
	// folder is made: addon_migrate_path() reads an existing destination as
	// "already migrated" (addonfs.h), and the empty directory
	// addon_cache_dir() would have just created looks exactly like a finished
	// move. The old name comes from soundcloudcache.h and the leaf is the
	// "cache" addonfs.h makes, so the directory this renames into is the one
	// the cache opens later.
	char cache[ADDON_PATH_MAX];
	int len = snprintf(cache, sizeof(cache), "%s/" SOUNDCLOUDCACHE_DIRNAME, host->dir);
	if (len > 0 && (size_t)len < sizeof(cache) && host->sd_root && host->sd_root[0]) {
		char old[ADDON_PATH_MAX];
		snprintf(old, sizeof(old), "%s/" SOUNDCLOUDCACHE_DIR_OLD, host->sd_root);
		addon_migrate_path(old, cache);
	}

	if (addon_cache_dir(host, cache, sizeof(cache))) {
		soundcloudcache_set_addon_dir(host->dir, host->sd_root);
	} else {
		// A card that will not hold the folder -- read-only, or one that has
		// just gone -- leaves SoundCloud with no cache rather than with a
		// cache somewhere else: every track it plays is a file in there, so it
		// will say so when a track is asked for instead of writing into the
		// player's tree.
		fprintf(stderr, "soundcloud: no cache folder on the card, nothing can be played\n");
	}
	soundcloudcache_set_root(host->sd_root);

	// The page builds its screens -- registered with the shell under host->id
	// as they are created -- and fills in the service table's badge.
	soundcloudpage_init(host->cfg, host->id);

	return soundcloud_screen;
}

// The way out: the page first (its worker may have started a download or be
// waiting in the shared turn), then the cache's download thread, then the sync
// worker. All are called even when one fails, so nothing is left half taken
// apart; false when a worker is still inside the library, and the shell then
// keeps the mapping instead of unmapping code that is executing.
static bool soundcloud_addon_stop(void) {
	bool page_ok = soundcloudpage_stop();
	bool cache_ok = soundcloudcache_stop();
	bool sync_ok = soundcloudsync_stop();
	if (page_ok && cache_ok && sync_ok) {
		soundcloud_forget();
	}
	return page_ok && cache_ok && sync_ok;
}

static const sonix_addon_t soundcloud_addon = {
	.api = SONIX_ADDON_API,
	.title = "SoundCloud",
	.init = soundcloud_addon_init,
};

static const sonix_addon_stop_t soundcloud_lifecycle = {
	.api = SONIX_ADDON_API,
	.stop = soundcloud_addon_stop,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &soundcloud_addon : NULL;
}

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &soundcloud_lifecycle : NULL;
}

const sonix_addon_service_t *sonix_addon_service_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? soundcloud_service_table() : NULL;
}
