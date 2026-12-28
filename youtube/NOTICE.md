# YouTube addon — provenance and licence

This addon (`youtube/`) implements a direct InnerTube client in C for regular
YouTube (youtube.com) for the Sonix Player addon API 2. It is GPL-3.0, the same
licence as the rest of this repository (`LICENSE`).

## Reference sources inspected

- **NewPipeExtractor** — `libre-tube/NewPipeExtractor`, commit
  `894ae973d29b7c26502c72834bad636a72e345ca` (2026-09-22), GPL-3.0. Used as the
  reference for the InnerTube request contexts, client versions and user
  agents, the WEB search/browse shapes, channel tab parameters, playlist
  browse parameters, the metadata player request fields, and the no-poToken
  client choices. No Java code runs on the device and no Java library is
  linked or shipped.
- **LibreTube** — commit `4d53e4fe0e572314e1480074b67a32bc46177c7f`
  (2026-12-26), GPL-3.0. Inspected for `NewPipeDownloaderImpl` (browser
  `User-Agent`, headers) and `PoTokenGenerator` / `PoTokenWebView` /
  `po_token.html` (the on-device BotGuard JavaScript/WebView path). This addon
  has no JavaScript engine or WebView and therefore does **not** generate
  poTokens; that limitation is documented in `README.txt`.
- **YouTube Music addon in this tree** — `youtubemusic/`, itself ported from
  `trianayulianto/sonix-ap80`, branch `main`, commit
  `be54bfd15e356512c387aefed83d00f074f52f0a` (same blobs in
  `Fos4ity__sonix-ap80` `ap80` `36ab20d700`), GPL-3.0. Its JSON token walker,
  worker/prefetch/queue plumbing, settings store pattern, cache pacing,
  listart handling, `mp4adts` and `webmogg` remuxers were adapted.

## Files and origin

| file | origin |
|---|---|
| `addon.c`, `addon.mk`, `addon.json`, `settings.ini` | original for this addon, shaped after `youtubemusic/addon.c` and service addons |
| `src/system/streaming/yt.h`, `yt.c` | original InnerTube C client; contexts/parameters from NewPipeExtractor 894ae97, walker style adapted from `youtubemusic/src/system/streaming/ytm.{h,c}` |
| `src/system/streaming/ytcache.h`, `ytcache.c` | adapted from `youtubemusic/src/system/streaming/ytmcache.{h,c}` (sonix-ap80 be54bfd1), with DASH/FLAC removed, file-only Range download, common/cardpace and http_stream_wake kept |
| `src/system/streaming/ytconf.h`, `ytconf.c` | modeled on `youtubemusic/src/system/streaming/ytmconf.{h,c}`; uses `common/store` |
| `src/system/streaming/ytservice.h`, `ytservice.c` | modeled on `youtubemusic/src/system/streaming/ytmservice.{h,c}` and `subsonicservice`; anonymous cache-only service table |
| `src/system/streaming/ytthreads.h` | adapted from `youtubemusic/src/system/streaming/ytmthreads.h` (itself from `qobuzthreads.h`), renamed YT |
| `src/system/library/mp4adts.{c,h}`, `webmogg.{c,h}` | copied via `youtubemusic/` from `trianayulianto/sonix-ap80` be54bfd1 (GPL-3.0); headers updated |
| `src/system/streaming/ythistory.{h,c}` | original for this addon: persistent Recently played + Search history in `<addon>/history.dat` (percent-encoded fields, max 20 per list, dedupe, atomic tmp+rename, corrupt/truncated line tolerance); pure C |
| `src/gui/streaming/ytpage.h`, `ytpage.c` | adapted from `youtubemusic/src/gui/streaming/ytmpage.{h,c}` (sonix-ap80 be54bfd1), cut down to regular YouTube and extended with video details, Recently played / Search history screens and toggled playback history recording |
| `tools/` | host-side parser/request tests (`test_yt.c`) and history store tests (`test_history.c`); not compiled into the addon |

## Adaptations for the addon API 2

- **Manifest**: `"api": 2`, title `"YouTube"`, `"titles": {"Russian": "YouTube"}`,
  section `streaming`, version `0.1.0`, `"unload": "leave"`, `"service": true`,
  `owns_paths` / `cache_path` for `Addons/youtube/cache/`. `icon.png` is
  referenced but not created here (the packager supplies it).
- **Lifecycle**: exports `sonix_addon_entry()`, `sonix_addon_stop_entry()` and
  `sonix_addon_service_entry()`. `stop()` stops the worker/prefetch threads and
  download thread (bounded wait; `http_stream_wake()` cancels the media read),
  deletes timers, unregisters the `device_state` prepare callback and theme
  hooks, closes popover/confirm, drops listrow/art state, deletes the addon's
  screens, calls `yt_proxy_clear()` and clears visitor state. If a thread is
  still inside the library it returns false so the shell keeps the mapping.
  Note: the player never unloads a `"service": true` addon on leaving its page
  even with `"unload": "leave"`; the library stays loaded until the card leaves
  or its files change.
- **Settings**: `<card>/Addons/youtube/settings.ini` through `common/store`
  (`quality`, `hl`, `gl`, `player_clients`). No keys, tokens or account secrets
  exist in the addon or are logged. There is no per-addon proxy setting; an old
  `proxy` line is ignored.
- **Proxy**: global player policy only — the active proxy slot (set by any
  proxy addon, e.g. a VPN client) is used when active, direct otherwise. This
  addon never installs or clears the player's proxy slot; `yt_proxy_apply()`
  just logs whether a proxy is active (see `README.txt`).
- **InnerTube client**: catalogue search/browse uses `www.youtube.com/youtubei/v1/`
  with the `WEB` client (`2.20260120.01.00`). Video playback asks the mobile
  player clients in `settings.ini` at `youtubei.googleapis.com/youtubei/v1/player`
  for `streamingData.adaptiveFormats` and selects Opus (itag 251, WebM) or AAC
  (itag 140, fMP4) audio-only streams with direct URLs. `signatureCipher` is
  parsed for a direct `url` with no `s`; obfuscated `s` is refused because there
  is no JavaScript deobfuscator. A URL carrying the `n` throttling parameter is
  avoided when a non-`n` candidate exists; if none does it is used and logged.
  No poToken is generated; bot-check refusals map to the message
  `YouTube refused playback (bot check)`.
- **Cache/playback**: audio is downloaded into
  `<card>/Addons/youtube/cache/<hash>.<opus|aac|m4a>` with `common/cardpace`
  pacing (1 MB/s), `growfile` announce/progress/finish and `streamturn`
  serialisation, remuxed on arrival by `webmogg`/`mp4adts`, and queued through
  `device_state_play_list()` with the prefetch watchdog used by the source
  page. Regular YouTube googlevideo endpoints refuse un-ranged GETs and
  open-ended ranges. The normal path now downloads with bounded 256 KB closed
  Range GETs from the start (`YT_RANGE_FIRST`, `YT_RANGE_CHUNK`), using
  `http_request()` so the real HTTP status/short error body is visible; this
  avoids a throttled/cut full-range response (measured 2-3 KB/s full-range vs
  ~76 KB/s Range chunks on one URL). A 403/429 on a chunk reports the status so
  the page can request a fresh player client. The earlier full-range path
  (`Range: bytes=0-(length-1)` + tail probe + fallback) is kept behind
  `YT_RANGE_FIRST=0`.
  `ytcache` drops clean page cache (`1` to `/proc/sys/vm/drop_caches`, logged
  `ytcache: page cache dropped`) and starts `ytcache_start()` first; only after
  the audio download/prebuffer is running does it write tags, and the cover is
  fetched after playback starts (or after a prefetch audio download starts), so
  cover/meta never delay the music. For Opus, `start_file()` pumps until a 128 KB prebuffer (`YTCACHE_PREBUFFER_
  BYTES`) and returns the path while the download thread continues; the
  player's Opus decoder reads the growing file through `growfile` and takes
  the duration from the sidecar `duration=` line. AAC has no growing reader in
  the player and is downloaded in full before returning. On failure
  `ytcache_start()` returns false before the page records history or opens the
  player. `yt_video_stream_excluding()` / `ytpage.c`'s `stream_and_cache()`
  then requests a fresh player response excluding the last-used client and
  retries (two rounds over the configured client list), so a 403/429 on media
  moves to the next client instead of failing the tap. The cache ceiling is
  512 MB with one-track-at-a-time least-recently-used pruning and no automatic
  whole-cache sweep.
- **UI**: main page (Search, Recently played, Search history, Home, Trending,
  Settings), search with three filters (Videos, Channels, Playlists), one
  reused list screen with back history and continuation loading, a video
  details screen (title, channel, duration, views, description, thumbnail via
  listrow/listart), two history screens (scrollable rows with title/second
  line, thumbnails via listrow for played entries, empty-state text, trash
  corner button Clear) and a settings page (quality pills, proxy display).
  Search history tap fills the Search field and executes immediately.
  Recently played tap bumps to top and opens Details; Details Play uses a
  one-video history playback job. Playback start records the selected track
  after a successful full download and queue start; the 1 s queue watchdog
  records auto-advance/prev/next into another queued YouTube cache path once
  (snapshot of the visible history screen protects row taps from reordering).
  Layout sizes go through `SC()`.
- **No copied assets**: no YouTube, Piped or LibreTube artwork is included;
  generic UI icons come from the player's exported icon set.

## Live verification notes (2026-12-27)

Through the host proxy `127.0.0.1:2080` using the player's own HTTP/TLS stack
(binary named as a tunnelled process; Chromium confirmed the same endpoints):

- WEB search videos/channels/playlists, channel video tab, playlist browse,
  continuation page 2 and WEB video metadata (title, channel, duration, views,
  description, thumbnail) answered 200 and parsed correctly. Search
  continuation was verified live with the C client: the selected main list
  token (not a longer header filter-chip token) fetched the next page of
  videos; the unit test embeds such a decoy chip token.
- `FEwhat_to_watch` answered only a `feedNudgeRenderer` ("Your YouTube history
  is off"); `FEtrending` answered HTTP 400 "Request contains an invalid
  argument" for the tested exit, including with NewPipeExtractor's parameters
  and the current WEB client version. Both endpoints are implemented and the
  page surfaces the answer.
- Mobile player clients `visionos` 1.03, `visionos_102`, `ios`, `android_vr_old`
  and `android_vr` 1.64.34 returned playability `OK` with direct audio URLs for
  itag 251 (Opus/WebM) and itag 140 (AAC/fMP4), with no `n`, `pot` or
  `signatureCipher` in the URLs. With the player HTTP stack, the `visionos`
  URL served the complete 3,433,755-byte itag 251 file and 3,449,447-byte itag
  140 file with a closed `Range: bytes=0-(length-1)` (206); the downloaded
  WebM converted to a 3,385,714-byte Ogg Opus file (216 `OggS` pages) and the
  fMP4 converted to a 3,473,671-byte ADTS AAC stream (9,177 frames) on the
  host. `android_vr` 1.64.34 is kept last: its itag 251 URL answered 403 for
  byte ranges beyond 786,432 in two probes (its itag 140 URL beyond about
  1 MB in one probe), which is why the default client order starts with
  `visionos`.
- Through the device's WireGuard SOCKS5 exit (forwarded to the host on
  `127.0.0.1:11080`; exit IP observed `89.34.219.106`), the first `visionos`
  player URL for video `uOKMbXQGNz0` answered closed full-range
  `Range: bytes=0-2549182` with HTTP 403, empty body, text/plain,
  Content-Length 0; `bytes=0-1023`, `0-524287` and a small `1024-2047` range
  answered 206 audio/webm, while 1 MB ranges and offsets >= 1 MB answered 403.
  The URL carries `ip=89.34.219.106`, so it is bound to that WG exit and was
  tested only through the device proxy. User-Agent (visionos/browser/none) and
  `socks5://` vs `socks5h://` made no difference for the successful small
  ranges. A later `visionos` URL from the same video through the same WG proxy
  answered 206 for the complete 2,549,183 bytes range and the player HTTP stack
  opened it (206) and read bytes; so the refusal is per-URL/googlevideo backend
  rather than an IP ban or request shape. The bounded-Range fallback and
  next-client retry were added for this; a host integration test against a
  local server mimicking 403-on-full/small-range-206 recovered the full
  3,433,755-byte WebM into the 3,385,714-byte Ogg Opus with bounded ranged
  GETs and paced writes, while a tail-403 URL failed immediately with status
  403 and `YouTube refused playback (bot check)`.
- Device field report: every Opus track showed ~18 s and stopped there while
  the cache completed correctly. Root cause was `ytcache_start()` returning
  after the 256 KB prebuffer: the player's Opus decoder opened the growing Ogg
  file with `op_open_file()`/`op_pcm_total()` and used its current EOF as the
  duration (the complete cached file decoded to 162.88 s). Fixed in the player
  by opening a growing Ogg Opus through `op_open_callbacks()` over `growfile`
  (non-seekable; duration from sidecar `.tags`), so radio-like playback while
  downloading works for long videos too; AAC remains full-download. Host
  `growtest`: a file written in 32 KB pieces decoded all 10,226,568 frames
  (213.05 s) through `opusdec_open(filepath, growfile_open(...))`.
- `signatureCipher` with an obfuscated `s` is refused (no JavaScript engine);
  an `n`-throttled URL is avoided when another candidate exists and otherwise
  used with a warning; a bot/sign-in refusal or HTTP 403 from the player
  endpoint is reported as `YouTube refused playback (bot check)`.
