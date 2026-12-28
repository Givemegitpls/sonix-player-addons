// Source: siesta5787/sonix-player, branch main, commit c79aeec65f; adapted for subsonic addon: subsonic_track_t, addon sd_root/multi-server session, cardpace writes, stop/unload and streamturn yield support.
#ifndef SUBSONICDL_H
#define SUBSONICDL_H

#include <stdbool.h>
#include <stddef.h>

#include "../../../subsonic.h"

// Subsonic tracks kept on the card for good, as ordinary files:
//
//   <card>/Subsonic/<album artist>/<album>/<disc-><track> <title>.<ext>
//
// with the album's cover beside them as cover.jpg (or cover.png). The file is
// the server's own, unconverted (subsonic_original_url), so its tags come with
// it and the library reads it like any other file once Detect changes has run.
// Unlike subsoniccache.h nothing here is ever swept or emptied.
//
// What is asked for is a collection -- an album, a playlist, the starred
// tracks -- and the thread works out its songs itself, so a playlist longer
// than the page on screen is downloaded whole. Tracks already on the card are
// skipped, so asking again for an album that was cut short fetches only what
// is missing.
//
// One file at a time, on a thread of its own, written under a hidden
// ".<name>.part" and renamed when complete, paced by common/cardpace.h so the
// card is never filled faster than it retires writes. The download turn
// (streamturn.h) is taken per file and given up at once when playback needs
// it: the file that was cut is started again afterwards. What is queued lives
// in memory only; a power cycle forgets it, and asking again picks up where
// the card left off.

#define SUBSONICDL_FOLDER "Subsonic"

typedef enum {
	SUBSONICDL_ALBUM,
	SUBSONICDL_PLAYLIST,
	SUBSONICDL_STARRED, // the starred tracks; `id` is ignored
} subsonicdl_kind_t;

typedef struct {
	bool running;		   // something is queued or downloading
	int total;			   // tracks queued in this run, including those done
	int done;			   // downloaded in this run
	int skipped;		   // already on the card
	int failed;			   // gave up on
	int resolving;		   // collections whose songs are still being asked for
	long long bytes_done;  // of the file downloading now
	long long bytes_total; // its size, 0 when the server did not say
	char current[SUBSONIC_TITLE_MAX]; // its title, empty when none
} subsonicdl_status_t;

// The card root, from init() and the service's set_root(). NULL or "" means
// there is no card.
void subsonicdl_set_root(const char *sd_root);

// <card>/Subsonic, or "" when there is no card.
const char *subsonicdl_root(void);

// Where `track` is kept. False when there is no card. Says nothing about
// whether the file exists.
bool subsonicdl_path(const subsonic_track_t *track, char *out, size_t size);

// True, with the path in `out` (which may be NULL), when the track is on the
// card.
bool subsonicdl_find(const subsonic_track_t *track, char *out, size_t size);

// Queues a collection. Returns at once; the songs are asked for on the
// download thread. False when there is no card or no session.
bool subsonicdl_add(subsonicdl_kind_t kind, const char *id, const char *title);

// Drops everything queued and stops the file downloading now, deleting what it
// wrote. Returns at once.
void subsonicdl_cancel(void);

void subsonicdl_status(subsonicdl_status_t *out);

// True while anything is queued or downloading: the network is wanted.
bool subsonicdl_busy(void);

// True when `path` is inside the Subsonic folder.
bool subsonicdl_owns(const char *path);

// Gives the network to playback: the file downloading now is abandoned and
// queued again. Registered with streamturn's abandon table.
void subsonicdl_yield(void);

// Called on the download thread when a run ends: everything queued has been
// downloaded, skipped or given up on, or the run was cancelled. The receiver
// must bounce to the GUI thread itself.
typedef void (*subsonicdl_finished_cb)(int done, int skipped, int failed, bool cancelled);
void subsonicdl_set_finished_cb(subsonicdl_finished_cb cb);

// Stops the worker for good: cancels the download in flight, wakes its socket,
// unregisters the streamturn hook and waits (subsonicstop.h). False when a
// thread is still inside the library.
bool subsonicdl_stop(void);

#endif /* SUBSONICDL_H */
