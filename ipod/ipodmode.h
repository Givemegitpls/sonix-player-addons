#ifndef SONIX_IPODMODE_H
#define SONIX_IPODMODE_H

#include "src/gui/shell/gui.h"
#include "src/addon/addon.h"

// The iPod skin, taken from Rage-os (hkhrithik007/Rage-os,
// sonix-player/src/gui/nowplaying/ipodmode.*, GPL-3.0). It is a page: build it
// with the host's screen size, and the page sets itself up again on every entry
// through LV_EVENT_SCREEN_LOADED -- so ipod_page_enter() is what loaded() calls,
// not init().

// Creates the screen (once) and returns it. Does not switch to it: the shell
// switches to the screen init() returned.
lv_obj_t *ipod_page_build(const sonix_addon_host_t *host);

// Resets the menus for a fresh entry (Still called on every SCREEN_LOADED).
void ipod_page_enter(void);

// Hides the sleeve if one is up.
void ipod_page_release_art(void);

// Deletes the page's timers, closes the menus and releases the artwork.
// True: nothing of this library is executing after it returns.
bool ipod_page_stop(void);

#endif
