// Source: adapted for the youtube addon from
// addons/youtubemusic/src/gui/streaming/ytmpage.{h,c} (trianayulianto/sonix-ap80
// main be54bfd15e356512c387aefed83d00f074f52f0a, GPL-3.0): the addon lifecycle,
// worker/prefetch threads, listart/listrow covers, queue playback and SC()
// layout are kept; the page is cut down to regular YouTube (search videos,
// channels and playlists, home/trending, channel and playlist videos, video
// details, audio playback).
#ifndef YTPAGE_H
#define YTPAGE_H

#include <stdbool.h>

#include "src/gui/shell/gui.h"

#include "lvgl/lvgl.h"

void ytpage_init(gui_config_t *cfg, const char *addon_id, const char *addon_dir);
bool ytpage_stop(void);

extern lv_obj_t *yt_screen;

#endif /* YTPAGE_H */
