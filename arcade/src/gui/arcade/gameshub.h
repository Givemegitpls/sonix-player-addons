// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon: ported to the addon API and common/store settings.
#ifndef GUI_GAMESHUB_H
#define GUI_GAMESHUB_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"
#include "arcade_compat.h"

// The Arcade hub page: Ribbon Arcade titles under one dedicated roof.
// The direct links to Flappy Bird and Gearboy are omitted in the addon port.

extern lv_obj_t *games_screen;

void gameshub_init(gui_config_t *cfg);
void gameshub_shutdown(void);

#endif // GUI_GAMESHUB_H
