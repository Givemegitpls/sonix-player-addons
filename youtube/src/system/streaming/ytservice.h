// Source: original for the youtube addon, modelled on
// addons/youtubemusic/src/system/streaming/ytmservice.{h,c} and
// addons/subsonic/src/system/streaming/subsonicservice.{h,c} (GPL-3.0).
#ifndef YTSERVICE_H
#define YTSERVICE_H

#include <stdbool.h>
#include <stddef.h>

#include "src/addon/addon_service.h"

// YouTube as a streaming service addon: the player asks about the cache files
// this addon creates (track id, ownership, downloading/network wanted, exit
// clear and factory-reset wipe). There is no account, favourites or playlist
// mirror, so every account hook is NULL.
//
// The table is exported via sonix_addon_service_entry() as soon as the library
// is open, before init(); every function survives the cache not being set yet.
const sonix_addon_service_t *ytservice_table(void);
void ytservice_clear_gui(void);

#endif /* YTSERVICE_H */
