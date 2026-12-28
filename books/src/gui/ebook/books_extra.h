// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// small UI helpers added by this addon (heading + two newer tr keys).
#ifndef BOOKS_EXTRA_H
#define BOOKS_EXTRA_H

#include "lvgl/lvgl.h"
#include "src/gui/shell/scale.h"

// A section heading for the pages imported from lilblock1/Sonix-Books.
// The player version this addon was built from no longer carries
// settingsrow_heading; the layout is the same small dimmed bold label.
lv_obj_t *settingsrow_heading(lv_obj_t *parent, const char *title);
const char *books_text(const char *key);

#endif
