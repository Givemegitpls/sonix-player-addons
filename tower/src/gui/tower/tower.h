#ifndef GUI_TOWER_H
#define GUI_TOWER_H

#include "src/gui/shell/gui.h"
#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

// Tower, from the More page: a block crosses the screen above a tower and a tap
// drops it. What lands on the tower stays, what hangs over the edge is cut off
// and falls, so the blocks get narrower until one misses altogether.
//
// The picture is made by the game itself -- a sky that turns from day to night
// as the tower grows, hills, clouds, floors with lit windows -- so there is no
// artwork to load. Its sounds (gamesound.h) are heard when no music is playing;
// with music on it is silent and leaves the music alone. The best score is
// kept in the config, [tower] best.

extern lv_obj_t *tower_screen;

void tower_init(const sonix_addon_host_t *host);

// Deletes the tick timer, frees the sky buffer and writes the best score;
// called from the addon's stop() after the shell has taken the screen off.
void tower_page_stop(void);

#endif /* GUI_TOWER_H */
