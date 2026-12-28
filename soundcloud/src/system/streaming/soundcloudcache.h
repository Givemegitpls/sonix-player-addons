// Source: CookieCaptainD/sonix-player, branch feat/soundcloud-17, commit 7010f05cc/30ad720185; adapted for soundcloud addon: cache moved from .local/soundcloud-cache to
// <addon>/cache, downloads paced with common/cardpace, stop/network hooks
// added for the addon service table, and strings are addon-local English.
#ifndef SOUNDCLOUDCACHE_H
#define SOUNDCLOUDCACHE_H

#include <stdbool.h>
#include <stddef.h>

#include "src/system/streaming/soundcloud.h"

// SoundCloud tracks on the card, played like any local file.
//
// The reasons are the same as for Qobuz: the decoders open paths, a seek needs
// to go backwards, and the queue, the equalizer and the progress bar all work
// once the bytes are in a file. SoundCloud answers a progressive MP3 request
// with a redirect to its CDN; the OAuth token goes on the first hop only and
// the download that follows carries no account credentials.
//
// Playback starts once the prebuffer in streamturn.h has arrived. The file is
// written to its final name, because a rename mid-download would swap the file
// under the decoder. An empty marker beside it records completeness: a file
// with a marker is a half-download and is fetched again.

// The cache is a folder of the addon's own -- <addon>/cache -- and not a place
// in the card root or in the `.local/` tree, which belongs to the player
// (addons/common/addonfs.h).
#define SOUNDCLOUDCACHE_DIRNAME "cache"

// Where it was until the move, below the card root. Named here, next to what
// replaced it, because addon.c renames the old directory into the new one once
// (addonfs.h) and the two names belong together.
#define SOUNDCLOUDCACHE_DIR_OLD ".local/soundcloud-cache"

// A gigabyte is several days of listening at 128 kbit/s, and still small enough
// not to quietly take over a 32 GB card with files the user never put there.
#define SOUNDCLOUDCACHE_MAX_BYTES (1024L * 1024L * 1024L)

// The addon's own folder on the card: `host->dir`, and the card it sits in.
// From then on the cache is "<addon>/cache", and set_root() puts the two
// together, so that a card which comes back at another mount point takes the
// cache with it. Only the part below the card root is kept: the mount point
// moves, the folder inside the card does not.
void soundcloudcache_set_addon_dir(const char *addon_dir, const char *sd_root);

// Where the card is. NULL or empty disables the cache. Called at startup and on
// every card change.
void soundcloudcache_set_root(const char *sd_root);
bool soundcloudcache_ready(void);

// The cache directory, or NULL with no card.
const char *soundcloudcache_dir(void);

// The path this id would have, whether or not the file is there. The id is a
// URN ("soundcloud:tracks:12345"); its last component becomes the file name.
void soundcloudcache_path(const char *id, char *out, size_t size);

// True only for a complete, non-empty download. The path is copied to `out`
// when that is wanted.
bool soundcloudcache_has(const char *id, char *out, size_t size);

// Downloads `stream->url` into the cache and puts the local path in `out`.
//
// Returns once there is enough for the decoder to open the file; the rest
// arrives on a worker. Blocks for the prebuffer, so call from a worker thread.
// `duration_secs` is the API's length in seconds, used to work out how much
// must be in hand before playback starts; 0 means use the fixed prebuffer.
bool soundcloudcache_start(const char *id, const soundcloud_stream_t *stream, int duration_secs, char *out,
						   size_t size);

// Writes "<file>.tags" (title and artist) and "<stem>.jpg" beside the track's
// cache path. Call on the worker AFTER soundcloudcache_start() has started the
// audio download/prebuffer. Tags are written immediately; the cover is fetched
// on a serialised background thread so it never delays playback, and a cover
// failure is ignored.
void soundcloudcache_write_sidecars(const soundcloud_track_t *track, const char *path);

// Removes every file, including interrupted downloads and their markers.
// False when there is no cache directory or it could not be opened.
bool soundcloudcache_clear(void);

// True when `path` is a file in this cache. The player asks this of the file
// it is about to play to decide which service owns it.
bool soundcloudcache_owns(const char *path);
bool soundcloudcache_is_track(const char *path);

// Rebuilds the SoundCloud track URN from a cache file's name, and the numeric
// id from it for the service table. False when `path` is not a cache track.
bool soundcloudcache_track_urn(const char *path, char *out, size_t size);
int soundcloudcache_track_id(const char *path);

// True while a download is in progress.
bool soundcloudcache_downloading(void);
void soundcloudcache_set_network_wanted(bool wanted);
bool soundcloudcache_network_wanted(void);

// Called on shutdown / factory reset.
void soundcloudcache_clear_on_exit(void);
void soundcloudcache_wipe(void);

// Why the last soundcloudcache_start() failed, as a sentence fit to display.
// Empty on success. Per thread, like http_last_error().
const char *soundcloudcache_last_error(void);

// The addon's stop hook: no download of this cache may still be running when
// the library is unmapped. Abandons the one in flight (the same generation bump
// a track change uses), waits for its thread to fall out of the loop, and
// unregisters the abandon hook. False when a worker is still inside the library.
bool soundcloudcache_stop(void);

#endif /* SOUNDCLOUDCACHE_H */
