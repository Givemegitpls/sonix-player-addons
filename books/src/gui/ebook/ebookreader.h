// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// adapted for the books addon in this repository (addon paths/store, helper binary).
#ifndef EBOOKREADER_H
#define EBOOKREADER_H

#include <stdint.h>
#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

extern lv_obj_t *ebookreader_screen;

void ebookreader_init(gui_config_t *cfg);
void ebookreader_stop(void);

// Opens `path` and shows it at wherever it was left off. The book stays open
// for as long as this screen is up and is closed -- arenas, ZIP and fonts --
// the moment it is left.
void ebookreader_open(const char *path);

// The same, but landing at a place somebody named instead of where the reading
// was left: what the bookmarks page opens a book with.
void ebookreader_open_at(const char *path, uint32_t spine, uint32_t block, uint32_t offset);

// UI thread only. Consumes transport keys while a book is on screen.
bool ebookreader_key(gui_key_t key);

#endif /* EBOOKREADER_H */
