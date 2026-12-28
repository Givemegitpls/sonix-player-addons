// Source: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17; adapted for arcanoid: addon entry/stop, plain English strings without tr(), SC() layout scaling, card settings via common/store, timer/worker cleanup.
#ifndef GUI_ARCANOID_H
#define GUI_ARCANOID_H

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

// Arcanoid (renamed from Breakout): slide a finger along the screen to move the
// paddle, tap to serve the ball, break every brick. The ball speeds up a little
// with every cleared wall and with the higher bricks; three lives. The best
// score is kept in the card's settings.ini, [arcanoid] best.
//
// Drawn into a canvas (games/gamecanvas.h) and stepped by time, not by frame, so a
// late tick does not slow the ball down. Only the small areas around the ball and
// the paddle are repainted, sixty times a second.
extern lv_obj_t *arcanoid_screen;

void arcanoid_init(gui_config_t *cfg);
void arcanoid_stop(void);

#endif /* GUI_ARCANOID_H */
