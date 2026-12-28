// Source: Rekkod-Tree/sonix-player-rekkod-mod, branch main, commit 1db1fa8cc3; adapted for subsonic addon: account mirror delegated to subsonicsync.c, playlists service hooks added, cache hooks kept as one-liners over subsoniccache.c.
#include "subsonicservice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../subsonic.h"
#include "subsoniccache.h"
#include "subsonicdl.h"
#include "subsonicsync.h"

// See subsonicservice.h. The cache hooks are one-liners over subsoniccache;
// the account half is subsonicsync, which keeps a mirror of the starred songs
// and the playlist list and owns the worker that writes back to the server.

static void set_root(const char *sd_root) {
	subsoniccache_set_root(sd_root);
	subsonicdl_set_root(sd_root);
}

static const char *cache_dir(void) { return subsoniccache_dir(); }

static bool owns_path(const char *path) { return subsoniccache_owns(path); }

// The interface numbers a track in an int and the caller only compares it with
// itself (service.h); Subsonic's own id is a string and lives in the sidecar.
// So the number is the file name's hash, truncated -- stable across restarts,
// which is all the caller needs to know that two paths are the same track.
static int track_id(const char *path) {
	if (!subsoniccache_is_track(path)) {
		return 0;
	}
	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	unsigned long long key = strtoull(name, NULL, 16);
	int id = (int)(key & 0x7fffffff);
	return id;
}

static bool downloading(void) { return subsoniccache_busy(); }

static bool network_wanted(void) { return subsoniccache_network_wanted(); }

// The cache is transient, swept on the way out; a song starred on the server is
// the account's and is never touched. The permanent Subsonic/ folder is user
// data, not this cache, and neither hook touches it.
static void clear_on_exit(void) { subsoniccache_clear_on_exit(); }

static void wipe(void) { subsoniccache_clear_on_exit(); }

static bool song_of(const char *path, char *out, size_t size) {
	if (out && size) {
		out[0] = '\0';
	}
	if (!path || !path[0] || !out || !size) {
		return false;
	}
	subsoniccache_song_id(path, out, size);
	return out[0] != '\0';
}

static bool fav_get(const char *path) {
	char song_id[SUBSONIC_ID_MAX];
	return song_of(path, song_id, sizeof(song_id)) && subsonicsync_is_favorite(song_id);
}

// The mirror is fetched once and then kept in step by the toggles. Nothing is
// called back when the mirror is already here (qobuzsync.c has the same rule).
static void fav_refresh(void (*done)(void)) { subsonicsync_favorites_refresh(done); }

static void fav_toggle(const char *path, bool want, sonix_addon_service_done_cb done, void *user) {
	char song_id[SUBSONIC_ID_MAX];
	if (!song_of(path, song_id, sizeof(song_id))) {
		if (done) {
			done(false, "not one of this service's tracks", user);
		}
		return;
	}
	subsonicsync_favorite_toggle(song_id, want, done, user);
}

static bool album_id(const char *path, char *out, size_t size) { return subsoniccache_album_id(path, out, size); }

// --- playlists --------------------------------------------------------------

static bool playlists_known(void) { return subsonicsync_playlists_known(); }

static void playlists_refresh(void (*done)(void)) { subsonicsync_playlists_refresh(done); }

static int playlists(sonix_addon_playlist_t *out, int max) {
	if (!out || max <= 0) {
		return 0;
	}
	if (max > SUBSONICSYNC_PLAYLISTS_MAX) {
		max = SUBSONICSYNC_PLAYLISTS_MAX;
	}
	subsonic_playlist_t *got = calloc((size_t)max, sizeof(*got));
	if (!got) {
		return 0;
	}
	int count = subsonicsync_playlists(got, max);
	for (int i = 0; i < count; i++) {
		snprintf(out[i].id, sizeof(out[i].id), "%s", got[i].id);
		snprintf(out[i].name, sizeof(out[i].name), "%s", got[i].name);
		out[i].track_count = got[i].song_count;
	}
	free(got);
	return count;
}

static void playlist_add(const char *playlist_id, const char *path, sonix_addon_service_done_cb done, void *user) {
	char song_id[SUBSONIC_ID_MAX];
	if (!playlist_id || !playlist_id[0] || !song_of(path, song_id, sizeof(song_id))) {
		if (done) {
			done(false, "not one of this service's tracks", user);
		}
		return;
	}
	subsonicsync_playlist_add(playlist_id, song_id, done, user);
}

static void playlist_create_with(const char *name, const char *path, sonix_addon_service_done_cb done, void *user) {
	char song_id[SUBSONIC_ID_MAX];
	if (!name || !name[0] || !song_of(path, song_id, sizeof(song_id))) {
		if (done) {
			done(false, !name || !name[0] ? "the playlist name is empty" : "not one of this service's tracks", user);
		}
		return;
	}
	subsonicsync_playlist_create_with(name, song_id, done, user);
}

// Not const: "show album" is filled in by the page, long after this table was
// registered. The badge stays NULL -- see subsonicservice.h.
static sonix_addon_service_t subsonic = {
	.id = "subsonic",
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

const sonix_addon_service_t *subsonicservice_table(void) { return &subsonic; }

void subsonicservice_attach_gui(void *(*open_album)(const char *album_id, const char *title)) {
	subsonic.badge = NULL;
	subsonic.open_album = open_album;
}

void subsonicservice_refresh_stars(void (*done)(void)) { subsonicsync_favorites_refresh(done); }

void subsonicservice_forget_stars(void) { subsonicsync_forget(); }

bool subsonicservice_star(const char *song_id, bool want, sonix_addon_service_done_cb done, void *user) {
	if (!song_id || !song_id[0]) {
		if (done) {
			done(false, "not one of this service's tracks", user);
		}
		return false;
	}
	subsonicsync_favorite_toggle(song_id, want, done, user);
	return true;
}

void subsonicservice_album_star(const char *album_id, bool want, sonix_addon_service_done_cb done, void *user) {
	subsonicsync_album_favorite(album_id, want, done, user);
}

bool subsonicservice_is_starred(const char *song_id) { return subsonicsync_is_favorite(song_id); }

bool subsonicservice_stop(void) {
	bool gone = subsonicsync_stop();
	subsonic.open_album = NULL;
	subsonic.badge = NULL;
	return gone;
}
