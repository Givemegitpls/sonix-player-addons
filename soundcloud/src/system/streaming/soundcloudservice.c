// Source: CookieCaptainD/sonix-player, branch feat/soundcloud-17, commit 7010f05cc/30ad720185; adapted for soundcloud addon: the sonix_addon_service_entry table over the
// addon's cache and sync modules, modelled on qobuz/tidal.
#include "soundcloudservice.h"

#include <stdio.h>

#include "src/system/streaming/soundcloudcache.h"
#include "src/system/streaming/soundcloudsync.h"

// A SoundCloud cache path is "<cache>/<numeric>.mp3", rebuilt as a
// "soundcloud:tracks:<numeric>" URN for the favourites mirror.
static bool fav_get(const char *path) {
	char urn[SOUNDCLOUD_ID_MAX];
	return soundcloudcache_track_urn(path, urn, sizeof(urn)) && soundcloudsync_is_favorite(urn);
}

static void fav_refresh(void (*done)(void)) { soundcloudsync_favorites_refresh(done); }

static void fav_toggle(const char *path, bool want, sonix_addon_service_done_cb done, void *user) {
	char urn[SOUNDCLOUD_ID_MAX];
	if (!soundcloudcache_track_urn(path, urn, sizeof(urn))) {
		if (done) {
			done(false, "not one of this service's tracks", user);
		}
		return;
	}
	soundcloudsync_favorite_toggle(urn, want, done, user);
}

static bool album_id(const char *path, char *out, size_t size) {
	(void)path;
	if (out && size) {
		out[0] = '\0';
	}
	return false; // SoundCloud's public API has no albums
}

static bool playlists_known(void) { return soundcloudsync_playlists_known(); }
static void playlists_refresh(void (*done)(void)) { soundcloudsync_playlists_refresh(done); }

static int playlists(sonix_addon_playlist_t *out, int max) {
	if (!out || max <= 0) {
		return 0;
	}
	soundcloud_playlist_t got[SOUNDCLOUDSYNC_PLAYLISTS_MAX];
	int total = soundcloudsync_playlists(got, SOUNDCLOUDSYNC_PLAYLISTS_MAX);
	if (total <= 0) {
		return total;
	}
	int count = total < max ? total : max;
	for (int i = 0; i < count; i++) {
		snprintf(out[i].id, sizeof(out[i].id), "%.63s", got[i].id);
		snprintf(out[i].name, sizeof(out[i].name), "%.127s", got[i].title);
		out[i].track_count = got[i].track_count;
	}
	return count;
}

// Not const: the badge and the album page are filled in by the page
// (soundcloud_service_attach_gui), long after this table is registered.
static sonix_addon_service_t soundcloud = {
	.id = "soundcloud",
	.set_root = soundcloudcache_set_root,
	.cache_dir = soundcloudcache_dir,
	.owns_path = soundcloudcache_owns,
	.track_id = soundcloudcache_track_id,
	.downloading = soundcloudcache_downloading,
	.network_wanted = soundcloudcache_network_wanted,
	.clear_on_exit = soundcloudcache_clear_on_exit,
	.wipe = soundcloudcache_wipe,
	.fav_get = fav_get,
	.fav_refresh = fav_refresh,
	.fav_toggle = fav_toggle,
	.album_id = album_id,
	.playlists_known = playlists_known,
	.playlists_refresh = playlists_refresh,
	.playlists = playlists,
	// SoundCloud's remaining write paths (adding to a playlist / creating one)
	// are not part of the fork's client; the picker leaves those actions off.
	.playlist_add = NULL,
	.playlist_create_with = NULL,
};

const sonix_addon_service_t *soundcloud_service_table(void) { return &soundcloud; }

void soundcloud_service_attach_gui(const void *badge, void *(*open_album)(const char *album_id, const char *title)) {
	soundcloud.badge = badge;
	soundcloud.open_album = open_album;
}
