# Project notes — sonix-player-addons

## A download that writes the card at network speed stalls the whole player (2026-11-06)

Reproduced on the device with the Yandex addon, and it is not the addon's own
code that is at fault — it is the board's path to the card (`jzmmc`), which is
much slower than the card itself. Do not read the card as the culprit: the same
card through a good USB reader is several times faster, and the player's own
export is slower still (the owner's measurement, 2026-11-06).

Symptom, in the owner's words: "hangs after a few tracks, the interface first
and then the sound", and earlier "feels like a memory leak". It is neither: the
interface thread, the log writer and the playback thread all end up in `D`:

```
123 sonix_player  D  sleep_on_page    do_fsync → fat_file_fsync → filemap_write_and_wait_range
128 logwriter     D  sleep_on_buffer  do_fsync → fat_file_fsync
165 playback      D  sleep_on_page_killable  generic_file_aio_read → __lock_page_killable
2117 yandex download …               balance_dirty_pages_ratelimited
```

and `dmesg` says why:

```
jzmmc_v1.2: timeout 3000ms op:25 w sz:524288  ... blks:19/1024
mmcblk0: unknown error -5 sending read/write command, card status 0x900
end_request: I/O error, dev mmcblk0, sector 21762
FAT-fs (mmcblk0p1): FAT read failed (blocknr 19714)
```

**2026-11-07: the write rate is not what stalls the card; read/write
interleaving is.** Measured on the device with the player idle (`dd` models,
`dmesg | grep -c "timeout 3000ms"` before/after, 60 s each):

| writer | reader | timeouts |
|---|---|---|
| 32 KB every 30 ms (1 MB/s) | same file, 32 KB blocks, unthrottled | 0 |
| 64 KB every 62 ms (1 MB/s) | same file, 64 KB, unthrottled | 0 |
| 512 KB every 0.5 s (1 MB/s) | same file, 512 KB, unthrottled | **5** |
| 64 KB every 62 / 125 / 250 ms | ~300 KB/s (playback rate) | 0 |
| 2 writers, 64 KB every 62 ms (2 MB/s total) | ~300 KB/s | 0 |
| 64 KB every 15.5 ms (4 MB/s, unpaced) | ~300 KB/s | 0 |
| 64 KB every 62 ms + log-like appends every 50 ms | ~300 KB/s | 0 |
| none | 512 KB or 64 KB blocks, unthrottled | 0 |
| 32 KB every 30 ms | none | 0 |

So neither the rate nor the grain is the trigger on its own: writes alone are
clean at 4 MB/s, reads alone are clean, and writes plus playback-rate reads are
clean at every rate tried. The one configuration that stalls is a writer racing
an *unthrottled* reader that reads in 512 KB requests — large read bursts keep
the queue busy and a multi-block write is not serviced within the driver's 3 s.
On the real device that can only come from the player's own read bursts (decode
readahead, thumbnail or library scan), not from the addon's writes.

The card is healthy: 100 MB `dd … conv=fsync` through a USB reader on the host
25.8 MB/s, on the device 5.4 MB/s, both with zero timeouts.

Also fixed on 2026-11-07: the original `pace_to_card()` computed
`written * 1000L` in a 32-bit `long`, which overflows at 2.1 MB on mipsel — the
deadline wrapped into the past, the pause stopped, and the rest of every file
went to the card at network speed (a 39 MB track reported 2035 KB/s against a
1024 KB/s limit). `common/cardpace.c` now uses `long long`, and a real qobuz
download reports exactly 1023 KB/s.

**Verified on the device, 2026-11-07 02:23–02:39:** fifteen minutes of 96/24
playback, six track changes and five complete downloads (73, 45, 72, 54 and
105 s, every one `1023 KB/s`, about 350 MB written) with
`dmesg | grep -c "timeout 3000ms"` staying at 5 and
`grep -c "write error"` staying at 94 — not one stall, every stats line
`0 write recoveries`. So the fix holds; the single timeout seen at 01:19:15 was
before this and has not come back.

**The other sweep.** Qobuz still ran the "clear the whole cache every ten
tracks" pass, and the log caught it in the act on 2026-11-07:
`02:46:27 qobuzcache: 10 tracks since the last sweep, cleaning up` followed by
`cleared (15 files)` — tens of megabytes deleted in one burst, from the thread
that also feeds playback, while the next track was downloading. That is exactly
what was removed from the Yandex cache. `QOBUZCACHE_CLEAR_EVERY`,
`TIDALCACHE_CLEAR_EVERY`, `ZVUKCACHE_CLEAR_EVERY` and `SUBSONICACHE_CLEAR_EVERY`
are now 0 too; the ceiling's prune, `clear()` and `clear_on_exit()` are
untouched. A `jzmmc` timeout at 02:44 happened with no download running at all
(previous one finished at 02:42:36, the next started at 02:46:25), which is the
same story from the other side: the card stalls on something other than the
addon's writes.

The download writes a 25–45 MB lossless track as fast as the network gives it
(2–4 MB/s of dirty pages); with `MemFree` around 1 MB the kernel throttles the
writer, every `fsync` in the player waits for the pages, and a read that lands
on a page being written back waits too. It can last minutes and then recover by
itself, which is why the same thing has been reported both as a freeze and as
"the player died with the panel dark".

Fix in this repository: `common/cardpace.h` / `common/cardpace.c`, 1 MB/s, one
`cardpace_t` per download — `cardpace_reset()` before it starts writing, then
`cardpace_note(&d->pace, bytes_so_far)` after every write of track audio. In
`yandexcache.c` it is called from `note_written()` so raw, unwrapped and
detached-save writes are all paced; qobuz, tidal (FILE and DASH), zvuk and
subsonic call it from their own write choke points. The
log line `took N s, M KB/s (the card is paced to 1024 KB/s)` confirms it. The
periodic "clear the whole cache every 10 tracks" sweep was removed as well
(`YANDEXCACHE_CLEAR_EVERY 0`) — deleting tens of megabytes in a burst is the
same problem from the other side.

The rate is a floor, not a measurement of the board: 1 MB/s was chosen to leave
the interface, the log and the library journal room on top of the download. What
the board itself can take is still unmeasured — `jzmmc` is the suspect, and the
way to find out is `dd` on the device, not on a host. For the record, the same
card through a generic USB 2.0 reader: 4.0 MB/s write and 6.8 MB/s read
(O_DIRECT, 256 MB), and the reader is the ceiling there, not the card.

That was measured on the device afterwards: 4 bits, sd high-speed, 48 MHz, and
**9 MB/s write / 18 MB/s read**, with no timeouts on a 1 GB sustained write. So
1 MB/s of download leaves most of the card idle.

The run that says the pacing works: 2026-11-06, 18:10–19:49 on the card, 35
tracks, 21 prunes (78 files deleted while playing), **0 `jzmmc` timeouts, 0 I/O
errors**, `available` steady at 21.3–22.3 MB, the largest gap between log lines
10.03 s (the stats cadence), two ALSA underruns that recovered by themselves.
Before the pacing, the same addon on the same card had put the whole process in
`D` (17:19) with `jzmmc … timeout 3000ms` and `FAT read failed`.

Not fixed here, and worth knowing:

- `qobuzcache.c`, `tidalcache.c`, `zvukcache.c` and `subsoniccache.c` do **not**
  pace their writes and have the same exposure — the work item with the exact
  functions to hook is `.opencode/TODO.md`, "Pace the other download caches";
- "no card at all" is not reachable from an addon: the player only plays files,
  `/data` has 36.5 MB free (one lossless track, and it is NAND), `/tmp` and
  `/dev/shm` are 28 MB tmpfs — and the player writes the card anyway
  (`library.db` + journal with an `fsync` on the interface thread, and the log
  when `log_to_sd = 1`).

Diagnostics, before the power button: `dmesg | tail -40`, the `D` states above,
`/proc/<pid>/task/*/stack`, `MemFree/Dirty/Writeback` from `/proc/meminfo`.
Reading the log **during** the stall hangs the shell — it is on the card.
`docs/ADDONS.md`, "The card is the slowest thing in the player", has the long
version.

## Layout of the player submodule

`sonix-player/` is the submodule, but it is the **wrapper** repository
`Givemegitpls/sonix-player-tempotec-v3-analog`, not the player tree. The player's
sources (`src/addon/addon.h`, `docker/Dockerfile`, `rockboxdev/`, `Makefile`,
`tools/addon_exports.sh`) live one level down, at `sonix-player/sonix-player/`.
`PLAYER_DIR` in the Makefile and `docker/build.sh` resolve that; any new path
that reaches into the player's tree needs the double `sonix-player/sonix-player/`.

The player's addon layer exists only on branch `feature/addons-system` (not on
`main`). `.gitmodules` pins the SHA and names the branch.

## CI pitfalls

- `docker/build-push-action@v6` needs `docker/setup-buildx-action@v3` before it:
  the default docker driver cannot export `cache-to: type=gha`.
- `.gitmodules` must keep an `https://` URL — GitHub Actions has no SSH key and
  the repository is public; `git@github.com:` URLs make `submodules: recursive`
  produce an empty checkout (the failure is later, `context ... not found`).
- **The releases list is ordered by `created_at`, and GitHub takes that date from
  the ref, not from the moment the release is created**: a lightweight tag gives
  the tagged commit's committer date, an annotated one gives the *tagger* date.
  Measured 2026-11-16: `latest` (job ran 18:37:51) has `created_at` 18:35:54Z =
  the date of `61803a5`; `0.0.6` 12:58:41Z while its run started 12:58:47Z.
  **Equal dates are ordered by tag name, descending** — so recreating a release
  last wins nothing: `store` > `latest` > `addonstore-v0.2.0`, and every tag the
  same run creates sits on the same commit, i.e. the same date. Measured on
  repos whose tooling publishes many releases per commit (`changesets/changesets`
  9 tie groups, `expo/expo` all ties): in every group the order is tag-name
  descending, while the list as a whole is `created_at` descending.
  A hand-made **annotated** tag takes its tagger date instead: the deleted
  `0.0.7` (`39fa43d` → commit `db9961d` 14:37:20Z) had tagger 14:39:15Z.
- `store` was a release like any other, so it competed for "the newest release"
  that old 0.0.x builds read -- and won, leaving them a release with `index.json`
  and no archives. Since 2026-11-16 the catalogue is an asset of the same
  `latest` release as the archives, its tag is pushed on a fresh commit of the
  `releases` branch (so its date is newer than any addon release's), and the job
  that used to create `store` is gone (`tools/rolling_release.py`,
  `tools/publish_index.py`). The addon reads
  `/releases/download/latest/index.json`, falls back to the `latest` release's
  assets, then to the release list (`addonstore/asnet.c`).
  Deleting a release by hand never fixes anything here: the `store` URL 404s the
  whole catalogue until the next `latest` run.

## Docker images

Two, not one:

- the player's `sonix-player/sonix-player/docker/Dockerfile` — Ubuntu 24.04, the
  packages the Rockbox toolchain and the cross-built libraries need. No Rust in
  it at all (it was removed: nothing in the player repo uses cargo/rustc);
- `spotify/engine-mips/docker/Dockerfile` — the same base digest plus pinned
  rustup/nightly + `rust-src` and musl.cc's `mipsel-linux-musl` gcc, for the
  Spotify addon's Rust half only. Built by `make -C spotify/engine-mips`.

The musl.cc tarball is 97 MB and its download needs `wget -c -t 5 -T 60` plus the
size check (`101686600`): a plain `wget` from a CI network dies with exit 4
mid-transfer, which is why the addons CI used to fail at that layer.

## Local build state

`sonix-player/sonix-player/rockbox-toolchain` builds in 20-60 minutes; CI caches
it keyed on `sonix-player/sonix-player/docker/Dockerfile` + `rockboxdev/**`.

## Docs

- `docs/SETUP.md` is the user-facing side (install + per-service sign-in),
  bilingual: every section is English first, then the same in Russian. Keep the
  two halves in step; `docs/ADDONS.md` stays English and is for internals.
- Release zips are `qobuz subsonic yandex gearboy flappybird dino cassette`; `hello` is
  built by CI but `PACK_EXCLUDE ?= hello` keeps it out of `build/Addons`, so
  there is no `hello.zip`. The archive holds the addon folder's contents at its
  root (`addon.json`, `addon.so`, `icon.png`, optional `assets/`).
- Qobuz token for `Addons/qobuz/token.txt`: the web player sends it as the
  `x-user-auth-token` request header on `POST play.qobuz.com/api.json/0.2/user/login`
  (Network tab); the same value is in Local Storage under `user_auth_token`.
- Yandex addon's canonical sign-in is the OAuth device flow it runs itself: the
  page's **Code** row shows the eight characters, **Where** the address
  (`ya.ru/device`, scheme stripped), **Waiting** the countdown. `token.txt` is a
  legacy import only (no refresh token) — docs must not present it as a way to
  type a token in.
- Each released addon carries its own `<id>/README.txt` (link to
  `docs/SETUP.md#<n>-<slug>`): `make pack` copies `*.txt`/`*.png`/`*.ini` and
  `assets/` from the addon folder, so the file lands at the root of the release
  zip and on the card. It is not read by the loader; keep it short.
  **Layout since 2026-11-16:** two separate documents, English first, then the
  same in Russian after one blank line. Never a sentence followed by its
  translation, never `INSTALL / УСТАНОВКА`; section headings stay in their
  block's language. The rule lives in `.opencode/skills/sonix-addon`,
  "README.txt: two blocks". gravity's README repeats the licence note in the
  Russian block as well.

## Building without docker (this machine, 2026-11-06)

- The root `Makefile`'s default goal is `lvgl`, not `target`: a bare `make` only
  checks LVGL and exits. Use `make target ADDON_IDS=...` / `make host ...`.
- `docker/build.sh` passes the toolchain target relatively
  (`make -C <player> rockbox-toolchain/bin/...`) while the rule is written with
  the absolute `$(CROSS_CC)`; the first run therefore fails with "No rule to make
  target". Build it directly:
  `docker run --rm -v $PWD:$PWD -w $PWD --user $(id -u):$(id -g) -e HOME=/tmp tempotec-player-build make -C $PWD/sonix-player/sonix-player $PWD/sonix-player/sonix-player/rockbox-toolchain/bin/mipsel-rockbox-linux-gnu-gcc`
- LVGL 9.6.0 does not clone reliably here (git: "early EOF" on the host and in
  the container). The tarball does:
  `curl -L -o lvgl.tgz https://codeload.github.com/lvgl/lvgl/tar.gz/refs/tags/v9.6.0`
  then `tar -xzf lvgl.tgz -C sonix-player/sonix-player/lvgl --strip-components=1`.
  The player's Makefile reads the version from `lvgl/include/lvgl/lv_version.h`.
- `make host` in the player tree builds `sonix_player_host`; SDL2, FreeType,
  opusfile and ALSA are installed on this machine, **wavpack is not** (2026-11-10:
  `build_host/system/decode/opusdec.o` fails with "Package wavpack was not found"),
  so the simulator does not build here and the addons' own `make host` is the
  only host build to run. Audio output is not: the simulator logs
  `Cannot open PCM device 'hw:0,0'` and every track "ends"
  immediately, so playback cannot be heard here — decode startup is still
  visible in the log (`aac: libfdk-aac loaded`, `growfile: following ...`).
- LVGL cloned fine on 2026-11-10 (`Cloning LVGL v9.6.0` in `make host`); the
  tarball route above is only the fallback when git gives "early EOF".
- The cross toolchain is not in a fresh checkout and `sonix-player/` starts
  empty: `git submodule update --init` first, and `make target` / `check-abi`
  need the 20-60 minute toolchain build (CI has it cached).

## Piped (the YouTube addon's backend), measured 2026-11-05/06

- Working API instances: `https://api.piped.private.coffee` and
  `https://pipedapi.ducks.party`. Every other host from the projects' public
  lists was dead, unresolvable, 403 or 502.
- **2026-11-07: both instances answer `/config` and `/search`, but
  `/streams/{id}` returns HTTP 500 with
  `SignInConfirmNotBotException … LOGIN_REQUIRED: "Sign in to confirm that you're
  not a bot"`** — YouTube blocks the instances' IPs, so nothing plays. A video
  the instance has already fetched (`dQw4w9WgXcQ`) still answers 200, so it is
  per-video upstream blocking, not a dead mirror. Nothing to fix on the addon
  side; retry when the instance owners rotate their extraction.
- Both serve `/search`, `/config`, `/suggestions`, and `/streams/{id}` with a
  media URL on their own `/videoplayback` proxy (Range works). `audioStreams` is
  empty; only **itag 18** (muxed MP4, moov before mdat) exists. `/playlists/{id}`
  and `/channel/{id}` return 200 with `nextpage: null` and empty
  `relatedStreams` — do not build a UI on them.
- Fresh videos answer 500 with `SignInConfirmNotBotException: YouTube probably
  temporarily blocked anonymous access from this IP`; already-cached ones (e.g.
  `dQw4w9WgXcQ`) still work. That is the instances' IPs, not the player's.
- Thumbnails through the instance's image proxy come back as **WebP**, which the
  player's stb_image path does not decode — the Piped addon (formerly `youtube/`) skips those covers.

## On the device (2026-11-06)

- Card: `/mnt/sd_0` (vfat), addons under `/mnt/sd_0/Addons/<id>/`; player is
  `/usr/bin/sonix_player`, started by `/usr/bin/sonix_launch`. Killing the player
  makes the launcher **reboot** the device (~40 s), which is the only way to
  force a fresh addon scan; changing the files of a loaded addon is noticed on
  the next tile tap ("addon: <id> changed on the card, reloading").
- Log: `/mnt/sd_0/.local/sonix_player.log` (enabled by `[system] log_to_sd = 1`
  in `/data/device_config.ini`).
- Screenshot without the player's own feature: `adb shell 'dd if=/dev/fb0
  of=/tmp/fb.raw bs=614400 count=1'` then pull; 320x480 **BGRA**, stride 1280.
  `adb exec-out cat /dev/fb0` returns nothing on this adbd.
- Touch injection: `/dev/input/event2` is the GT9XX panel (INPUT_PROP_DIRECT);
  write `ABS_MT_TRACKING_ID`, `ABS_MT_POSITION_X/Y`, `BTN_TOUCH` + SYN_REPORT with
  a tiny static MIPS binary (source kept at `/tmp/oc/touch.c`, pushed as
  `/tmp/touch`, subcommands `tap X Y` / `drag X1 Y1 X2 Y2`). Coordinates are panel
  coordinates, identical to the simulator's: on-screen keyboard rows at
  y 275/326/377/428, columns q..p 18,49,80,112,143,175,206,238,269,301, OK 288,450.
- The card is found at boot only; `killall sonix_player` is the reboot switch.

## Diagnosing a freeze on the V3 (2026-11-06)

- The player's `watchdog` thread (`src/main.c`) writes to `<card>/.local/sonix_player.log`
  a full thread dump (`tid`, `comm`, `state`, kernel `wchan`) after 5 s without a UI
  heartbeat, and `watchdog: UI recovered after ~N s` when it comes back. So a freeze
  usually needs no external profiler: pull the log. `log_to_sd = 1` in
  `/data/device_config.ini`; `/data/sonix-launch.log` says who restarted the player.
- `adb shell` is root on this device, `/proc/<pid>/task/*/stack` is readable, and
  `strace 4.8` plus `timeout` are in the image — a host-side probe can snapshot
  everything (this session's: `/tmp/opencode/hang-probe.sh`, watches the log's tail
  and dumps thread stacks + 5 s of strace on the watchdog line).
- Freezes blamed on a streaming addon correlate with `jzmmc_v1.2: timeout 3000ms
  op:25 w sz:524288 ... blks:19/1024` — multi-block card writes stalling for seconds
  while the UI waits for a cover and the decoder for its frames (UI stall first,
  sound after). Seen with yandex, subsonic and radio; it is the write path, not the
  addon's locks. `yandexcache.c` therefore paces its writes (PACE_PIECE_BYTES/PACE_PAUSE_US,
  64 KB then 20 ms) and logs `complete (N bytes, M ms of card pacing)`.
- A `MemFree` of ~1 MB is normal here (MemTotal 57816 kB) and is not by itself
  evidence of a leak; check `available` in the audio profile lines instead.

## The simulator as an addon test bench (2026-11-08)

- Run: `SDL_VIDEODRIVER=offscreen SONIX_SD_ROOT=<card> SONIX_PANEL=320x480
  SONIX_CONFIG=<card>/device_config.ini ./sonix_player_host` from the player
  tree. Addons are read from `<card>/Addons/<id>/` and must be the **host**
  build (`make host`). Touches go in as `printf 'x y' > /tmp/sonix/tap` (or
  `drag x1 y1 x2 y2`), screenshots come back in `<card>/Screenshots/` after
  `touch /tmp/sonix/shot`.
- Put `[power]\nscreen_off_seconds = 0` in the config: the panel blanks after
  30 s and the first tap after that only wakes it, which looks like "input does
  not work".
- The date/time setup is shown on every run (the clock cannot be set without
  permission, so it never counts as set): drag up on the right edge, then
  `160 450` confirms.
- **Reloading an addon crashes the host build.** `addon: <id> changed on the
  card, reloading` is followed by `SIGSEGV` — reproduced with `hello`, so it is
  the player's dlclose path, not the addon. Copy a new `.so` and restart the
  player instead of re-tapping the tile.
- The card is reported read-only when `/mnt/sd_0` is not a real mount, and then
  the library scan finds nothing (`0 tracks indexed`) — the file browser still
  browses `<card>`, but a row tap does not start playback, so "the addon with a
  track playing" cannot be checked this way.
- `LV_USE_LINE` is 0 in the player's `lv_conf.h`: `lv_line_*` does not exist in
  the build (and is not exported). Animate with plain objects (positions/sizes)
  or a static transform; a transform layer per frame is too much for this CPU.
- `stop()` runs **before** the shell deletes the addon's screens, so a FreeType
  face created by the addon must be handed back with
  `lv_obj_set_style_text_font(obj, &font_ui_XX, 0)` before
  `lv_freetype_font_delete()`; otherwise LVGL touches a freed face while the
  page is torn down.
- The host build has no usable ALSA output here (`default` resolves to dmix and
  fails: `snd_pcm_dmix_open: unable to open slave`), so every track "ends" the
  moment it starts and `device_state` comes back STOPPED with no file. An addon
  that animates "only while playing" therefore looks frozen in the simulator;
  the cassette addon spins while `status != PAUSED` for exactly that reason.

## Cassette addon: three layers (2026-11-10)

- The page is the owner's flat render, drawn at **480x320** and turned 90°
  clockwise to fill 320x480, so a drawing point lands on the page as
  `x = 320 - y_drawing`, `y = x_drawing`. Nothing is redrawn in C any more.
- Bottom to top: **one flat rectangle of `pal.body` filling the panel** (no
  radius, no edge) — **`assets/hub.png`**, the reel with its tape and the black
  disc as one picture, twice — **`assets/overlay.png`** 320x480 ARGB, which is
  everything else including the black page, the shell's bevel and shadows, the
  strip the reels sit in, the window, the screws, the label and the reflections.
  The overlay is *above* the hubs: its alpha is where the colour and the reels
  show through, and it frames a hub of any size. The artist/album labels are the
  only thing above it, with no background of their own.
- Hub pivots are fixed at `(181,143)` and `(181,336)` and are placed as
  `centre - size/2` from the sprite's own `header.w/h`, so a hub drawn at
  another size keeps the pivot. `lv_image_set_rotation` pivots on the picture's
  centre by default in LVGL 9.6 (no `lv_image_set_pivot` needed).
- `tools/addon_assets.py` writes both files, already turned to the page. Input
  is one of `--static PNG` (one ready layer, 480x320 or 320x480), `--pieces DIR`
  (the four pre-rotated pieces the first version drew: sticker, reflection,
  window, plate) or `--blender-dir DIR --render PNG` (cut them out of the
  project). `--hub PNG` overrides the hub drawing. The old four sprites are not
  in the repository any more; take them from commit `341945a` if the overlay has
  to be rebuilt exactly as it was.
- Stb hands back R,G,B,A and LVGL wants **B,G,R,A** here; the loader in
  `cpage.c` swizzles and the pixels are freed in `stop()`. Every picture is
  decoded once at init with `stbi_load_from_memory` (exported) into
  `LV_COLOR_FORMAT_ARGB8888`; a file that is not on the card is simply skipped.
- The overlay costs **614 KB** of RAM while the page is open (five pieces used
  to be ~480 KB); the `.so` is unchanged and the pictures live on the card.
- **Light**: two optional panel-sized pictures, `assets/shadow.png` and
  `assets/light.png`, drawn above everything including the labels — the shadow
  with `LV_BLEND_MODE_MULTIPLY` (`lv_image_set_blend_mode`), the light with
  `LV_BLEND_MODE_ADDITIVE`; alpha is the strength in both. LVGL's multiply is
  `dest * src >> 8` and the result is mixed by the source alpha, so a white
  pixel is 255/256 of the colour rather than exactly it, and a transparent one
  changes nothing. Non-normal blend modes are only safe because these two are
  plain images — no radius, no transform, `LV_OPA_COVER` — so LVGL draws them
  straight into the area buffer; give them a radius or a rotation and they go
  through a layer, where the blend has nothing under it to read.
- The stack was checked offline, not on a device: composited from the old pieces
  it differs from the old page by nothing above 2/255 on any pixel, and the two
  light layers were previewed with LVGL's own arithmetic over that page.
  `make host ADDON_IDS=cassette` builds clean with `-Wextra -Wshadow`; the
  three layers and the light have not been on a device yet.
- Cost with everything on the card: overlay + shadow + light = three 320x480
  ARGB buffers, 1.8 MB of RAM while the page is open.

## Cassette palette follows the picture, not the track (2026-11-09)

- `player_cover_image()` returns `&current_cover.dsc` — an address that is the
  same for the whole run — and `reload_cover()` deliberately keeps the previous
  sleeve up until the new one is decoded (`cover: on screen 1767 ms after the
  track change`). So a palette rebuilt on the track change is the *previous*
  record's and nothing rebuilds it when the real sleeve lands: the cassette wore
  SOFT PLAY's green over Red Hot Chili Peppers. `cpage.c` now fingerprints the
  pixels in `poll_cb` (FNV over w/h/stride and every 64th byte, ~3k reads).
- Checking a palette offline: compile `cassette/cpal.c` with the tone functions
  cut out of the player's `cover.c` (`/tmp/opencode/toneimpl.c`) plus a stub
  `lv_color_make`, feed it a 320x320 RGB565 dump of a `player_covers` row. The
  device's shell colour is that output through RGB565 bit replication
  (`#11944c` → `(16,150,74)`), which is how a screenshot can be matched back to
  the record it was taken from.
- The player's accent is not the tone: `alt_mark()` keeps the hue, cuts the
  saturation to 72 % of the grey distance and pins luma at 196, so very different
  sleeves give the same pale tan play button.
- `make` on its own only ensures LVGL is cloned (the file's first target is
  `lvgl`): build with `make target` / `make host`, `ADDON_IDS=...` to narrow. The
  device has `nm` but no `readelf` and no `input`.

## The Yandex page leads with the code, and says where the keys come from (2026-11-11)

- The concept the owner wants: "Sign in with a code" is the whole sign-in and
  nothing is typed on the player. Since 2026-11-11 that holds literally —
  `yandex/settings.ini` **ships filled in** (`make pack`'s `*.ini` glob puts it
  on the card), so the four keys are not asked of anyone. `rebuild_home()`
  (`yandex/src/gui/streaming/yandexstate.c`) then has three notes: no keys (only
  when the file is missing — it names `Addons/yandex/settings.ini`), not signed
  in (tap the code row), and — only when it is really on the card — the old
  `token.txt`. The `Code`/`Where`/`Waiting` rows are state, and a note under them
  says the code is typed on a phone.
- **`client_header` is the whole header line**, not just the client string:
  `yandex.c` puts it into the request as `"%s\r\n"` (`key_header`), so the value
  must be `X-Yandex-Music-Client: YandexMusicDesktopAppWindows/5.95.0`. A bare
  `YandexMusicDesktopAppWindows/5.95.0` parses, shows "keys present", and fails
  at playback.
- The owner chose to publish the official client's credentials (2026-11-11),
  knowing the pair ages and that ToS/DMCA risk sits on the repository: a newer
  release zip overwrites a card's `settings.ini`, so README.txt and
  `docs/SETUP.md` say not to do it over an edit. `settings.ini.example` is gone.
- **Verified end to end on the device, 2026-11-11:** with a card holding only
  the shipped five files (no session, no `token.txt`) the page says "not signed
  in", "Sign in with a code" gets a code from the addon itself
  (`Code`/`Where`/`Waiting`), confirming it on a phone writes
  `yandex_session.ini` **with a `refresh_token`** and rebuilds the page to the
  account's name — so the shipped `client_id`/`client_secret` are accepted for
  both grants. A session imported from `token.txt` has none of that
  (`refresh_token` absent, verified on the same card): the code is the only way
  that renews.
- A code lives 300 s and the page keeps counting while the panel sleeps
  (`screen_off_seconds`), so a code read off a dark screen is already dead —
  wake the panel before asking for one.
- Every action that cannot work without keys says the same thing:
  `NO_KEYS_POPUP` in the same file, one macro rather than three copies.
- `docs/SETUP.md` section 3 links the upstream files instead of naming them:
  `MarshalX/yandex-music-api/blob/main/yandex_music/_client/device_auth.py`
  (`_DEFAULT_CLIENT_ID`, `_DEFAULT_CLIENT_SECRET`) and
  `.../yandex_music/utils/sign_request.py` (`DESKTOP_SIGN_KEY`,
  `DESKTOP_CLIENT`). Both answered 200 on 2026-11-11; `main` is the branch.

## Driving the player over adb after a reboot (2026-11-11)

- `/tmp` is cleared by the reboot the launcher does after `killall
  sonix_player`, so `/tmp/touch` and `/tmp/key` have to be pushed again; both
  are crossed from `/tmp/oc/touch.c` with the tree's
  `rockbox-toolchain/bin/mipsel-rockbox-linux-gnu-gcc -static`.
- **A tap needs an `ABS_MT_SLOT` event.** Without it the injected sequence is
  read back fine from `/dev/input/event2` (`cat` shows the events) and the player
  ignores it, which looks like a frozen UI: the helper in `/tmp/oc/touch.c` has
  no slot and did nothing on the 2026-11-07 build, while the same sequence with
  `ABS_MT_SLOT 0` before `ABS_MT_TRACKING_ID` works (`/tmp/opencode/touch2.c`).
- The panel has double-tap wake **off** and `screen_off_seconds = 45`, so a
  single tap on a dark screen only arms nothing: wake it with the power key
  instead — `EV_KEY` 116 on `/dev/input/event1` (`/tmp/opencode/key.c`), and
  check `/sys/class/backlight/pwm-backlight.0/brightness` (0 = dark, 247 = on).
- `log_to_sd = 0` in `/data/device_config.ini` means the player's stdout and
  stderr are `/dev/null` (`/proc/<pid>/fd/1`), and `/data/sonix-launch.log` holds
  the launcher's lines only. Set it to 1 for a device run; the log is
  `/mnt/sd_0/.local/sonix_player.log` and it **appends** across restarts.
- Screenshot: `dd if=/dev/fb0` is 320x480 BGRA with stride 1280; the panel is
  readable while the backlight is on only.

## One-line labels: dots, not a character count (2026-11-11)

- `common/oneline.{h,c}` — `oneline_label(lv_obj_t *label)`: `LV_LABEL_LONG_MODE_DOTS`
  plus `lv_obj_set_height(label, lv_font_get_line_height(font))`. LVGL writes the
  `...` itself and cuts with the real metrics of the font that draws (the
  `LV_LABEL_LONG_DOT` spelling is a v9.1 compat alias; the enum in this LVGL is
  `LV_LABEL_LONG_MODE_DOTS`). Called before the label's font and width are set,
  the height is measured from the wrong face.
- **The height is the whole trick.** `lv_label.c` computes dots only when
  `size.y > lv_area_get_height(&txt_coords)` and cuts at the last visible line
  (`p.y` rounded down to a whole line). Height of exactly one line = one line of
  text ending in dots; `LV_SIZE_CONTENT` = it wraps and nothing is cut.
- Why no magic number: the faces are proportional. Measured with FreeType on
  `cassette/assets/Caveat.ttf` against the cassette's 300 px label — artist
  22 px: 38 lower-case letters, 26 capitals, 35 Cyrillic lower-case, 31 digits;
  "The Weeknd, Playboi Carti & Madonna" is 35 chars / 297 px (fits by 3 px),
  "WWWWWWWWWW" is 10 chars / 160 px. Record line 16 px: 51 / 37 / 48 / 44.
- The player's `src/gui/fonts/fonts.c` recognises a label pinned to one line by
  its height being a whole number of its font's lines, so a UI size change keeps
  it one line — that is a second reason to set the height and not just the mode.
- Side effect worth knowing: `oneline_label()` replaces `LV_LABEL_LONG_WRAP`, so
  the page must be able to afford a single line's height in its layout (cassette:
  300x54 block holds 22 px + 16 px lines).
- The library index is a 8.7 MB SQLite on the card, `/mnt/sd_0/.local/library.db`;
  copy it to the device's `/tmp` first (`adb shell 'cp ... /tmp/lib.db'`) and pull
  that, so a scan writing the real file cannot produce a torn read. Useful tables:
  `MEDIA_TABLE(path,name,album,artist,...)` 3331 tracks, `ALBUM_ARTIST_LINK(path,album_artist)`
  — the second is what `metadata_shown_artist()` answers with by default, and a file
  with no album-artist tag has no row there, so the track's own artist shows instead.
## Gravity Defied: порт игры на слой платформы (2026-11-14)
- Игра `rgimad/gravity_defied_cpp` (GPL-2.0) лежит в `gravity/` целиком: `game/` — дерево
  апстрима с сохранёнными путями, `platform/` — то, что раньше было SDL (lcdui). Пять
  удалённых файлов и все правки перечислены в `gravity/NOTICE.md`; апстрим взят на
  `91bd283` (2025-05-12).
- Апстрим ставит `main()`/SDL только в `src/main.cpp`, `src/lcdui/{Graphics,Image,Font,CanvasImpl}.cpp`,
  `src/utils/{Time,EmbedFileStream}.cpp`, `src/tests/` и `cmrc`. Больше ничто в игре SDL не
  трогает: 7700 строк, физика на фиксированной точке (`MathF16`), звука нет, ассеты 264 КБ.
- **Игра крутится на своём потоке**, а не на `lv_timer`: `Micro::run()` — это `while` с
  `Time::sleep(30)`, в пошаговую функцию его переписывать не надо. Остановка —
  `Micro::field_249 = false` и `pthread_join`; кадр уходит на UI-поток через `gui_post`.
- Кадр 480x320 RGB565 (пиксели панели в ландшафте) в 3 буферах: рисование, снимок,
  буфер LVGL. `lv_image_set_rotation(900)` + `lv_image_set_scale(256*screen_w/320)` показывает
  его на весь экран (на V3 — 1:1, в симуляторе 1.5x).
- **C++ + C**: функции платформы объявлены в `extern "C"` (`platform/gravity.h`,
  `assets.h`, `font_data.h`), иначе `dlopen` говорит `undefined symbol: gravity_quit`.
  `gui_post` из C++ объявляется руками: `src/gui/shell/gui.h` — C-заголовок без
  `extern "C"` и с ним внутри C++ не собирается.
- Шрифт запечён: `gravity/tools/bake_font.py` (Pillow) рендерит `FontSansSerif.ttf` в 12/16/32
  px plain+bold в `platform/font_data.c` (367 КБ исходника). Bold синтезируется смазом на
  1 px — в TTF одно начертание. Перегенерировать после смены шрифта.
- `make` без цели — это `lvgl`; собирать `make target ADDON_IDS=gravity` /
  `make host ADDON_IDS=gravity`. `check-exports` молча пропускается, если в дереве нет
  `sonix-player/sonix-player/sonix_player`.
- Симулятор: карта `/tmp/sd` (или любая), `Addons/gravity/{addon.json,addon.so,assets/}`,
  запуск `SDL_VIDEODRIVER=offscreen SONIX_SD_ROOT=/tmp/sd SONIX_LANG_DIR=… ./sonix_player_host`,
  тапы `printf 'x y' > /tmp/sonix/tap`, скриншоты в `<card>/Screenshots/` по
  `touch /tmp/sonix/shot`. Плитка More → «Gravity Defied» на `(100,400)`, затем `(85,400)`.
- `topbar_set_hidden(true)` из `init()` не держится: шелл показывает бар при переключении
  экрана, поэтому нужен колбэк на `LV_EVENT_SCREEN_LOADED`.
- Этап 1 (каркас + слой графики) пройден 2026-11-14: игра грузится, рисует меню поверх
  уровня, `saves/` создаётся на карте. Управления ещё нет — оно этап 2.
## Gravity Defied на устройстве: три вещи, которые не видны на хосте (2026-11-14)
- **Панель не присылает `ABS_MT_SLOT`.** Ядро отбрасывает событие, у которого значение
  не изменилось, а панель всегда слот 0 — значит `ABS_MT_SLOT` в потоке не появляется
  никогда. Код, который определяет протокол по этому событию (как `gbinput.c` в Gearboy),
  читает байты и молча разбирает ноль пакетов: тап на девайсе не доходит, на симуляторе
  всё работает, в логе пусто. Протокол B определяется по `ABS_MT_TRACKING_ID` или
  `ABS_MT_POSITION_*`, если в потоке ещё не было `SYN_MT_REPORT` (platform/touch.c).
- **C++-аддон линкуется с `-static-libstdc++ -static-libgcc`.** На девайсе
  `libstdc++.so.6.0.21` (GLIBCXX_3.4.21, GCC 5), тулчейн — GCC 9 (до 3.4.26), поэтому
  динамическая линковка даёт «the addon … did not start: libstdc++.so.6: cannot open
  shared object file» в попапе шелла. Геарбой ровно по этой причине несёт те же два флага.
- **Кадр 480x320 в ландшафте на девайсе:** 21 кадр/с, копия полного экрана 6–7 мс
  (`copy avg 6 … (100% of a screen)` в строке `frames:` плеера). Это наш кадр, не панель.
## Карта была повреждена (2026-11-14)
`dmesg` каждую секунду: `FAT-fs (mmcblk0p1): error, fat_get_cluster: invalid cluster chain`
писаться лог плеера (файл был битым инодом), а `log_to_sd=1` продолжал туда писать.
Лечение на месте: удалить `.local/sonix_player.log`, ошибки прекратились, `mount -o
remount,rw /mnt/sd_0` держится. Настоящее лечение — `fsck.vfat` на компьютере: на девайсе
есть только busybox без dosfsck. На карте остались `FSCK0000.REC…` от прошлых попыток.
Внимание: пока FAT битый, `killall sonix_player` перезагружает девайс, а `/tmp` на нём
чистится — статические хелперы (`/data/touch3`) надо держать в `/data`.
## Владение тач-панелью привязано к экрану, а не к init() (2026-11-14)
- Аддон, который забирает панель у LVGL (`panel_touch_enable(false)`) в `init()`, должен
  отдавать её при любом уходе с экрана, иначе шелл остаётся с мёртвым тачскрином до
  перезапуска плеера: на девайсе это выглядело как «тапы перестали работать» при живом
  экране. Правильное место — `LV_EVENT_SCREEN_LOADED` / `LV_EVENT_SCREEN_UNLOADED`:
  на loaded запускать игровой поток (`gravity_run`), на unloaded — `gravity_quit()`,
  который закрывает evdev и включает indev обратно.
- Подсказки зон (`platform/hints.c`) рисуются в готовый кадр в `CanvasImpl::repaint()`
  перед `surface_hand_over()`: игра каждый шаг заливает кадр белым, так что всё, что
  нарисовано раньше, исчезает. Каждая подсказка гаснет при первом нажатии своей зоны.
- Газ/тормоз на панели (320x480, портрет) — это правый верх / правый низ; в повёрнутом
  кадре 480x320 это x=270..479, y=0..159 и y=160..319. Подписи сдвинуты внутрь, к
  центральной полосе: у левого края их перекрывает текст меню игры.
## Тач на V3 однопальцевый, и это меняет управление (2026-11-14)
- Хотя в конфиге панели (`/proc/gt9xx_config`) записано `Touch Points = 5`, драйвер
  отдаёт **один контакт**: четыре дампа `/dev/input/event2` с двумя пальцами в разных
  углах — в каждом пакете максимум один контакт. Пакеты type A (`SYN_MT_REPORT`),
  `ABS_MT_SLOT` не заявлен. Байты конфига: `40 01` = 320, `E0 01` = 480, байт 5 = 5 точек.
- Поэтому ввод Gravity Defied переехал на `gpio-keys` (`/dev/input/event1`): там пять
  клавиш — `PLAYPAUSE`(164) газ, `PREVIOUSSONG`(165) тормоз, `VOLUMEUP`(115) наклон назад,
  `VOLUMEDOWN`(114) наклон вперёд, `NEXTSONG`(163) меню игры, плюс `POWER`(116).
- Узел **грабится** (`EVIOCGRAB 1`) на время игры: иначе газ меняет громкость и рисует
  попап. Кнопка питания при этом воспроизводится руками, как в `system.c`: зажатие
  ≥ 1200 мс → `powermenu_request_show()` (меню питания), короткое нажатие по отпусканию
  → `power_notify_power_button()` (переключает экран). Одного `power_notify_power_button()`
  по нажатию **мало**: это всегда «короткое», и меню питания становится недоступным.
  Так как плеер не видит ни клавиш, ни тача (indev паркуется), каждый переход состояния
  зовёт `power_notify_activity()` — иначе панель гаснет посреди заезда.
- Уход из аддона: LVGL-индев больше не паркуется, поэтому шелловская стрелка «назад»
  работает, а тап по экрану подменяет клавишу FIRE (ею меню игры выбирает пункт).
- Музыка глушится `audio_pause()` (экспортирован) при открытии экрана игры.
- Проверено на девайсе 2026-11-14: газ двигает байк (таймер 0:00 → 0:21), `NEXT`
  открывает меню, тап выбирает «Continue», стрелка возвращает в More, громкость при
  нажатиях в игре не меняется (в логе плеера ни одного `key code` после граба), после
  выхода граб снят (VOLUMEUP снова меняет громкость 40% → 41%).
- Для тестов на девайсе удобно временно ставить `[power] screen_off_seconds = 0`:
  c `standby_mem_seconds` при подключённом USB можно не возиться — зарядка запрещает
  mem-suspend. Возвращать обратно обязательно.
- `KEY_POWER` **переключает** экран, поэтому «разбудить» нажатием 116 можно случайно
  погасить рабочий экран — проверять `backlight` перед серией тапов.
## Меню игры затемняется, стрелка выхода перекрашивается (2026-11-14)
- Кадр игры белый, поэтому шелловская стрелка «назад» на нём была невидима: лечится
  `back_btn_tint_on_screen(gravity_screen, true, lv_color_black())` на
  `LV_EVENT_SCREEN_LOADED` (и `false` на UNLOADED). Это API шелла именно для страниц
  «со своими цветами», рисовать подложку под стрелку не нужно.
- Затемнение в меню делается в `surface_hand_over(dim)`: умножение каналов RGB565
  прямо в копировании кадра, которое и так идёт каждый кадр, поэтому лишнего прохода
  нет. Флаг — `Micro::isInGameMenu` (любое меню игры — модальный цикл). Замер на
  девайсе: фон 255 → 181 (`r>>1 + r>>2`, ~0.71 по каналу), текст остаётся чёрным.
- Стрелка выхода прячется вне меню: `back_btn_force_hidden(!menu)` из колбэка кадра
  (UI-поток), флаг — `gravity_menu_open()`, то есть `Micro::isInGameMenu` с прошлого
  кадра. Начальное состояние «неизвестно» (`-1`), иначе первый кадр ничего не выставит
  и стрелка останется висеть поверх заезда. На UNLOADED — `back_btn_force_hidden(false)`.
## Иконка Gravity Defied (2026-11-14)
- Глиф нарисован руками: `gravity/icon.svg` — мотоцикл из кругов и штрихов, без райдера
  (с фигуркой райдера на 74 px он превращается в кашу; проверил оба варианта рядом).
  Пересобрать: `python3 tools/make_icon.py --glyph gravity/icon.svg --hue 120 --out
  gravity/icon.png --preview /tmp/p.png`. Стиль тот же, что у остальных плиток: белый
  глиф, зелёное (hue 120) диагональное поле, повёрнутая карточка сзади.
- `icon.png` на карте, ключ `icon` в `addon.json`; на девайсе плитка читается рядом с
  Cassette и Calculator.
## Плеер перезаписывает `/data/device_config.ini` при выходе (2026-11-14)
- Правка конфига `sed`-ом **не держится**: живой плеер хранит значения в памяти и на
  завершении (в том числе по SIGTERM от `killall`) пишет их обратно. Я так дважды
  потерял возвращённые `screen_off_seconds`/`standby_mem_seconds`.
- Правильно: `kill -9 $(pidof sonix_player)` (без обработчика — не сохранит), затем
  `sed` по `/data/device_config.ini`, затем дать лаунчеру поднять плеер (~50 с) и
  проверить, что значения остались. Изменение через UI настроек тоже сохраняется.
- `log_to_sd = 0` в конфиге глушит `stdout` плеера в `/dev/null` (файл лога не пишется).
## Build quirks (2026-11-15)
- `make` with no goal builds **nothing**: the default goal is `.DEFAULT_GOAL := lvgl`
  (Makefile:121). `make` in the Makefile's own comment and in README/AGENTS says
  "all of them"; the working command is `make target` (`make host` for the simulator).
- Building a PR in a `git worktree` outside the repo needs
  `PLAYER_DIR=<main checkout>/sonix-player/sonix-player`, otherwise lvgl, the headers
  and the toolchain are not found (the submodule is not populated in the worktree).
## Testing an addon's state machine on the host (2026-11-15)
`calc/calc.c` can be run natively without the SDL simulator: include the `.c`
directly from a harness, provide stub headers for `lvgl/lvgl.h`,
`src/addon/addon.h`, `src/gui/{fonts/fonts.h,shell/*.h}`, `src/system/core/lang.h`,
and implementation stubs whose `lv_label_set_text()` keeps the text in the fake
`lv_obj_t`. The statics (`display_label`, `expr_label`, `acc`, `fresh`, `pending`)
are then readable after each scripted `on_key()` call. Reusable copy:
`/tmp/opencode/stub/` (harness.c + stubimpl.c). This is how the `%` and `±` bugs in
the merged calculator were demonstrated rather than argued from the code.
## Gravity Defied: жизненный цикл игры и хранилище записей (2026-11-15)
- Экран аддона создаётся один раз (`init()` зовётся на загрузку библиотеки, не на тап),
  поэтому «вход в игру» — это `LV_EVENT_SCREEN_LOADED`, а игра каждый раз строится
  заново. Отсюда две вещи: пауза музыки живёт в `screen_loaded_cb` (в `init()` она
  срабатывала только при первом заходе за сессию), а `gravity_run()` сбрасывает
  статики игры (`Micro::gameLoadingStateStage`, `Micro::isInGameMenu`) и состояние
  ввода. Без сброса `gameLoadingStateStage` второй заход не проходил ни одного шага
  загрузки и падал по null `gamePhysics` — на девайсе это выглядело как зависание
  (SIGSEGV ловит обработчик плеера и «остаётся живым», музыка при этом играет).
- Остановка игры — свой флаг в `platform/canvas.cpp` (`platform/stop.h`), а не
  `Micro::field_249`: `startApp()` ставит его обратно в true, а последовательность
  загрузки его вообще не смотрит, поэтому выход во время загрузки вешал UI-поток в
  `pthread_join`. `Time::sleep` (нарезан по 50 мс) и `Micro::goLoadingStep` бросают
  `gravity::stopped`; `Micro::run()` ловит его и всё равно зовёт `destroyApp`, иначе
  терялся сейв (меню игры крутят свои модальные циклы внутри `method_201`).
- Хранилище записей (`saves/GDTRStates`, `saves/<league><level>`) чинилось в трёх
  местах: `RecordEnumerationImpl::destroy()` больше не чистит список хранилища (он же
  и перечисление), `getLevelInfo`/`pushLongAs5Bytes` берут буфер по ссылке (в Java это
  были массивы — по значению писались 96 нулей), имена терминируются, а битый файл
  читается как пустое хранилище. Проверять хранилище можно без игры и симулятора:
  `g++ -std=c++17 -I gravity/game/src harness.cpp RecordManager.cpp rms/RecordStore.cpp
  rms/RecordEnumerationImpl.cpp` — готовый harness в `/tmp/opencode/rms/harness.cpp`.
- Симулятор: тап по экрану = только FIRE (`gtouch_fire` из `tap_cb`), поэтому в меню
  игры активируется лишь подсвеченный пункт, а во время заезда тап не значит ничего;
  ключи `gpio-keys` на хосте не эмулируются. Выход из заезда в симуляторе невозможен —
  жать `kill -9` и поднимать заново.
- Проверено на девайсе 2026-11-15 (владелец): выход во время загрузки, повторный
  заход, музыка на входе и сейвы ведут себя как ожидается. `tictactoe` залит на карту
  рядом (`/mnt/sd_0/Addons/tictactoe/`) и виден в More как «Tic Tac Toe».

## Заливка аддона на карту (2026-11-15)

- Карта на устройстве: `/dev/mmcblk0p1` на `/mnt/sd_0`, vfat, при старте `rw`
  (`adb shell mount | grep sd_0`). Один раз видел `ro` — это `errors=remount-ro`
  после ошибки fs, а не нормальное состояние.
- `mount -o remount,ro /mnt/sd_0` при работающем плеере падает с `Device or resource
  busy`: pid `sonix_player` держит открытыми на запись `.local/sonix_player.log`,
  `.local/library.db`, `.local/audiobooks.db`, `.local/radio.db` и играющий flac.
  Искать держателей: перебор `readlink /proc/*/fd/*`.
- Плеер нельзя просто убить: `/usr/bin/sonix_launch` запускает `sonix_player`, после
  его выхода спит секунду и перезагружает устройство. То есть «перезапустить плеер»
  = `adb shell 'sync; reboot'` (~40 с до `adb wait-for-device`). После ребута карта
  снова `rw`, и это нормально.
- Минимальная заливка одного аддона без `make pack` всех:
  `make ADDON_IDS=daily pack` -> `adb push build/Addons/daily/{addon.json,addon.so,icon.png,README.txt} /mnt/sd_0/Addons/daily/`.
  `settings.ini` аддона в папке не перезаписывать — там его собственное состояние
  (трек дня, сессии сервисов).

## addonstore: установка аддонов из GitHub releases (2026-11-16)
- Плитка в More, называется **Store** (папка/id осталась `addonstore`). `repos.txt` (owner/name на строку) → `GET /repos/<r>/releases?per_page=1`,
  каждый `.zip` ассет = аддон; id = имя ассета без `.zip`.
- Обновление определяется по `size`+`digest` ассета из API, записанным в
  `Addons/addonstore/installed.tsv` при установке, а не по `version` в манифесте
  (там у всех `0.1`). Аддон, поставленный вручную, записи не имеет и апдейт не предлагает.
- Загрузка: `http_stream_open` в `Addons/addonstore/cache/*.part`, запись через
  `common/cardpace` 1 МБ/с, проверка `sha256:` из `digest`, распаковка в
  `Addons/.addonstore-new-<id>` и `rename()` (старое — в `.addonstore-old-<id>`).
- **`aszip.c` не должен включать `tinfl_impl.inc`**: `common/gunzip.c` уже кладёт tinfl в
  каждый аддон, повторное включение даёт multiple definition на линковке. Достаточно
  `extern void *tinfl_decompress_mem_to_heap(...)`.
- Новые/удалённые плитки появляются только после перескана карты: `addon_scan`/
  `addon_card_changed` не экспортируются. Об этом сказано в UI и docs/SETUP.md.
- Хостовые проверки: `addonstore/tools/run_store_test.sh <zip> [releases.json]` — сеть
  застаблена (`tools/stub_net.c`), проверены извлечение `dino.zip` побайтно против `7z x`,
  вложенный префикс каталога, stored/deflate, отказ на `../`, реальный JSON релиза.
- Симулятор на этой машине не собирается (нет wavpack), поэтому UI-часть на девайсе
  ещё не проверялась.
- Обновление теперь **по месту** (2026-11-16): первая установка — как раньше через
  `Addons/.addonstore-new-<id>` + `rename()`, а поверх существующего аддона пишутся только
  файлы из архива, через `<name>.asnew` + `rename()`, `addon.so` последним. `addon.json`
  не перезаписывается, настройки/сессии/сейвы/кэш и файлы, которых нет в архиве, остаются.
  Проверено в `run_store_test.sh` вторым zip: кастомный манифест, settings.ini и файл в cache/
  выживают, `addon.so` и README заменяются.
- Самообновление разрешено: `rename()` подменяет `addon.so`, старый inode остаётся
  смапленным и работающим, плеер загружает новый код при следующем тапе (удаление себя
  по-прежнему запрещено). Тост после self-install: «откройте плитку заново».
- До подмены проверяется payload любого релиза: `addon.so` — ELF 32-bit LE MIPS (e_machine=8),
  `addon.json` — `api` == 1. Иначе установка отклоняется, установленный аддон не тронут.
- `addonstore` добавлен в CI whitelist (`.github/workflows/addons.yml`), значит тег публикует
  `addonstore.zip` наравне со всеми; впервые руками скопированный магазин показывает
  «Update», а если его `addon.so` уже совпадает с релизным — «актуально» (up to date).
- Категории в списке — по `section` из манифеста, в порядке Music/Streaming/Wireless/More,
  неизвестное — в Other; пустая категория не рисуется. У установленных секция читается с карты,
  у опубликованных — из zip релиза один раз на digest (скачивание не тратит лимит API,
  результат кэшируется в `releases.tsv`: 8 колонок, старый 6-колоночный кэш читается).
- «Актуально»: два пути. Поставленный магазином — digest/size ассета из записи
  `installed.tsv` против последнего релиза (покрывает весь zip, включая assets и
  settings.ini). Скопированный вручную — sha256 `addon.so` **из zip релиза**
  (`so_sha256`, читается в `as_read_manifest`, 10 колонок в releases.tsv, старые 6/8
  читаются) против файла на карте. Ограничение: assets-only релиз для ручной копии не
  виден — задокументировано.
- Правило обновления файлов (asinst.c `update_replaces`/`update_keeps`): заменяются только
  `addon.so`, `icon.png`, `README.txt`, `assets/**`; любой другой файл пишется лишь если его
  нет. Поэтому `addon.json`, `settings.ini` (yandex везёт свой с ключами), `token.txt`,
  сессии, `*.tsv`, `cache/`, `saves/` переживают апдейт; сохранения gravity —
  `Addons/gravity/saves/` (platform/canvas.cpp), в архив не входят; gearboy — `Games/Saves`
  вне аддона. Удаление по-прежнему сносит папку целиком.

## CI and releases: only what changed, one tag per addon (2026-11-16)

- `tools/changed_addons.py` maps a commit range (push/PR), the tag, or the
  `workflow_dispatch` inputs to addon ids; `common/`, `sonix-player` and
  `Makefile` in the diff mean the whole `ADDON_IDS` whitelist. `any=false` skips
  the build job entirely, so a docs-only push compiles nothing.
- Tags are per addon: `<id>-v<semver>` (`dino-v0.2.0`) builds and releases that
  one addon. Version-only tags (`0.0.7`) still release the whole whitelist; any
  other tag (including `store`) releases nothing. Tags are created by hand — the
  agent cannot push.
- A release carries `<id>.zip` plus `<id>.json` (`tools/release_zip.py`, same as
  `make release`: title, section, version, zip size/`sha256`, `addon.so`
  `sha256`). `tools/publish_index.py` merges the newest fragment per addon into
  `index.json` in the release tagged `store`; the store fetches it directly at
  `https://github.com/<owner>/<name>/releases/download/store/index.json`.
- `gh` is not installed on this machine, so `publish_index.py` was checked only
  for syntax and arguments here; the CI has `gh`.
- Store slowness had two causes, both fixed: the page downloaded every release
  zip (1 MB/s card pacing) just to read `addon.json`, and it re-hashed each
  hand-installed `addon.so` from the card on every list rebuild. The catalogue
  removes the downloads; `cache/local.tsv` memoises `sha256` by size+mtime.
- Store additions all live in `addonstore.c`: Search and "Add repository" share
  one screen and one keyboard (`entry_mode`), "Update all" builds an id plan on
  the UI thread (the store's own release last) and the worker walks it, records
  are written on the UI thread in `poll_cb`.
- `AS_MAX` stays 32 and the cache/record text buffers are `static`, not stack:
  the model is ~30 KB of BSS already and the interface thread's stack is not the
  place for 30 KB of text.
- `addonstore/tools/run_store_test.sh` now also covers `as_matches`, repository
  add/remove/normalisation, `as_index_parse`, a catalogue fetched through
  `stub_net.c` (`AS_TEST_INDEX`), and the local fingerprint cache.
- Old store builds (0.0.x) cannot follow per-addon tags: they read
  `releases?per_page=1`, so they show only the newest release's addon, and once
  the `store` catalogue release exists (it has no `.zip`) they show no published
  addons at all. Installed rows, delete and README-from-card keep working. The
  migration order that lets them self-update: tag `addonstore-vX` while the
  index job is held back, then run it with `workflow_dispatch -f index=true`.
- The API fallback (`as_fetch_releases`) reads `releases?per_page=100` and takes
  the newest release that carries each id, so a missing or deleted catalogue
  degrades to the old slow path instead of a one-addon list.
- A compatibility release tagged `latest` is recreated last (`tools/rolling_release.py`,
  job `latest`): every current zip is downloaded from its own release and
  re-uploaded **byte for byte**, so size and sha256 do not change and old store
  builds (which read only the newest release) are not offered phantom updates.
  It costs transfer, not build time; `vars.ROLLING_RELEASE=off` disables it.
- The catalogue (`publish_index.py`) and the new store's API fallback both skip
  the `store` and `latest` tags, so the copy never becomes an addon's release.
- Build and release are separate lists: every addon compiles when it changes,
  `RELEASE_ADDONS` gates pack/release. `piped`, `zvuk`, `tidal`, `spotify`
  compile but are never packed, and a tag for one fails the `changes` job.
- A per-addon tag must carry the same number as `"version"` in that addon's
  `addon.json`: `release_zip.py --expect-version` fails before writing anything.
  Locally the same check is `make release ADDON_IDS=<id> VERSION=<ver>`.
- The store now shows an installed addon's version from `installed.tsv`, not from
  the card's `addon.json`: updates never rewrite the manifest, so the file's
  string goes stale.

## quiz: the deck and the round worker share a life (2026-11-16)

`quiz/quiz.c` builds a shuffled index deck and walks it in a detached worker.
The deck is only ever touched by the worker, and `free_deck()` must not run
under one: `invalidate_pool()` marks it dirty and the last worker out frees it
(`round_enter`/`round_leave`); `stop()` ends with `round_wait("stop")` and
returns false when a worker is still inside the library. Do not "simplify" the
deck back to a file-scope array freed by the UI thread — that was the crash.
- Pushing to the player: it is reachable over `adb`, the card is `/mnt/sd_0`
  (`/mnt/sd_0/Addons/<id>`), and the player's log is
  `/mnt/sd_0/.local/sonix_player.log` (`grep -a "addon:"`). No restart is needed
  after copying a library: `slot_files_current()` is checked when the tile is
  tapped, so the new `.so` runs then — the log says `changed on the card,
  reloading`. Keep `settings.ini` when overwriting an install.

## quiz: records are a table, and the addon's store grew for it (2026-11-17)

`quiz` keeps one best per mode x (difficulty the run was played on), 12 keys:
`b_sv_*`, `b_en_*`, `b_td_*` with the last letter `n`/`e`/`m`/`h` (track-album,
easy, medium, hard). That pushed `common/store.h` `STORE_KEYS` from 16 to 32 —
every addon's `store_t` grew by about 5 KB, so do not shrink it back without
moving the records somewhere else. The two Survival variants (lives and points)
were merged into one mode on 2026-11-17; the old `b_sp_*` keys are folded into
`b_sv_*` as the higher of the two per bucket and cleared at load (the legacy
`best_survival_score` / `best_endless_streak` / `best_timed_score` still migrate
into the `_n` bucket, written back at once — a load that only migrated used to
lose them).

## quiz: Survival is one mode now (2026-11-17)

There is no "lives or points" choice any more. Survival keeps both: a hit is
`answer_points()` (+10 down to +1 by the snippet second), any miss costs a heart
— a wrong answer `POINTS_WRONG` and the round moves on, silence
`POINTS_TIMEOUT`, Skip (`ANSWER_SKIPPED`) no points. The answer window is
`SNIPPET_MS` (12 s); the run ends when `lives_left` reaches 0 and the points are
the score. `finish_answer()` takes the two non-answer paths as `which == -1`
(timeout) and `-2` (skip) — any positive `which` is a pick.
Healing: `heal_rounds` counts Survival rounds, `heal_perfect` counts hits worth
more than `HEAL_MIN_POINTS` in a row; on every tenth round the hearts are refilled
(`lives_left = cfg_lives()` after ten perfect, otherwise +1), and never on the
round that kills the run. The counter is updated for *both* outcomes, outside the
miss branch of `finish_answer()` — it lived inside it once and no correct answer
ever counted (fixed 2026-11-18, "сердечки не восстанавливаются").

## quiz: credits, the artist round and the skip row (2026-11-17)

- `quiz_track_t.credits` holds the raw MEDIA_TABLE artist tag. In the artist
  round `artist` is overwritten with the split name that is the answer, so the
  preview (`show_preview`) reads `credits` to show every author the tag names.
- Artist-round distractors are rejected when `artisttag_credit()` says the name is
  credited on the correct track (pass 0 only, relaxed pass and `force_relaxed`
  may still use them). Without this, a guest of "A; B" sat next to A as a wrong
  option and looked like a frequent guest question, especially on Easy.
- Choice labels get an explicit pixel width: `lv_pct(100)` inside the button did
  not cut long titles with `LV_LABEL_LONG_DOT` on the device.
- Skip is a full-width row created *after* the four choices (child order is the
  layout order in the page's flex column), with the word and a broken-heart
  sprite (`quiz/assets/skip_heart.png`, same `HEART_PX` as a life, its own `dsc`
  so the lives row keeps whole hearts; falls back to `heart_empty.png`). The
  sprite is the owner's own drawing (`~/drawing.png`, 2026-11-18), 64x64
  white-on-transparent with the heart's bbox -- used byte for byte, never
  regenerated. The heart is tinted in `theme_cb` at full opacity, not the 40% of
  a spent life.
- The player notices a changed addon by `addon.so` and `addon.json` only
  (`slot_files_current()`): replacing a file under `assets/` changes nothing
  until the `.so` is pushed again or the player restarts, because the sprite is
  decoded once in `init()`.

## files: the firmware's file manager as an addon (2026-11-26)

- `files/` is a copy of `src/gui/library/{filespage,imageview,textview}.*` with
  one addition: a tap on `EXT_AUDIO`/`EXT_AUDIOBOOK` does
  `player_play_file(path); switch_screen(player_screen)` — the music browser's
  own path, so the queue is the folder. The firmware's tile stays; the addon
  asks for `order: 4` on More, right after it. Not in `RELEASE_ADDONS` until a
  device run.
- Entry points are renamed (`files_page_init`, `files_image_open`,
  `files_text_open`, `files_*_screen`) because the **host** player is linked
  `-rdynamic`; with the original names the addon binds to the player's copies
  and silently runs the firmware page (no audio branch, no stop half). The
  device player exports only `exports.list`, so it cannot happen there — but a
  host test only means something with the new names.
- The stop half: copy/move worker is cancellable between 64 KB chunks and posts
  nothing once `filespage_shutdown()` sets the flag; the picture decoder gets
  five seconds, the copy two. Both return false through `stop()` when they do
  not make it — the shell deletes the screens either way, so the flag must come
  before the last `gui_post`, not just before `return`. Popover and confirm are
  closed in stop: both hold callbacks into the library.
- Host run with the simulator: card `/tmp/opencode/sd-files`, language dir is
  `sonix-packer/assets/BLAZE/usr/resource/sonix/language` (V3ANALOG ships no
  `language/`, and without `English.ini` the interface shows raw tags). The
  date/time panel appears on every run because `settimeofday` is EPERM here;
  drag up and Confirm (160 437).
- Verified on the host: tile on More, page, picture viewer, text viewer, and a
  tap on `track.ogg` reaching Now Playing (`audio: play requested`). Sound
  cannot be checked there (no ALSA); copy/move/delete cannot either, the
  simulator card is reported read-only.
- Metadata on Now Playing comes from the file's own tags (`metadata_read()` in
  `device_state.c`), not from `library.db`, so a tap in the addon shows tags for
  any file on the card even outside the scanned folders. An untagged file (the
  first test was `sfx_wing.ogg`) falls back to the file name and shows no
  artist: `tagged.ogg` with title/artist tags proves the path.

## Survey of the sonix firmware forks: what to take into addons (2026-12-06)

Same tree as ours (`sonix-player/src/...`), the HiBy R1/R3 Pro II players:
`Tartarus6/sonix-player` is the **upstream baseline** (nothing to take from it --
its features reach us by backporting the player, not as addons). Live forks with
their own work:

- `hkhrithik007/Rage-os` -- the `sx` UI redesign (`gui/shell/sx_*`), **iPod
  mode** (`gui/nowplaying/ipodmode.c`, a full iPad-classic skin: 300 px click
  wheel, LCD panel, coverflow, menu), **ListenBrainz** scrobbling,
  `nowplaying/visualiser.*` + `system/audio/visualiser_audio.*`,
  `library/statspage*` listening stats, `nowplaying/{ipodmode,queueundo,
  npicons,btline,historypage}`, `net/{crypto,openssl_runtime}`.
- `josephmalam/sonix-visualiser` (fork of Tartarus6) -- **3D radio globe**
  (`gui/streaming/{globe,radio_globe}.c`, `globe_mesh.h`, `radio_geodata.h`:
  stations by country on a sphere), visualiser, `shell/{stopwatch,tileorder}`,
  `system/image/webp_signature.h`, stats.
- `bidhata/bidhata-sonix-h1` (R1+R3 II) -- **video player**
  (`system/video/*` + `gui/video/*`: own thread, RGB565 frames via `gui_post`,
  the gravity/gearboy pattern; device-measured MPEG-4 800x450@30fps, H.264 only
  ~480x270), **VU meter / spectrum** (`gui/nowplaying/vumeter.*` +
  `system/audio/levelmeter.*`, needs the player to export a level tap),
  **games `hopper` and `tower`** (`gui/hopper`, `gui/tower`, + `gamesound`),
  **SACD-ISO/DST (DSD)** (`decode/sacd_iso`, `dst_decoder` -- core, not addon),
  device tools `cardtest`/`fatcheck`/`usbwake`, accent/card settings pages.

Not the player: `carmine-bin/tempotec-v3-blaze-mod` (LDAC receiver + HiBy UI for
the **stock** Blaze firmware, binary patches), `Givemegitpls/Tempotec-V3` (RE
toolkit), `mykbas/tempotec-v1-mod` (docs only), `hiby-modding/hiby-custom-kernel`.

**Rule from the owner (2026-12-06): when a feature is taken from a fork into an
addon, credit the source in the addon's own README.txt and in the place the
project documents it (docs/ADDONS.md / README).** The owner's picks to start
with: **iPod mode**, the **games**, the **video player** (the 3D globe only if
it reads well once drawn; ListenBrainz was not chosen over these).

## Blaze upstream is not this fork's tree (2026-11-26)

`carmine-bin/sonix-player-tempotec-v3-blaze`, branch `blaze-port`, HEAD
`e231939` (19.11.2026, "1.3.0.7-blaze"). It has **no addon system**
(`dlopen` is only in TLS/decoders), keeps services and games compiled in, and
scales the interface at run time (`ui_px`, model table keyed on device-name).
This fork's merge base with it is `aea4ce3` (16.09.2026); ~487 commits are
reachable only from blaze, and `git diff --stat <fork> blaze-port -- sonix-player/src`
is 372 files / +66k / -180k, the removals being the services and games this fork
moved into addons. Do not assume a `BOARD=` branch is enough to put the addon
loader on current blaze. The local submodule checkout is `a4807a0` (15.11) while
its `origin/main` is `9b3d2d8` (24.11) -- fetch before reading "current" state.

## Cassette: the label's tape never winds (2026-12-01)

`cassette/cpage.c` computes the remaining-tape fraction in `poll_cb()` and then
throws it away (`(void)left;`) — `anim_cb()` only turns the two hub sprites. The
wound packs are baked into the static `assets/overlay.png`, so the README's
"the wound tape moves from one hub to the other" is not implemented; only the
hubs turn. A Cassette that does wind is `josephmalam/sonix-visualiser`
(`cassette_wind()`: radius from wound area, `sqrt(core² + progress·tape²)`),
drawn procedurally rather than from sprites.

## Иконка «Проводника»: какая из двух PNG родная (2026-12-06)

Плитку файлового менеджера в прошивке рисует `icon_menu_file_explorer` —
это `assets/icons/file-explorer.png` (140x140, `svg_to_lvgl.py:480`, в
`icons.c` 112 px, в `icons_small.c` 74 px; тайл на странице «Ещё»,
`morepage.c`, `build_entries()`, метка `file_explorer`). Не путать с
`assets/icons/explorer.png` — он у плитки `browse` на странице музыки
(`music.c`, `MUSIC_TILE_BROWSE`). Аддону `files` нужна байтовая копия
именно `file-explorer.png`: нарисованная `tools/make_icon.py` плитка даёт
тот же мотив «папка с листом», но другой оттенок и геометрию, и рядом с
встроенной плиткой видна как чужая.

## Встроенный «Проводник» умеет и картинки, и текст (2026-12-06)

Отличие аддона `files` от встроенной страницы — **только** ветка аудио: тап
по треку (`player_play_file()` + `switch_screen(player_screen)`). Просмотр
картинок и текста есть в самой прошивке (`filespage.c`, `textview_open()` /
`imageview_open()`, коммит `65e0c5a`, 15.10.2026 «…image viewer…»; в
`origin/main` `9b3d2d8` файл тот же). Не приписывать аддону превью картинок.

## ipod: a page taken from Rage-os (2026-12-06)

`ipod/` is `hkhrithik007/Rage-os` `sonix-player/src/gui/nowplaying/ipodmode.{c,h}`
(GPL-3.0), ported as a page. `ipod_page_build(cfg)` builds the screen and returns
it (no `switch_screen`; the shell switches); the menus are reset on every entry in
`ipod_page_enter()`, called from `LV_EVENT_SCREEN_LOADED`; `ipod_page_stop()`
deletes the two timers with `power_forget_timer()` + `lv_timer_delete`, releases
the sleeve and forgets every pointer into the screen. No threads.

Two things the player does not hand an addon, both found by the undefined-symbol
diff, not by a build failure:
- `font_ui_20_bold` / `font_ui_24_bold` exist in `fonts.c`/`fonts.h` but are **not**
  on `exports.list` (only `font_ui_36_bold` bold is). Use `font_ui_20`/`font_ui_24`.
- `COVERLOADER_IPOD_BASE`/`COUNT` are Rage-os's grown pool (`COVERLOADER_SLOTS`
  229). This fork keeps 108, so Cover Flow borrows `COVERLOADER_COVERFLOW_BASE`
  ..+5 (6 slots): the album carousel and this page are never on screen together.
- The only Rage-os shell coupling is one `sx_mini_hide_on_screen()` call; dropped,
  the page hides the topbar from SCREEN_LOADED and the LCD tap leaves via
  `back_btn_cb(NULL)`.

Host run: `make host ADDON_IDS=ipod`, card `/tmp/opencode/sd`. With only this
addon the tile is on More at (92,399) (last row, first column). On the click
wheel a drag is a rotation (positive travel scrolls down; the top of the ring is
MENU, the centre selects, left/right are prev/next, the bottom is play/pause),
and a tap on the LCD leaves. An empty library shows "No albums"/"No items".
`pkill -f sonix_player_host` kills the shell running it (the pattern is in argv);
use `pkill -f '[s]onix_player_host'`.

## piped: современный инстанс отдаёт DASH, а плеер его не играет (2026-12-06)

Проверено на ответах API и на скачанном файле, не по догадкам:

- Современный Piped-бэкенд отдаёт **раздельные** дорожки: непустой
  `audioStreams` (`audio/mp4`, itag 139/140), видео — только `videoOnly`.
  Прогрессивного `itag 18` в ответе **нет вовсе**. Прежняя примета «есть
  itag 18» — про старые сборки; закладываться на неё нельзя.
- Аудио из `audioStreams` — **фрагментированный MP4**: `ftyp`, маленький
  `moov` без таблиц сэмплов, `sidx`, дальше пары `moof`/`mdat`. `ffprobe`
  видит HE-AAC 44.1 кГц, длительность честная.
- `mp4.c` в плеере понимает только обычный `moov`+`mdat` (`stts/stsz/stco`),
  поэтому на таком файле пишет `is not an MP4 with audio we know how to play`
  и `Audio: Failed to open decoder` — очередь встаёт на паузу без ошибки на
  экране. fMP4 в плеере нет; чтобы piped заиграл на современном инстансе,
  нужна правка `src/system/decode/mp4.c` (moof/traf/trun), ~250-350 строк.
- `pgw_track()` берёт первый `audio/mp4` из `audioStreams`, то есть 139
  (48 кбит), хотя рядом 140 (128 кбит). Правильный выбор — максимальный
  битрейт среди `audio/mp4`, `itag 18` — только если аудио-дорожек нет.
- Обложки: прокси инстанса отдаёт **`image/webp`** (`/vi_webp/...`), в том
  числе на запрос `.jpg`. Плеер декодирует JPEG/PNG/GIF; `LV_USE_LIBWEBP`
  выключен, libwebp в тулчейне нет. `pplay.c:fetch_cover()` поэтому выбрасывает
  картинку, и `<id>.jpg` рядом с треком не появляется — на странице
  воспроизведения обложки нет. Лечится только libwebp в тулчейне + кандидаты
  в `albumart`/`cover`, либо конвертацией на стороне инстанса.
- Публичные инстансы: `/healthcheck` жив у единиц, играбельного потока не
  отдаёт почти никто (bot-check 500, honeypot-текст, мёртвые домены). Аддон
  вне `RELEASE_ADDONS` и остаётся таковым.

Следствие для аддона: `audioStreams` приоритетнее `itag 18` — это верно; но
без fMP4 в плеере проигрывание невозможно, поэтому сейчас piped не играет
никакой современный инстанс, включая self-hosted.

## piped: список сохранённых адресов и 206 в http-слое (2026-12-06)

- В аддоне сделан список адресов: `saved_1..saved_8` в `Addons/piped/settings.ini`
  (`common/store`), строки на странице Instance выше встроенных, «Forget» по
  долгому нажатию (popover), снятие выбранного возвращает Automatic.
  `pgw_pinned()` показывает в подписи главной то, что закреплено, а не только
  последний ответивший. Закрепление без записи в список при загрузке миграцией
  переезжает в `saved_N`.
- Причина «качается, но не играет» на прокси: медиа-прокси отвечает
  `206 Partial Content` с `Content-Range: bytes 0-...` на весь файл (диапазон
  зашит в URL, а не в заголовок). `stream_open_once()` в
  `src/system/net/http.c` пускал только `status == 200`, поэтому
  `http_stream_open()` возвращал false, `pplay` удалял `.mp4` и `.part` и
  молчал. Правка (принимать 206, если `Content-Range` начинается с нуля)
  сделана в дереве плеера и ждёт коммита; на устройстве проверено — файл
  скачивается.
- Wi-Fi парковка — не баг: `park_radios_if_idle()` выключает радио только при
  погашенном экране и когда `wifi_in_use()` ложно. Яндекс держит Wi-Fi через
  `radio_is_playing()` (играет через `radio_play()`); piped идёт файловой
  очередью, и его держит `service_owns()` по `owns_paths` из манифеста. Пока
  трек падал на декодере, «ничего не играет» было правдой, и парковка через
  60 с срабатывала законно.

## ipod: layout, theme, covers, and how to test covers on the host (2026-12-06)

Owner feedback after the first port: layout had a strip on the right and covers
were wrong; wants the iPod body gone (wheel only) and the LCD to follow a dark
theme; and the addon belongs on the Music page.

- **Layout**: Rage-os's `scale_w = min(screen_width, screen_height*480/800)` is
  288 on the 320x480 panel and left 32 px empty while `lv_pct(100)` used 320. Set
  `scale_w = screen_width`: the design's content only reaches ~674 of 800 rows,
  so scaling by width fills the panel and still fits vertically.
- **Body**: deleted `build_lower_shell`/`shell_shade`/`shell_pixels`/`shell_images`
  and the `SHELL_*` macros; the wheel sits on the black screen background.
- **Theme**: the LCD palette comes from `theme_is_dark()` (exported), read in
  `palette_load()` when the page is built. `"unload": "leave"` rebuilds the page
  on every entry, so a theme switch is picked up on the next open — no
  `theme_register_refresh` needed. `[ui] dark_theme` (default **true**) and
  `[ui] amoled` in `device_config.ini` are the keys the simulator/player read.
- **Covers**: `player_cover_image()` returns `&current_cover.dsc`, one address for
  the whole run, so `displayed_art != art` rendered the first sleeve and never
  changed. `art_fingerprint()` (FNV over w/h/stride + every nth byte) drives the
  re-render now — same fix as cassette/cpage.c.
- **Section music**: the manifest's `"section": "music"` is only understood by a
  player new enough to have `ADDON_SECTION_MUSIC`; the Nov-5 `sonix_player_host`
  in the submodule rejects it ("section 'music', which does not exist"). The
  player worktree at `~/Projects/own/tempotec-v3-main-wt/sonix-player` (HEAD
  9592ff9, Dec 1, its own `sonix_player_host`) understands it — test there.

**Testing covers on the host without a device.** The simulator treats a plain
`SONIX_SD_ROOT` directory as a read-only card (`mount_is_writable()` probes the
literal `/mnt/sd_0`) and never scans it. A user namespace fixes that without
root: `unshare -r -m --propagation private bash -c 'mount -t tmpfs tmpfs /mnt;
mkdir -p /mnt/sd_0; mount --bind <card> /mnt/sd_0; ...run sonix_player_host with
SONIX_SD_ROOT=/mnt/sd_0'`. Then the Music page's Scan opens a folder-picker
dialog (Addons/Music/Screenshots checked) and its own **Scan** button (≈232,354
on 320x480) starts the scan. Copy a few tracks from `~/TempotecMusic/library`
into `<card>/Music/`. Cover Flow then shows real sleeves through the same
coverloader the device uses.

## ipod: Settings (theme override + wheel speed), and the battery (2026-12-06)

Owner wants the theme to be a choice (default = inherit the player, plus explicit
Dark and Light) in a **separate Settings item**, and wheel sensitivity too.

- `ipod_page_build()` now takes `const sonix_addon_host_t *host` (needs
  `host->dir`): settings live in `Addons/ipod/settings.ini` via `common/store`
  (`theme` 0/1/2 = System/Dark/Light, `wheel` 0/1/2 = Slow/Normal/Fast).
- Main menu has four rows (Music / Now Playing / Cover Flow / Settings). The
  Settings page is two cycling rows, not three: "Theme: <value>" and
  "Wheel: <value>"; the wheel's centre tap advances the highlighted row.
- Wheel speed is a divisor on the detent arc in `wheel_steps()`:
  `WHEEL_STEP_RADIANS * (1.6 / 1.0 / 0.62)`.
- **A theme change repaints the page in place.** The screen belongs to the shell,
  so only its children are rebuilt: `lv_obj_clean(screen)` then `build_lcd()` /
  `build_wheel()` / `ipod_page_enter()` / reopen Settings. Do it through
  `gui_post()` — `menu_select()` runs inside the wheel's own event, and deleting
  the wheel there is a use-after-free. After the rebuild call
  `topbar_set_hidden(true)` again: the player's status bar comes back otherwise.
- **Battery**: the owner settled on the fill flush against the inner border
  (1 px from the outer edge). A child sits in the parent's *content* area (inside
  the 1 px border), so the fill is `lv_obj_set_pos(fill, 0, 0)`, height
  `scale(15) - 2`, width `(scale(28) - 2) * percent / 100`. The variants the owner
  compared and rejected: 2 px (`pos 1,1`, `-4`), and no border / full body.
