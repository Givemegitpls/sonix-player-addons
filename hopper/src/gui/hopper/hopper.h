#ifndef GUI_HOPPER_H
#define GUI_HOPPER_H

#include "src/gui/shell/gui.h"
#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

// Hopper, from the More page: a round creature bounces by itself from ledge to
// ledge, up and up; holding the left or the right half of the screen steers
// it, and going off one side brings it back on the other. A fall past the
// bottom of the screen ends the game.
//
// The picture is made by the game itself -- the creature, the ledges, clouds
// low down and stars high up over a sky that darkens with the height -- so
// there is no artwork to load. Its sounds (gamesound.h) are heard when no music
// is playing; with music on it is silent and leaves the music alone. The best
// score is kept in the config, [hopper] best.

extern lv_obj_t *hopper_screen;

void hopper_init(const sonix_addon_host_t *host);

// Deletes the tick timer and writes the best score; called from the addon's
// stop() after the shell has taken the screen off the display.
void hopper_page_stop(void);

#endif /* GUI_HOPPER_H */
