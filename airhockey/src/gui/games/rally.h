// Source: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17; adapted for airhockey: addon entry/stop, plain English strings without tr(), SC() layout scaling, card settings via common/store, timer/worker cleanup.
#ifndef GUI_RALLY_H
#define GUI_RALLY_H

#include "src/gui/games/gamekit.h"
#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// Air Hockey: a ball and two paddles. Slide a finger sideways to move yours, at the
// bottom; the other one belongs to the player's opponent, which gets quicker with every
// goal. A point for each return, five for a goal, three lives. The best score is kept
// on the card (highscore.h).
extern lv_obj_t *airhockey_screen;
extern const gk_def_t airhockey_def;

void airhockey_init(gui_config_t *cfg);
void airhockey_stop(void);

#endif /* GUI_RALLY_H */
