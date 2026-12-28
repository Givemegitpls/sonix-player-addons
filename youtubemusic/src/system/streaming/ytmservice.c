// Source: original for the youtubemusic addon, shaped after
// addons/qobuz/src/system/streaming/qobuzservice.c and
// addons/subsonic/src/system/streaming/subsonicservice.c; GPL-3.0.
#include "ytmservice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/system/streaming/ytm.h"
#include "src/system/streaming/ytmcache.h"
#include "src/system/streaming/ytmsync.h"

// See ytmservice.h. The cache hooks are one-liners over ytmcache; the account
// half delegates to ytmsync, whose worker does the network write and whose
// mirror answers the star and the playlist picker.

#define YTM_SERVICE_ADDON_DIR "Addons/youtubemusic"
#define YTM_TRACK_NOT_OURS "not one of this service's tracks"
#define YTM_NOT_SIGNED_IN "not signed in to YouTube Music"
#define YTM_NO_PLAYLIST_NAME "the playlist name is empty"

// The service hook receives the card root at startup/card changes, before
// init() has run; ytmcache_set_root() wants the addon dir and appends /cache
// itself. Keeping the same string as host->dir makes both paths agree.
static void set_root(const char *sd_root) {
	char dir[512];
	if (!sd_root || !sd_root[0]) {
		ytmcache_set_root("");
		return;
	}
	snprintf(dir, sizeof(dir), "%s/%s", sd_root, YTM_SERVICE_ADDON_DIR);
	ytmcache_set_root(dir);
}

static const char *cache_dir(void) { return ytmcache_dir(); }

static bool owns_path(const char *path) { return ytmcache_owns(path); }

// Long YouTube Music track ids fit 31 bits (ytm.c's FNV-1a registry), so the
// int the interface asks for is the same number; 0 for sidecars/non-tracks.
static int track_id(const char *path) {
	long id = ytmcache_track_id(path);
	return id > 0 && id <= 0x7fffffffL ? (int)id : 0;
}

static bool downloading(void) { return ytmcache_downloading_id() != 0; }

static bool network_wanted(void) { return ytmcache_network_wanted(); }

// The download cache is transient and swept on exit; settings.ini and
// session.ini are the user's and are not touched by either hook.
static void clear_on_exit(void) { ytmcache_clear_on_exit(); }
static void wipe(void) { ytmcache_clear(); }

static bool album_id(const char *path, char *out, size_t size) { return ytmcache_album_id(path, out, size); }

// --- account: favourites ----------------------------------------------------

static bool fav_get(const char *path) {
	long id = ytmcache_track_id(path);
	return id > 0 && ytm_logged_in() && ytmsync_is_favorite(id);
}

// "done arrives only when something changed": with no account there is no
// mirror to fetch, and ytmsync_favorites_refresh() already returns without a
// callback when the mirror is present or the user is signed out.
static void fav_refresh(void (*done)(void)) { ytmsync_favorites_refresh(done); }

static void fav_toggle(const char *path, bool want, sonix_addon_service_done_cb done, void *user) {
	long id = ytmcache_track_id(path);
	if (id <= 0) {
		if (done) {
			done(false, YTM_TRACK_NOT_OURS, user);
		}
		return;
	}
	if (!ytm_logged_in()) {
		if (done) {
			done(false, YTM_NOT_SIGNED_IN, user);
		}
		return;
	}
	ytmsync_favorite_toggle(id, want, (ytmsync_done_cb)done, user);
}

// --- account: playlists -----------------------------------------------------

static bool playlists_known(void) { return ytm_logged_in() && ytmsync_playlists_known(); }

static void playlists_refresh(void (*done)(void)) {
	if (!ytm_logged_in()) {
		return;
	}
	ytmsync_playlists_refresh(done);
}

static int playlists(sonix_addon_playlist_t *out, int max) {
	if (!out || max <= 0 || !ytm_logged_in()) {
		return 0;
	}
	if (max > YTMSYNC_PLAYLISTS_MAX) {
		max = YTMSYNC_PLAYLISTS_MAX;
	}
	ytm_playlist_t *got = calloc((size_t)max, sizeof(*got));
	if (!got) {
		return 0;
	}
	int count = ytmsync_playlists(got, max);
	if (count < 0) {
		count = 0;
	}
	for (int i = 0; i < count; i++) {
		snprintf(out[i].id, sizeof(out[i].id), "%.63s", got[i].id);
		snprintf(out[i].name, sizeof(out[i].name), "%.127s", got[i].name);
		out[i].track_count = got[i].track_count;
	}
	free(got);
	return count;
}

static void playlist_add(const char *playlist_id, const char *path, sonix_addon_service_done_cb done, void *user) {
	long id = ytmcache_track_id(path);
	if (!playlist_id || !playlist_id[0]) {
		if (done) {
			done(false, "playlist has no identifier", user);
		}
		return;
	}
	if (id <= 0) {
		if (done) {
			done(false, YTM_TRACK_NOT_OURS, user);
		}
		return;
	}
	if (!ytm_logged_in()) {
		if (done) {
			done(false, YTM_NOT_SIGNED_IN, user);
		}
		return;
	}
	ytmsync_playlist_add(playlist_id, id, (ytmsync_done_cb)done, user);
}

static void playlist_create_with(const char *name, const char *path, sonix_addon_service_done_cb done, void *user) {
	long id = ytmcache_track_id(path);
	if (!name || !name[0]) {
		if (done) {
			done(false, YTM_NO_PLAYLIST_NAME, user);
		}
		return;
	}
	if (id <= 0) {
		if (done) {
			done(false, YTM_TRACK_NOT_OURS, user);
		}
		return;
	}
	if (!ytm_logged_in()) {
		if (done) {
			done(false, YTM_NOT_SIGNED_IN, user);
		}
		return;
	}
	ytmsync_playlist_create_with(name, id, (ytmsync_done_cb)done, user);
}

// Not const: "Show album" is filled in by the page (ytmservice_attach_open_album),
// long after this table was registered. The badge stays NULL -- this player's
// icon set has no YouTube Music badge, so the sleeve keeps the cached cover.
static sonix_addon_service_t youtubemusic = {
	.id = "youtubemusic",
	.set_root = set_root,
	.cache_dir = cache_dir,
	.owns_path = owns_path,
	.track_id = track_id,
	.downloading = downloading,
	.network_wanted = network_wanted,
	.clear_on_exit = clear_on_exit,
	.wipe = wipe,
	.fav_get = fav_get,
	.fav_refresh = fav_refresh,
	.fav_toggle = fav_toggle,
	.album_id = album_id,
	.playlists_known = playlists_known,
	.playlists_refresh = playlists_refresh,
	.playlists = playlists,
	.playlist_add = playlist_add,
	.playlist_create_with = playlist_create_with,
};

const sonix_addon_service_t *ytmservice_table(void) { return &youtubemusic; }

void ytmservice_attach_open_album(void *(*open_album)(const char *album_id, const char *title)) {
	youtubemusic.badge = NULL;
	youtubemusic.open_album = open_album;
}

void ytmservice_clear_gui(void) {
	youtubemusic.open_album = NULL;
	youtubemusic.badge = NULL;
}
