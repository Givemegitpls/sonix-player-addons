// Source: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17; adapted for tetris: addon entry/stop, plain English strings without tr(), SC() layout scaling, card settings via common/store, timer/worker cleanup.
#ifndef GUI_TETRIS_H
#define GUI_TETRIS_H

#include "src/gui/games/gamekit.h"
#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// Tetris: falling pieces, the kind that fill a line and clear it. Drag sideways
// to move the piece, down to speed it up, tap to turn it, flick down to drop it.
// Every touch locks to one axis; a slow drag cannot mix sideways and down. The
// pieces come out of a shuffled bag, a ghost shows where the piece will land,
// and the game speeds up every ten lines. The best score is kept on the card
// (highscore.h).
extern lv_obj_t *tetris_screen;
extern const gk_def_t tetris_def;

void tetris_init(gui_config_t *cfg);
void tetris_stop(void);

#endif /* GUI_TETRIS_H */
