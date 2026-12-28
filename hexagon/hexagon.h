#ifndef HEXAGON_H
#define HEXAGON_H

#include "src/addon/addon.h"

#include "lvgl/lvgl.h"

extern lv_obj_t *hexagon_screen;

void hexagon_init(const sonix_addon_host_t *host);
void hexagon_stop(void);

#endif /* HEXAGON_H */
