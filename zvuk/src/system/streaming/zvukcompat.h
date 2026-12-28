#ifndef ZVUKCOMPAT_H
#define ZVUKCOMPAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "src/system/library/mp4flac.h"

// The handful of player functions rekkod's fork had and this player does not.
//
// Zvuk was a service of that fork, and its six modules call the player in its
// own vocabulary. Most of it is here already -- http_get_ex, the playlist
// reader, device_state, the card helpers -- but a few calls have no counterpart
// at all, and every one of them is written out below with what this player has
// instead and what the substitution costs. They carry a zvuk_ prefix rather
// than the player's names on purpose: if the player ever grows the real
// function, a local definition of the same name would shadow it silently.
//
// What is missing, and why it is not simply added to the player:
//
//   playlist_replace_path()              the queue cannot rename an entry in
//                                        place; rebuilt through the public
//                                        playlist_load_paths()
//   device_state_note_metadata_available no metadata revision in device_state:
//                                        the tags appear at the next track
//   sleeptimer_expiration_serial()       no serial on the sleep timer
//   storage_pin_card()                   no mount pin: an fd on the card root
//   http_set_thread_stream_headers()     http_stream_open() now takes caller
//                                        headers via opts.extra_headers; the
//                                        cache passes them itself, other callers
//                                        still do not (http_get_ex() does)
//   http_set_thread_timeout_cap()        no per-thread cap; the timeout is
//                                        passed per call
//   gui_post_or_free()                   gui_post() answers false when the
//                                        queue is full; the caller frees
//   mp4flac_payload()                    the player unwraps DASH segments, not
//                                        a streamed mdat
//   mp4flac_total_samples()              no sample counting (see above)
//   mp4flac_patch_total_samples()        not in this player's mp4flac.c; the
//                                        five bytes are rewritten here
//
// All of them are safe from any thread unless a comment says otherwise; the
// ones that touch the interface say so.

// Renames every queue entry that is `old_path` to `new_path`, and returns how
// many. GUI thread.
//
// The player's queue is a black box: playlist_replace_path() does not exist,
// and the entry is the guess "<id>.flac" that zvukplay.c puts in the queue
// before the file is fetched (the real extension is only known once the stream
// answers). So the queue is rebuilt from its own paths with
// playlist_load_paths(), keeping the current position. What that costs: the
// appended/library bookkeeping of the queue is dropped and a shuffle deals the
// upcoming order again -- the same tracks, possibly in another order. Called
// once per fetched track, on the UI thread.
int zvuk_playlist_replace_path(const char *old_path, const char *new_path);

// The file `path` now has tags to read. This player reads a track's metadata
// once, when the track is loaded (device_state.h), and has no way to ask for it
// again; the streaming queue loads a track only after its file is there, so the
// call is a no-op that keeps the module's flow unchanged.
void zvuk_device_state_note_metadata_available(const char *path);

// The sleep timer's serial in the fork: a job that started before the timer was
// reset must not start playback after it. This player's sleeptimer.h has no
// serial, so the guard degenerates to "nothing was reset meanwhile" -- a track
// fetched just as the timer fires may still start.
unsigned zvuk_sleeptimer_expiration_serial(void);

// The card's root, and an fd on it: fstatat() through that fd is how zvukdl.c
// checks that the folder it is about to write into is still on the same card it
// admitted. -1 and errno when there is no card. The caller closes the fd.
int zvuk_storage_pin_card(char *out, size_t size);

// The browser headers the CDN is asked with. They are passed explicitly as
// http_stream_opts_t.extra_headers by the cache's ranged windows (and by
// http_get_ex() where a GET needs them); this call records nothing.
void zvuk_http_set_thread_stream_headers(const char *headers);

// A cap on the thread's HTTP timeouts. This player's http.h takes the timeout
// per call, so the cap is not recorded.
void zvuk_http_set_thread_timeout_cap(int secs);

// gui_post() for a heap-allocated `user`: this player's gui_post() says whether
// the message was queued, so a caller that allocated its argument has to free it
// when the answer is no. The fork had one call for both.
void zvuk_gui_post_or_free(void (*cb)(void *), void *user);

// The mdat payload of a non-fragmented MP4 as it comes: FLAC frames back to
// back, which is what the file already holds after mp4flac_begin() wrote the
// signature and the STREAMINFO.
bool zvuk_mp4flac_payload(mp4flac_t *m, const uint8_t *data, size_t size);

// The length in samples. Not counted here: mp4flac_t in this player has no
// timing fields, and a Zvuk FLAC arrives with its STREAMINFO filled in.
uint64_t zvuk_mp4flac_total_samples(const mp4flac_t *m);

// Writes `samples` into the STREAMINFO of the finished .flac when it says 0
// (unknown) there. Five bytes rewritten in place; nothing else is touched.
bool zvuk_mp4flac_patch_total_samples(const char *path, uint64_t samples);

#endif /* ZVUKCOMPAT_H */
