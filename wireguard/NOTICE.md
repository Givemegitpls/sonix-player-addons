NOTICE — WireGuard addon

Addon code
  wireguard/addon.c, wireguard/wireguard.c, wireguard/wireguard.h,
  wireguard/wgconf.c, wireguard/wgconf.h, wireguard/addon.mk,
  wireguard/tools/build-helper.py and wireguard/tools/test_wgconf.c were
  written for this repository (GPL-3.0). No player or third-party addon source
  was copied into them.

Helper (not committed; built into assets/bin by addon.mk)
  wireproxy — windtf/wireproxy
  Repository: https://github.com/windtf/wireproxy
  Branch: master
  Commit: e00074911d2e8b23bac6b74703fa1a2b522cff2b
  Licence: ISC (Copyright (c) 2026 Tsz Fung Wong <im@windtfw.com>)
  Build: wireguard/tools/build-helper.py checks out the pinned commit into
  build/native-wireguard/src, vendors Go dependencies and builds a static
  linux/mipsle binary with GOMIPS=softfloat (and a host binary for the
  simulator), writes wireguard/assets/bin/wireproxy, copies the upstream
  LICENSE to assets/bin/licenses/wireproxy/LICENSE and records the commit, Go
  version, binary size and sha256 in assets/bin/wireguard-helper-sources.json.
  Small memory patches are applied through Go's -overlay (no module cache is
  modified): wireguard-go IdealBatchSize 128 -> 8 and queue constants 1024 ->
  64/64/16, and wireproxy's go-socks5 buffer pool 256 KB -> 4 KB.
  Go toolchain: uses Go 1.25.x from PATH; if absent (the player's docker image
  has no Go), downloads pinned go1.25.7 (sha256 checked) into
  build/native-wireguard. Go 1.26+ is not used: its crypto/rand pulls a 32 MiB
  FIPS scratch .noptrbss (crypto/internal/fips140/drbg.memory), and on the
  57 MiB device the kernel kills such a binary before main. The build lowers
  wireproxy's go.mod directive from 1.26 to 1.25 (the code itself builds and
  runs unchanged under 1.25.7). Go is a build tool and is not distributed.
  wireproxy's own Go dependencies are fetched at build time by Go using the
  go.sum of the pinned commit (gvisor netstack, wireguard-go, go-socks5,
  go-ini, x/net, ...).

Configuration and secrets
  The user's standard wg-quick file stays at <card>/WireGuard/wg0.conf and is
  never copied or modified. The addon validates it on a worker thread without
  logging key values, and writes a small mode-0600 wrapper config in /tmp
  containing only "WGConfig = <path>" and the local [Socks5] BindAddress
  127.0.0.1:1080; the helper reads the keys directly from wg0.conf. That temp
  file is removed when the helper is up (or on failure/stop). The helper's
  stdin/stdout/stderr go to /dev/null, because wireproxy can quote a malformed
  key in an error message.

Lifecycle
  addon.json has no "unload": "leave": the tunnel and the player's SOCKS5 proxy
  stay active after the page is left, for the player and other addons. Nothing
  is stopped on LV_EVENT_SCREEN_UNLOADED. Only the On / Off toggle and
  sonix_addon_stop_t.stop() (card removed, addon files changed, player exit)
  call http_proxy_clear(), then SIGTERM/SIGKILL and waitpid() the helper, join
  the worker, delete the temp file and drop widget pointers. The page shows the
  live state when reopened. Immediately after fork the worker sets the
  helper's /proc/<pid>/oom_score_adj to 1000, so an OOM kill takes the tunnel
  rather than the player; the existing monitor then clears the proxy and shows
  the error.

Firmware
  The addon calls the player's http_proxy_set(), http_proxy_clear() and
  http_proxy_active() hooks (addon ABI stays 2). They are exported by player
  firmware 1.3.4 commit 6c4c374e and newer; on an older player the library
  fails to dlopen() with an undefined symbol.
