// Source: original for the youtubemusic addon, following the layout of
// addons/qobuz/src/system/streaming/qobuzconf.{h,c}; GPL-3.0.
#ifndef YTMCONF_H
#define YTMCONF_H

#include <stdbool.h>
#include <stddef.h>

// YouTube Music's own settings and OAuth session, in files next to the addon:
//
//     <card>/Addons/youtubemusic/settings.ini   through common/store
//         client_id, client_secret   optional OAuth device-flow client
//         redirect_uri               optional, stored for completeness (the
//                                    device flow does not use a redirect)
//         quality                    0 = AAC 128, 1 = Opus 160
//         gl, hl                     catalogue country / language
//         player_clients             InnerTube player client order
//         web_remix_version, cover_size
//     <card>/Addons/youtubemusic/session.ini    own writer, mode 0600
//         access_token, refresh_token, expires_at, user
//
// Anonymous browsing and playback need none of these keys. The session is
// written with its own tmp-then-rename writer because tokens can exceed
// common/store's STORE_VALUE_MAX (256). Tokens are never logged.
void ytmconf_init(const char *dir, const char *sd_root);
void ytmconf_reload(void);

void ytmconf_get(const char *key, const char *fallback, char *out, size_t size);
int ytmconf_get_int(const char *key, int fallback);
void ytmconf_set(const char *key, const char *value);
void ytmconf_set_int(const char *key, int value);

void ytmconf_client_id(char *out, size_t size);
void ytmconf_client_secret(char *out, size_t size);
void ytmconf_redirect_uri(char *out, size_t size);

void ytmconf_session_load(char *access, size_t access_size, char *refresh, size_t refresh_size, long *expires_at,
						  char *user, size_t user_size);
bool ytmconf_session_save(const char *access, const char *refresh, long expires_at, const char *user);

#endif /* YTMCONF_H */
