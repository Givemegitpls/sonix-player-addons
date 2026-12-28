// Source: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17; adapted for airhockey: addon entry/stop, plain English strings without tr(), SC() layout scaling, card settings via common/store, timer/worker cleanup.
#ifndef GUI_HIGHSCORE_H
#define GUI_HIGHSCORE_H

#include <stdbool.h>

// What the games remember: best scores, best times, win counts and small
// settings such as the chosen level or sound switch. They are kept on the card
// beside the addon, in <card>/Addons/<id>/settings.ini, via common/store.
//
// A name is "snake", or "mines.easy" when a game keeps several; a value is a
// whole number (a time is in seconds). A value that was never set reads as 0.

// Points the score table at the addon's own folder (<addon_dir>/settings.ini).
void highscore_init(const char *addon_dir);

long highscore_get(const char *name);
long highscore_get_or(const char *name, long fallback);

// Stores `value` unconditionally.
void highscore_set(const char *name, long value);

// Keeps `value` when it beats what is stored: bigger is better, or smaller when
// `lower_is_better` (a time: the best of 0 means none yet). Says whether it did.
bool highscore_submit(const char *name, long value, bool lower_is_better);

#endif /* GUI_HIGHSCORE_H */
