// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// reduced to the books addon UI-side state (physical keys use the Gravity evdev grab).
#ifndef READINGKEYS_H
#define READINGKEYS_H

#include <stdbool.h>
#include <stdint.h>

// Reading-button state for the books addon.
//
// The player's fork had these hooks in system.c; in this addon the physical
// buttons are grabbed through /dev/input the way gravity/platform/touch.c does,
// so only the UI-side session state and the saved volume-key choice live here.
//
// Source: lilblock1/Sonix-Books, codex/common-book-formats, 3b450a4a35
// (sonix-player/src/system/input/readingkeys.{c,h}); reduced to the addon's
// own evdev key capture and the addon settings store.

typedef enum {
	READINGKEYS_VOLUME_NORMAL = 0,
	READINGKEYS_VOLUME_UP_PREV,
	READINGKEYS_VOLUME_UP_NEXT,
	READINGKEYS_VOLUME_MODE_COUNT
} readingkeys_mode_t;

readingkeys_mode_t readingkeys_mode(void);
void readingkeys_set_mode(readingkeys_mode_t mode);

void readingkeys_enter(readingkeys_mode_t mode);
void readingkeys_leave(void);
bool readingkeys_active(void);
uint32_t readingkeys_epoch(void);

#endif /* READINGKEYS_H */
