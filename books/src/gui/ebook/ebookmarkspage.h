// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// adapted for the books addon in this repository (addon paths/store, helper binary).
#ifndef EBOOKMARKSPAGE_H
#define EBOOKMARKSPAGE_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

extern lv_obj_t *ebookmarkspage_screen;
extern lv_obj_t *ebookmarkbookpage_screen;

void ebookmarkspage_init(gui_config_t *cfg);

// Reads Ebook and its subfolders again and shows the books that have bookmarks. What
// the corner button on the shelf calls.
void ebookmarkspage_open(void);

#endif /* EBOOKMARKSPAGE_H */
