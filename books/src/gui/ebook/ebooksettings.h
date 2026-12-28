// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// adapted for the books addon in this repository (addon paths/store, helper binary).
#ifndef EBOOKSETTINGS_H
#define EBOOKSETTINGS_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

extern lv_obj_t *ebooksettings_screen;

void ebooksettings_init(gui_config_t *cfg);
void ebooksettings_stop(void);

#endif /* EBOOKSETTINGS_H */
