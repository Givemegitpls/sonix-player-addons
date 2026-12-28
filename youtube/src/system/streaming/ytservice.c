// Source: original for the youtube addon, modelled on
// addons/youtubemusic/src/system/streaming/ytmservice.c and
// addons/subsonic/src/system/streaming/subsonicservice.c (GPL-3.0).
#include "ytservice.h"

#include <stdio.h>
#include <string.h>

#include "src/system/streaming/ytcache.h"

#define YT_SERVICE_ADDON_DIR "Addons/youtube"

// The cache hooks are one-liners over ytcache; the account hooks are absent
// because this addon is anonymous-only (no OAuth, no favourites, no playlists).
static void set_root(const char *sd_root) {
	char dir[512];
	if (!sd_root || !sd_root[0]) {
		ytcache_set_root("");
		return;
	}
	snprintf(dir, sizeof(dir), "%s/%s", sd_root, YT_SERVICE_ADDON_DIR);
	ytcache_set_root(dir);
}

static const char *cache_dir(void) { return ytcache_dir(); }

static bool owns_path(const char *path) { return ytcache_owns(path); }

// The same 31-bit positive hash used for cache file names; 0 for sidecars or
// anything that is not a cached track of this addon.
static int track_id(const char *path) {
	long id = ytcache_track_id(path);
	return id > 0 && id <= 0x7fffffffL ? (int)id : 0;
}

static bool downloading(void) { return ytcache_downloading_id() != 0; }
static bool network_wanted(void) { return ytcache_network_wanted(); }
static void clear_on_exit(void) { ytcache_clear_on_exit(); }
static void wipe(void) { ytcache_clear(); }

static sonix_addon_service_t youtube = {
	.id = "youtube",
	.set_root = set_root,
	.cache_dir = cache_dir,
	.owns_path = owns_path,
	.track_id = track_id,
	.downloading = downloading,
	.network_wanted = network_wanted,
	.clear_on_exit = clear_on_exit,
	.wipe = wipe,
};

const sonix_addon_service_t *ytservice_table(void) { return &youtube; }

void ytservice_clear_gui(void) {
	// No badge, open_album or account callbacks are attached.
	youtube.badge = NULL;
	youtube.open_album = NULL;
}
