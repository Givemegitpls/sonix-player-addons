# SoundCloud addon provenance

This addon is a port of the SoundCloud streaming feature from
**CookieCaptainD/sonix-player**, branch **`feat/soundcloud-17`**, at feature
commit **`7010f05cc`** and tip commit **`30ad720185`**
(ref `refs/forks/CookieCaptainD__sonix-player/feat/soundcloud-17`).

The upstream project and this addons repository are distributed under the
**GNU General Public License, version 3** (`LICENSE` at the repository root).
The code taken from that fork is therefore GPL-3.0 as well, and this directory
records what was taken and what changed for the addon arrangement.

## Imported files

These files keep their source paths under `src/` and their upstream
provenance header:

| path | upstream path |
|---|---|
| `src/system/streaming/soundcloud.{c,h}` | `sonix-player/src/system/streaming/soundcloud.{c,h}` |
| `src/system/streaming/soundcloudcache.{c,h}` | `sonix-player/src/system/streaming/soundcloudcache.{c,h}` |
| `src/system/streaming/soundcloudsync.{c,h}` | `sonix-player/src/system/streaming/soundcloudsync.{c,h}` |
| `src/gui/streaming/soundcloudpage.{c,h}` | `sonix-player/src/gui/streaming/soundcloudpage.{c,h}` |

Assets:

- `icon.png` is upstream's `sonix-player/assets/icons/soundcloud.png`
  (140x140 RGBA tile).
- `assets/soundcloud-badge.png` is upstream's
  `sonix-player/assets/icons/soundcloud-badge.png` (512x512 RGBA source).
- `src/gui/shell/soundcloudbadge.c` is the 52x52 `icon_soundcloud_badge`
  descriptor generated in upstream's `sonix-player/src/gui/shell/icons.c`,
  renamed to `soundcloud_badge` so the addon carries its own badge rather than
  adding to the player's icon table.
- The SoundCloud mark in the tile/badge is from the Simple Icons
  `soundcloud` path, as upstream's SVG comments state.

The addon adds its own files around those:

- `addon.json`, `addon.mk`, `addon.c` — manifest, include flags and the
  `sonix_addon_entry` / `sonix_addon_stop_entry` / `sonix_addon_service_entry`
  entry points.
- `settings.ini` — template for the user's SoundCloud application pair and
  endpoints (`client_id`, `client_secret`, `redirect_uri`, `base_url`,
  `auth_url`).
- `src/system/streaming/soundcloudservice.{c,h}` — `sonix_addon_service_t`
  table (cache ownership, favourites, playlists, downloaded/network state,
  quit/wipe hooks and badge) modelled on `qobuz/` and `tidal/`.
- `src/system/streaming/soundcloudworkers.h` — bounded worker wait used by
  `stop()`, modelled on `tidal/src/system/streaming/tidalworkers.h`.

## Adaptations from the fork

- The fork read its application credentials from the player's sealed
  `streamkeys_soundcloud_*` and its `[soundcloud]` `device_config.ini` section.
  The addon reads `<card>/Addons/soundcloud/settings.ini` with `common/store`
  and writes nothing to the player's configuration.
- The session moved from `soundcloud_session.ini` beside `device_config.ini` to
  `<card>/Addons/soundcloud/session.ini`, written with the same tmp-then-rename
  step (plus flush/fsync) as Tidal's own session writer because OAuth tokens do
  not fit the store's 256-byte value limit.
- The cache moved from `<card>/.local/soundcloud-cache/` to
  `<card>/Addons/soundcloud/cache/`, with a one-shot `addon_migrate_path()`
  move in `addon.c`. Track writes are paced with `common/cardpace.h` at
  1 MB/s; the OAuth header for the first hop comes from the API host only via
  `http_stream_open(st, url, opts)`.
- `soundcloudcache_stop()`, `soundcloudsync_stop()` and the page's worker stop
  are wired into the addon's `stop()` hook: the download is abandoned/woken
  through `streamturn` and the count is waited for with a bound, all timers
  and player registrations are withdrawn, and per-run state is reset.
- The cache writes `<file>.tags` (title and artist) and `<stem>.jpg` (cover)
  beside a track after its audio download has started: audio always comes
  first. Tags are a local write; the cover is fetched on a serialised
  background thread, so cover failures and slow cover servers never delay
  playback. The cache's existing streamturn serialisation still limits audio to
  one download at a time.
- `tr()` translation keys in the fork's language files do not exist in this
  player's language tree; addon strings are English literals.
- All page pixel sizes and offsets go through `SC()` (the fork's built-in page
  used the authored 480x720 numbers directly).
- The service table implements the SoundCloud favourites star and playlist
  list. SoundCloud's public API in this upstream has no album pages and no
  playlist add/create calls, so `album_id`, `open_album`, `playlist_add` and
  `playlist_create_with` are left unset/false.

## Player change

The addon needs `http_stream_open()` with `http_stream_opts_t.extra_headers` applied to the first request only
and the larger request buffer from the same upstream commit (`7010f05cc`).
That single backport lives in:

- `sonix-player/sonix-player/src/system/net/http.h`
- `sonix-player/sonix-player/src/system/net/http.c`

Each changed hunk is marked with a comment naming that commit, and no other
player file was changed by this addon.
