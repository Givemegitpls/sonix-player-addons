// Source: original for the youtube addon, modelled on
// addons/youtubemusic/src/system/streaming/ytmconf.{h,c} (which followed
// addons/qobuz/src/system/streaming/qobuzconf.{h,c}). GPL-3.0.
#ifndef YTCONF_H
#define YTCONF_H

#include <stdbool.h>
#include <stddef.h>

// The addon's own settings, in <card>/Addons/youtube/settings.ini through
// common/store. No account, key or secret is used by this addon.
//
//     quality           2 = Opus 70, 1 = Opus 160, 0 = AAC 128
//     hl, gl            InnerTube UI language / country
//     player_clients    comma-separated mobile clients tried for playback
//
// There is no per-addon proxy setting: all player/addon HTTP(S) requests use
// the player's active proxy (whichever proxy addon set it) when one is set,
// and go direct when none is active.

void ytconf_init(const char *dir, const char *sd_root);
void ytconf_reload(void);

void ytconf_get(const char *key, const char *fallback, char *out, size_t size);
int ytconf_get_int(const char *key, int fallback);
void ytconf_set(const char *key, const char *value);
void ytconf_set_int(const char *key, int value);

#endif /* YTCONF_H */
