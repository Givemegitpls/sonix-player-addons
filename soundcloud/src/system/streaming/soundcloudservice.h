// Source: CookieCaptainD/sonix-player, branch feat/soundcloud-17, commit 7010f05cc/30ad720185; adapted for soundcloud addon: the sonix_addon_service_entry table, modelled
// on the Qobuz/Tidal service addons.
#ifndef STREAM_SOUNDCLOUDSERVICE_H
#define STREAM_SOUNDCLOUDSERVICE_H

#include "src/addon/addon_service.h"

// SoundCloud, seen through the service registry.
//
// While the service is still part of the binary this adapter is all there is:
// the table is filled from soundcloudcache_*/soundcloudsync_*, so the rest of
// the player stops naming SoundCloud and starts asking the registry. When the
// service moves to the card, this file is the addon's
// sonix_addon_service_entry and the player keeps the registry.
//
// The two interface objects -- the mark over the artwork and "show album" --
// arrive with the page (soundcloud_service_attach_gui), because this file must
// stay free of LVGL: the power manager and USB include it.

const sonix_addon_service_t *soundcloud_service_table(void);

// Called from soundcloudpage_init(): `badge` is an lv_image_dsc_t,
// `open_album` is NULL for SoundCloud (its public API has no album pages).
void soundcloud_service_attach_gui(const void *badge, void *(*open_album)(const char *album_id, const char *title));

#endif /* STREAM_SOUNDCLOUDSERVICE_H */
