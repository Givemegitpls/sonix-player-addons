#ifndef TIDALCACHE_H
#define TIDALCACHE_H

#include <stdbool.h>
#include <stddef.h>

#include "src/system/streaming/tidal.h"

// Tidal tracks downloaded to the card and then played like any other file.
//
// The twin of qobuzcache.h, and the reasons for downloading instead of decoding
// on the fly are the same: decoder_open() wants a path, seeking inside a track
// requires going backwards, and with the file on disk the queue, the equalizer,
// ReplayGain, chapters and the progress bar work with no extra code. See
// qobuzcache.h for the full reasoning.
//
// Separate directory, and not for tidiness: the two services number tracks
// independently, and nothing prevents track 12345678 existing on both. In a
// single directory the second would find the first's file, decide it already
// had it and play the wrong song -- a silent failure of the kind that looks
// like witchcraft. Distinct directories make that impossible by construction,
// and give qobuzcache_owns()/tidalcache_owns() a clean answer about who owns a
// path: that is how the player knows which badge to draw and which account to
// send the star to.
//
// What is here and not in Qobuz: segments. Qobuz answers with a URL and one
// file is downloaded. Tidal, in hi-res, answers with a list of MP4 segments to
// reassemble. That work lives in mp4flac.c; here is the loop that requests them
// one by one and feeds them in. From outside nothing changes: a growing .flac
// comes out, and whatever plays it neither knows nor needs to know where it
// came from.

// The cache is a folder of the addon's own -- <addon>/cache -- and not a place
// in the card root or in the `.local/` tree, which belongs to the player
// (addons/common/addonfs.h). The tracks, their tags and their covers are all
// this one directory.
#define TIDALCACHE_DIRNAME "cache"

// Where it was until the move, below the card root. Named here, next to what
// replaced it, because addon.c renames the old directory into the new one once
// (addonfs.h) and the two names belong together.
#define TIDALCACHE_DIR_OLD ".local/tidal-cache"

// The same ceiling as Qobuz. The two count separately, so in the worst case --
// using both on the same day -- they take twice as much. That is deliberate:
// they are two transient caches that empty themselves, and a shared budget
// would mean listening to Tidal deletes what was being listened to on Qobuz.
#define TIDALCACHE_MAX_BYTES (1024L * 1024L * 1024L)

// Where the card is. Once at startup and on every card change; NULL or empty
// disables the cache (and with it Tidal, which cannot play anything without
// it).
void tidalcache_set_root(const char *sd_root);
bool tidalcache_ready(void);

// The addon's own folder on the card: `host->dir`, and the card it sits in.
// From then on the cache is "<addon>/cache", and set_root() puts the two
// together, so that a card which comes back at another mount point takes the
// cache with it. Only the part below the card root is kept: the mount point
// moves, the folder inside the card does not.
//
// Called from init(), after addon_cache_dir() has made the folder. With no
// folder set the cache stays disabled -- an addon that could not say where it
// lives has nowhere to write.
void tidalcache_set_addon_dir(const char *addon_dir, const char *sd_root);

// The path this track would have. Says nothing about whether it exists.
void tidalcache_path(long track_id, const char *mime, char *out, size_t size);

// True if the track has been downloaded in full.
bool tidalcache_has(long track_id, const char *mime, char *out, size_t size);

// Like tidalcache_has, but without knowing the format: tries every extension
// this cache may have used. Needed by callers that queue a track before asking
// Tidal for it -- the name is guessed from the selected quality, and if Tidal
// sent a different container the file is still there under another name. It
// matters more here than on Qobuz: which container arrives depends on the
// manifest, and the manifest is only seen at play time.
bool tidalcache_find(long track_id, char *out, size_t size);

// Starts downloading the track described by `stream` and puts the local path in
// `out`.
//
// Returns as soon as there is enough material for the decoder to open the file;
// the rest keeps downloading on its own thread, and the caller can hand the
// path to playback immediately. A track already in the cache returns
// immediately without touching the network.
//
// Blocks for the duration of the prebuffer, so call it from a worker thread,
// never from the GUI thread.
//
// `duration_secs` is the duration according to the API: it gives the bytes per
// second playback will consume, and hence how much must be in hand before
// starting. 0 when unknown.
//
// `stream` is copied: the caller can free its own as soon as this returns.
bool tidalcache_start(long track_id, const tidal_stream_t *stream, int duration_secs, char *out, size_t size);

// The extension this stream's file will have, without the dot. Gives the name
// before the download begins.
const char *tidalcache_extension(const tidal_stream_t *stream);

// Waits until no download is in progress. Only one runs at a time, for the same
// reason as Qobuz: a caller prefetching the next track calls this before
// starting, otherwise it competes for network and card with the track being
// listened to right now.
//
// The turn is shared with qobuzcache: it is the network and the card that are
// single, not the service. See streamturn.h.
void tidalcache_wait_idle(void);

// Called when the prebuffer will take more than a moment, with the estimate in
// seconds. Called from the download thread: the receiver must bounce to the GUI
// thread itself.
void tidalcache_set_slow_start_cb(void (*cb)(int seconds));

// Abandons downloads in progress. Call when switching to another track: the
// previous one is no longer needed and the bandwidth belongs to this one.
void tidalcache_abandon_all(void);

// The id of the track downloading right now, 0 if none.
long tidalcache_downloading_id(void);

// "Tidal needs the network", even when nothing is downloading at this instant.
// Needed by the Wi-Fi parking logic (power.c): see the long comment on
// qobuzcache_set_network_wanted().
void tidalcache_set_network_wanted(bool wanted);
bool tidalcache_network_wanted(void);

// True if `path` is inside the Tidal cache.
bool tidalcache_owns(const char *path);

// The cache directory, or NULL with no card.
const char *tidalcache_dir(void);

// Writes beside the track what the API knows and the file does not: title,
// artist, album (in `<file>.tags`) and the cover (in `<stem>.jpg`).
//
// This matters more than on Qobuz, not less: a FLAC stitched back from DASH
// segments has no tags at all, because the tags live in the metadata blocks the
// MP4 does not carry. Without this sidecar the player would show
// "12345678.flac" for every hi-res track.
//
// Used for queue placeholders, before a track has been requested: an existing
// file is located by every extension, otherwise the name is guessed from
// `mime`.
void tidalcache_write_sidecars(long track_id, const char *mime, const char *title, const char *artist,
							   const char *album, const char *album_id, int track_number, const char *cover_url);

// The same sidecars for a track whose stream is already known. The path uses
// the real stream container from tidalcache_extension(), so a hi-res DASH FLAC
// gets its tags beside the `.flac` file rather than the wrapper's `.m4a` name.
void tidalcache_write_sidecars_for_stream(long track_id, const tidal_stream_t *stream, const char *title,
										  const char *artist, const char *album, const char *album_id, int track_number,
										  const char *cover_url);

// The Tidal album id the track belongs to, read back from the sidecar. False if
// the path is not from this cache or the sidecar does not say. Used by "Show
// album" in the player.
bool tidalcache_album_id(const char *path, char *out, size_t size);

// Why the last tidalcache_start() failed, as a sentence fit to display. Empty
// on success. Per thread, like http_last_error().
const char *tidalcache_last_error(void);

// The Tidal track id from the local path, 0 if that path is not a track of this
// cache. The file name is the id ("12345678.flac"): a playing file always maps
// back to the Tidal track, which is what lets the player's favourite star and
// playlists reach the account, and the Tidal badge appear on the cover.
long tidalcache_track_id(const char *path);

// How many tracks between automatic cache sweeps. 0 = none: the ceiling's prune
// deletes one track at a time when the ceiling is reached, and the shutdown
// clear and the Downloads page still empty the directory on request. A burst of
// tens of megabytes from the thread that also feeds playback is what puts this
// device's card (jzmmc) into its 3 s timeouts.
#define TIDALCACHE_CLEAR_EVERY 0

// Call for every track that enters the cache, with its path: it keeps the ring
// of recently downloaded files, which the ceiling's prune spares.
void tidalcache_note_played(const char *path);

#define TIDALCACHE_PROTECTED_MAX 64

// The tracks the queue expects to play: the current one and those after it. The
// automatic sweep skips them. Call from the GUI thread.
void tidalcache_set_protected(const char *const *paths, int count);

// Call on the way out (shutdown, reboot). Only this cache is touched: the list
// covers the pages download live in the player's own `.local/listart` and are
// the player's to clear (listart.h), not an addon's.
void tidalcache_clear_on_exit(void);

// Current size, and how to empty it.
long tidalcache_bytes(void);
void tidalcache_clear(void);

// The addon's stop hook, for this module: no download of this cache may still
// be running when the library is unmapped. Abandons the one in flight (the same
// generation bump a track change uses), waits for its thread to fall out of the
// loop (bounded, tidalworkers.h), and drops the callbacks and flags the page and
// the power manager had come to rely on. Call after the page has stopped -- the
// page's prefetch worker starts downloads.
//
// False: the download thread is still inside the library.
bool tidalcache_stop(void);

#endif /* TIDALCACHE_H */
