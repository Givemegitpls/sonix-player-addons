# YouTube Music addon — provenance and licence

This addon is a port of the YouTube Music implementation in
**trianayulianto/sonix-ap80**, branch **main**, commit
`be54bfd15e356512c387aefed83d00f074f52f0a` (GPL-3.0). The same blobs exist in
the local upstream cache under `refs/forks/Fos4ity__sonix-ap80/ap80` at
`36ab20d700d4c28e98c21066047803b8b1cad206`. The source is used under the GNU
General Public License v3.0 (see the repository's `LICENSE`).

## Copied files

The following files were copied from the fork and adapted as described below.
Every file carries a `Source:` header naming the repository, branch and commit.

| file | source |
|---|---|
| `src/system/streaming/ytm.c`, `ytm.h` | `sonix-player/src/system/streaming/ytm.{c,h}` |
| `src/system/streaming/ytmcache.c`, `ytmcache.h` | `sonix-player/src/system/streaming/ytmcache.{c,h}` |
| `src/system/streaming/ytmsync.c`, `ytmsync.h` | `sonix-player/src/system/streaming/ytmsync.{c,h}` |
| `src/gui/streaming/ytmpage.c`, `ytmpage.h` | `sonix-player/src/gui/streaming/ytmpage.{c,h}` |
| `src/system/library/mp4adts.c`, `mp4adts.h` | `sonix-player/src/system/library/mp4adts.{c,h}` |
| `src/system/library/webmogg.c`, `webmogg.h` | `sonix-player/src/system/library/webmogg.{c,h}` |
| `src/system/library/mp4flac.c`, `mp4flac.h` | `sonix-player/src/system/library/mp4flac.{c,h}` |

The three `library/` pairs are copied into the addon because the player binary
does not export `mp4adts_*`/`webmogg_*` (only `mp4flac_*` is exported); they are
still needed to remux the fragmented MP4/WebM audio YouTube Music returns into
ADTS AAC / Ogg Opus files the player decodes.

## Addon-local files

`addon.c`, `addon.mk`, `addon.json`, `README.txt`, `NOTICE.md`,
`src/system/streaming/ytmconf.{c,h}`, `src/system/streaming/ytmi18n.{c,h}`,
`src/system/streaming/ytmthreads.h`, `src/system/streaming/ytmservice.{c,h}`
are original to this port (GPL-3.0, shaped after the existing `qobuz` and
`subsonic` addons' configuration/thread/service helpers).

## Adaptations for the addon API (API 2)

- **Lifecycle**: `addon.c` exports `sonix_addon_entry()` and
  `sonix_addon_stop_entry()`; the manifest has `"unload": "leave"`. The page
  registers all five screens with `sonix_addon_own_screen()`, deletes its timers
  (`queue_watch_timer`, `art_timer`, `art_drop_timer`, login timer) with
  `power_forget_timer()` where registered with power, removes the
  `device_state` prepare callback and theme refresh hooks, abandons cache
  downloads (generation bump checked between bounded Range chunks; wakes the
  fallback full-range stream with `http_stream_wake()`), and waits bounded time
  (2 s) for the two page workers, the sync worker and the download thread.
  `stop()` returns false if a thread is still inside a non-cancellable HTTP
  request (including an in-flight Range chunk); the shell then keeps the
  mapping.
- **Settings/session**: `ytm.c` no longer uses the player's `config_*` or
  `streamkeys_*`. `<addon>/settings.ini` is read/written through `common/store`
  (`client_id`, `client_secret`, `redirect_uri`, `quality`, `gl`, `hl`,
  `cover_size`, `player_clients`, `web_remix_version`). OAuth tokens are written
  to `<addon>/session.ini` with a local tmp-then-rename writer and mode 0600
  because they exceed `STORE_VALUE_MAX`; tokens are never logged.
- **Service status**: `addon.json` declares `"service": true` plus
  `owns_paths`/`cache_path` for `Addons/youtubemusic/cache/`, and `addon.c`
  exports `sonix_addon_service_entry()` returning `ytmservice_table()`. The
  cache hooks map to `ytmcache_*`: `set_root` builds
  `<sd_root>/Addons/youtubemusic` and hands it to `ytmcache_set_root()` (which
  appends `/cache`, matching `init()`'s `host->dir`), `cache_dir`
  (`ytmcache_dir`), `owns_path` (`ytmcache_owns`), `track_id`
  (`ytmcache_track_id`, with sidecars/non-track extensions rejected),
  `downloading` (`ytmcache_downloading_id() != 0`), `network_wanted`
  (`ytmcache_network_wanted`), `clear_on_exit` (`ytmcache_clear_on_exit`) and
  `wipe` (`ytmcache_clear`). The account hooks map to `ytmsync_*`: favourites
  `fav_get`/`fav_refresh`/`fav_toggle` and playlists
  `playlists_known`/`playlists_refresh`/`playlists`/`playlist_add`/
  `playlist_create_with`, converting `ytm_playlist_t` to
  `sonix_addon_playlist_t`; `album_id` is `ytmcache_album_id`. Signed out or
  anonymous calls answer false/empty and invoke failure callbacks where one is
  passed. `badge` is NULL (no YouTube Music mark in the player's icon set);
  `open_album` is attached from `ytmpage_init()` and opens the existing album
  track-list screen, returning `ytm_list_screen`, and is cleared in `stop()`.
  The loader unregisters the table on unload, after `stop()`; `stop()` does not
  unregister it itself (no double-free).
- **Anonymous first**: browsing, search, lists, mixes and playback work with no
  keys or account. The optional OAuth device-code sign-in appears only when
  `client_id` and `client_secret` are present in `settings.ini`. The device flow
  does not use `redirect_uri`.
- **Cache**: `ytmcache.c` now writes to `<addon>/cache/` (created by
  `addon_cache_dir()` and declared in `addon.json` as `cache_path`/`owns_paths`)
  instead of `<card>/.local/ytm-cache`; the separate art folder is gone.
  `common/cardpace` paces writes after every remuxed/flushed audio write (1 MB/s)
  and logs the achieved rate. `ytmcache_stop()` was added.
- **Range-first media download**: `ytmcache.c` downloads file streams with
  bounded 256 KB closed Range GETs from the start (`YTM_RANGE_FIRST=1`,
  `YTM_RANGE_CHUNK`), using `http_request()` with
  `Range: bytes=start-end` and the client `User-Agent` header so the real HTTP
  status and short error body are logged. This addresses googlevideo
  throttling/cutting a long full-range response (measured 2-3 KB/s full-range
  versus ~76 KB/s on the same URL's Range chunks) and lets the first chunk
  cover the prebuffer. A 403/429 on a chunk sets `ytmcache_last_http_status()`
  and `ytm_track_stream_excluding()` lets the page's `stream_and_cache()` ask
  the next configured player client for a fresh URL (two rounds over the list,
  then `YouTube refused playback (bot check)`). Cancellation is checked between
  bounded chunks (and `stop()` waits bounded time for an in-flight one). The
  earlier full-range path (`http_stream_open()`, tail probe and mid-stream
  fallback to Range GETs, with `http_stream_wake()`) is kept behind
  `YTM_RANGE_FIRST=0`. DASH segment downloads are unchanged. Logs identify the
  track, range, HTTP status and response body snippet or network error.
- **Page/UI**: screens use `own_screen()`/`sonix_addon_own_screen()`;
  `ytmpage_service_open_album` is attached with `ytmservice_attach_open_album()`
  in `ytmpage_init()` for the player's "Show album"; layout
  literals are wrapped through `SC()` (plus the `#define`d `ROW_THUMB`,
  `LOGIN_QR_SIZE`, `LOGIN_QR_QUIET`); `scrolltext_auto()` became the player's
  `scrolltext_apply()`; `qobuzart_*` was replaced by the player's shared
  `listart_*` cover loader; `playlist_replace_path()` (not exported by this
  player) was replaced by the page keeping its own queue path table and
  requeueing a corrected path with `device_state_play_list()`; `ytm_*` and
  addon-only strings are mapped to English in `ytmi18n.c` because the rootfs
  language files predate the addon.
- **Playback**: tracks are downloaded/remuxed to the addon cache and played as
  cached files through the player's normal file queue. No relay or helper binary
  is included or required. Audio starts first: `ytmcache_start()` begins the
  download/prebuffer immediately, and tags/cover are written only after the
  audio has started (the selected track's cover after playback begins). Opus
  plays from a growing Ogg file (`growfile`); AAC has no growing reader in the
  player, so it is downloaded in full before `ytmcache_start()` returns; DASH
  FLAC segments stream as the file grows. Covers use their own mutex, so at
  most one cover request runs at a time without delaying the started audio;
  queue rows only get local tag sidecars, never covers. `youtubemusic` is not
  shipped on the device card by policy; the addon is kept buildable and correct
  (`make ADDON_IDS=youtubemusic ... target host`, `check-abi`,
  `check-exports`).

## Security

No API keys, OAuth client credentials, tokens or other secrets are included.
The InnerTube interface used here needs no developer API key. Users may supply
their own optional OAuth client pair in `settings.ini`.

## Licence

GPL-3.0. The addon is distributed under the same licence as the source fork
and the Sonix addons repository (`LICENSE`).
