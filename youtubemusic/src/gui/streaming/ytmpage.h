// Source: trianayulianto/sonix-ap80, branch main, commit be54bfd15e356512c387aefed83d00f074f52f0a (identical blobs in the local upstream cache ref refs/forks/Fos4ity__sonix-ap80/ap80 at 36ab20d700d4c28e98c21066047803b8b1cad206); GPL-3.0.
// Adapted for the youtubemusic addon: addon ABI/lifecycle, addon-local settings/session, cache under Addons/youtubemusic/cache, paced card writes, cancellable downloads, English string fallbacks, listart covers, SC() layout, stop() hooks.
#ifndef YTMPAGE_H
#define YTMPAGE_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The YouTube Music pages: the main one, login, search and the results list (a
// single list, reused for tracks, albums, artists and playlists).
// `addon_id` is sonix_addon_host_t::id (for sonix_addon_own_screen()) and
// `addon_dir` is host->dir (for the cache under <addon>/cache).
void ytmpage_init(gui_config_t *cfg, const char *addon_id, const char *addon_dir);

// Takes the page apart for the addon's stop(): timers, hooks, the cache and
// both workers, the four screens opened beside the one init() returned, and
// every screen pointer. False when a bounded wait found a worker still in the
// library.
bool ytmpage_stop(void);

// The main page, for the streaming grid.
extern lv_obj_t *ytm_screen;

// Opens the track list of a YouTube Music album from outside: the player's
// "show album" when what is playing came from YouTube Music. False when it
// cannot be done (not logged in, missing id).
bool ytmpage_open_album(const char *album_id, const char *title);

// Searches YouTube Music for `query` ("artist title") and plays the first
// track it finds, followed by YouTube Music's mix for it; the player opens when
// the music starts. Needs no sign-in. False when there is nothing to search for.
bool ytmpage_play_search(const char *query);

// The list page, for callers that need to know where back leads.
extern lv_obj_t *ytm_list_screen;

// "Can this file be played right now?", for the queue. ytmpage_init()
// registers it itself with device_state_add_prepare_cb(); it is declared here
// because it is defined elsewhere in the file than where it is registered.
bool ytmpage_prepare_track(const char *path);

#endif /* YTMPAGE_H */
