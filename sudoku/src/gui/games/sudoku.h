// Source: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17; adapted for sudoku: addon entry/stop, plain English strings without tr(), SC() layout scaling, card settings via common/store, timer/worker cleanup.
#ifndef GUI_SUDOKU_H
#define GUI_SUDOKU_H

#include "src/gui/games/gamekit.h"
#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// Sudoku: every row, column and 3x3 box holds the digits 1 to 9 once. Each puzzle is made
// when it is asked for and has exactly one answer. Tap a square and then a digit
// (NOTES switches to pencil marks, HINT fills the square for 30 seconds on the clock),
// three levels, and the best time of each is kept on the card (highscore.h).
extern lv_obj_t *sudoku_screen;
extern const gk_def_t sudoku_def;

void sudoku_init(gui_config_t *cfg);
void sudoku_stop(void);

#endif /* GUI_SUDOKU_H */
