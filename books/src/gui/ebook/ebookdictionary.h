// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// adapted for the books addon in this repository (addon paths/store, helper binary).
#ifndef EBOOKDICTIONARY_H
#define EBOOKDICTIONARY_H

#include "src/gui/shell/gui.h"

void ebookdictionary_init(gui_config_t *cfg, lv_obj_t *reader);
void ebookdictionary_stop(void);
void ebookdictionary_open(void);
bool ebookdictionary_key(gui_key_t key);
void ebookdictionary_abort(void);

#endif
