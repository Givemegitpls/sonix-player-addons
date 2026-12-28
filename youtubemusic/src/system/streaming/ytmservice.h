// Source: original for the youtubemusic addon, shaped after
// addons/qobuz/src/system/streaming/qobuzservice.h and
// addons/subsonic/src/system/streaming/subsonicservice.h; GPL-3.0.
#ifndef YTMSERVICE_H
#define YTMSERVICE_H

#include <stdbool.h>
#include <stddef.h>

#include "src/addon/addon_service.h"

// YouTube Music as the rest of the player sees it (src/addon/addon_service.h,
// docs/ADDONS.md, "A service rather than an app").
//
// The player asks two kinds of question, and this table answers the second:
//
//   * before the library is opened -- is this path YouTube Music's, may the
//     device sleep, is a download running -- answered from the manifest's
//     owns_paths/cache_path and, once open, from this table;
//   * about the account -- the star, "Add to playlist", "Show album" -- which
//     only the service can answer.
//
// The table is exported through sonix_addon_service_entry() and registered as
// soon as the library is open, before init(). Every function here therefore has
// to survive the cache/session not being set up yet, and must not touch LVGL.
// The account hooks are called on the UI thread and their `done` callback runs
// on ytmsync's worker, as addon_service.h specifies.

const sonix_addon_service_t *ytmservice_table(void);

// Called from ytmpage_init(): "Show album" opens the page's album track list.
// `badge` stays NULL: the player's icon set has no YouTube Music badge.
void ytmservice_attach_open_album(void *(*open_album)(const char *album_id, const char *title));

// Clears the GUI pointers on unload (stop()), before the library may be
// unmapped and the player calls through the table again.
void ytmservice_clear_gui(void);

#endif /* YTMSERVICE_H */
