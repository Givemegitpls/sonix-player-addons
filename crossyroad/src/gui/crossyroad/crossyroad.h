// Source: davidcharles283-collab/sonix-player, branch feat/crossy-road, commit ac3486cbdb9d590f72ff0c5eb2afb78ffb582430; adapted for crossyroad: addon entry/stop, plain English strings without tr(), card settings via common/store, audio_external_* sound path, timer/sound cleanup.
#ifndef GUI_CROSSYROAD_H
#define GUI_CROSSYROAD_H

#include "src/gui/shell/gui.h"
#include "lvgl/lvgl.h"

// Crossy Road, from the More page. A port of the SonixOS web prototype: hop
// forwards with a tap, sideways and back with a swipe, over grass, roads and
// rivers that never end.
//
// Everything is drawn in code, so there are no files to load. The best score
// and the chosen character are kept in the config, [crossyroad] best and
// [crossyroad] character, and whether the game plays its own sounds -- stopping
// the music -- in [crossyroad] sound.

extern lv_obj_t *crossyroad_screen;

void crossyroad_init(gui_config_t *cfg, const char *addon_dir);

// The library is being unmapped: joins the sound mixer, deletes the tick timer
// (forgetting it with the power manager), drops the pointers into the screen.
void crossyroad_stop(void);

// Opens the game on its start screen.
void crossyroad_open(void);

#endif /* GUI_CROSSYROAD_H */
