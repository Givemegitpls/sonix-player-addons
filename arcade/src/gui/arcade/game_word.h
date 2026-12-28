// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon: ported to the addon API and common/store settings.
#ifndef GAME_WORD_H
#define GAME_WORD_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"
#include "arcade_compat.h"

bool game_word_has_saved(void);
void game_word_open(gui_config_t *cfg);
void game_word_hub_status(int *puzzle_num_out, int *streak_out, bool *solved_today_out, int *in_progress_row_out);

void game_word_shutdown(void);

#endif
