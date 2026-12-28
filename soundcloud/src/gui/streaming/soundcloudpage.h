// Source: CookieCaptainD/sonix-player, branch feat/soundcloud-17, commit 7010f05cc/30ad720185; adapted for soundcloud addon: screens registered with the addon host, stop
// hook for workers/hooks, SC() layout scaling, addon-local English strings.
#ifndef SOUNDCLOUDPAGE_H
#define SOUNDCLOUDPAGE_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// The SoundCloud pages: the main one, plus sign-in, search, results and account
// settings. Built once at start-up; every page is reused afterwards.
// `id` is the host's name for this addon (host->id), cached here because every
// screen built below has to be handed to the shell with it
// (sonix_addon_own_screen): the screen list addon_unload() walks is keyed by it.
void soundcloudpage_init(gui_config_t *cfg, const char *id);

// The page going away, for the addon's stop hook: worker told to leave and
// waited for, hooks withdrawn, open dialogs closed, every pointer cleared.
// False when the worker is still inside the library (addon.h).
bool soundcloudpage_stop(void);

// The main page, for the streaming grid. Global rather than behind a function:
// the grid keeps the address of the variable (grid_entry_t.target).
extern lv_obj_t *soundcloud_screen;

// The 52x52 service badge, compiled into the addon (soundcloudbadge.c).
extern const lv_image_dsc_t soundcloud_badge;

#endif /* SOUNDCLOUDPAGE_H */
