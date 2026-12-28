// Source: adapted for the youtube addon from
// addons/youtubemusic/src/system/streaming/ytmcache.h (trianayulianto/sonix-ap80
// main be54bfd15e356512c387aefed83d00f074f52f0a, GPL-3.0): regular YouTube
// audio cache under Addons/youtube/cache, file-only (no DASH/FLAC), paced with
// common/cardpace, cancellable with http_stream_wake().
#ifndef YTCACHE_H
#define YTCACHE_H

#include <stdbool.h>
#include <stddef.h>

#include "src/system/streaming/yt.h"

#define YTCACHE_DIR "cache"

// Ceiling for the transient audio cache. Pruning removes one track (the least
// recently played) at a time when the ceiling is reached, never a burst sweep.
#define YTCACHE_MAX_BYTES (512L * 1024L * 1024L)

// Per-file ceiling: ~2 hours of ~136 kbps audio. Longer videos are refused
// with a clear error instead of filling the card.
#define YTCACHE_FILE_LIMIT (150L * 1024L * 1024L)

// Automatic whole-cache sweeps stay off (card writes must be paced, never
// deleted in a burst while something plays).
#define YTCACHE_CLEAR_EVERY 0

#define YTCACHE_PROTECTED_MAX 64

// Hash an 11-character YouTube video id to the positive 31-bit id used as
// the cache file name (<id>.aac / <id>.opus). Stable across restarts.
long ytcache_id_for(const char *video_id);

void ytcache_set_root(const char *addon_dir);
bool ytcache_ready(void);

// The path this track would have. Says nothing about whether it exists.
void ytcache_path(long track_id, const char *mime, char *out, size_t size);
const char *ytcache_extension(const yt_stream_t *stream);

bool ytcache_has(long track_id, const char *mime, char *out, size_t size);
bool ytcache_find(long track_id, char *out, size_t size);

// Ogg Opus IS available to play while its file downloads (the player's Opus
// decoder follows a growing file and takes its duration from the sidecar
// `duration=` written here). Ogg Opus is handed back by ytcache_start() after
// a small prebuffer, with the rest still downloading on a worker thread; AAC
// waits for the whole file because the player has no growing AAC reader.
// On any failure returns false, leaves no complete-looking file and sets
// ytcache_last_error() / ytcache_last_http_status(). `stream` is copied.
bool ytcache_start(long track_id, const yt_stream_t *stream, int duration_secs, char *out, size_t size);

void ytcache_wait_idle(void);
void ytcache_set_slow_start_cb(void (*cb)(int seconds));
void ytcache_abandon_all(void);

long ytcache_downloading_id(void);
bool ytcache_downloading_path(char *out, size_t size);
void ytcache_set_network_wanted(bool wanted);
bool ytcache_network_wanted(void);

bool ytcache_owns(const char *path);
const char *ytcache_dir(void);
long ytcache_track_id(const char *path);

// Sidecars: <id>.<ext>.tags and <id>.jpg (cover). `album` is "YouTube" here;
// tags are written atomically (tmp + rename).
void ytcache_write_sidecars(long track_id, const char *mime, const char *title, const char *artist,
							const char *album, int track_number, const char *cover_url, int duration_secs);

// Writes 1 to /proc/sys/vm/drop_caches on the device (no-op on host builds),
// releasing clean page-cache pages before a media download. Logged.
void ytcache_drop_page_cache(void);

const char *ytcache_last_error(void);
// HTTP status of the last media request on this thread when it failed at the
// HTTP layer (403/429 on a refused ranged GET, etc), 0 otherwise. Used by the
// page to try another player client's fresh URL when media is refused.
int ytcache_last_http_status(void);
int ytcache_duration_secs(const char *path);

void ytcache_note_played(const char *path);
void ytcache_set_protected(const char *const *paths, int count);

void ytcache_clear_on_exit(void);
long ytcache_bytes(void);
void ytcache_clear(void);

// Stops download threads for addon unload: refuses new downloads, wakes the
// open media socket with http_stream_wake() and waits a bounded time. True
// when no thread is left in the library.
bool ytcache_stop(void);

#endif /* YTCACHE_H */
