// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon: ported to the addon API and common/store settings.
#ifndef GAME_RIBBONDROP_H
#define GAME_RIBBONDROP_H

#include <stdbool.h>
#include "src/gui/shell/gui.h"
#include "arcade_compat.h"

void game_ribbondrop_open(gui_config_t *cfg);
bool game_ribbondrop_has_saved(void);

void game_ribbondrop_shutdown(void);

#endif
