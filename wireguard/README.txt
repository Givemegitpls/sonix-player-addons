WireGuard - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/wireguard/ - addon.json has to sit
  directly in that folder, not a level deeper. The tile appears in Wireless.
  Put your standard wg-quick tunnel configuration at
  <card>/WireGuard/wg0.conf ([Interface] with PrivateKey, Address and
  optional DNS/MTU; [Peer] with PublicKey, Endpoint and optional PresharedKey,
  AllowedIPs, PersistentKeepalive). No keys are created by the addon.

USAGE
  Open Wireless -> WireGuard and turn On / Off on. The addon starts a local
  userspace WireGuard helper and exposes it as SOCKS5 on 127.0.0.1:1080, then
  points the player's HTTP traffic at it. The page shows Stopped, Starting...,
  Restarting..., Running 127.0.0.1:1080, or Error: <reason>, and the config
  path it reads.
  The helper is built with buffers capped for the 57 MB board (8 receive
  packets instead of 128, queue 64/16, SOCKS5 pool 4 KB instead of 256 KB)
  and runs with oom_score_adj=1000: if memory runs out the kernel kills the
  tunnel, not the player. When the helper exits unexpectedly the addon clears
  the proxy at once (fail closed), waits and starts the helper again up to
  three times with growing pauses (2, 5, 10 s), provided MemFree + Cached is
  at least 8 MB, and shows Restarting...; after that it stays in Error with
  the reason. Requires firmware 1.3.4 (commit 6c4c374e) or newer, which
  exports the player's proxy hooks.

LEAVING THE PAGE
  Leaving the page does NOT stop the tunnel or clear the proxy. The addon is
  not unloaded when you go back to the shell or open other addons, so radio,
  podcasts, lyrics, updates and streaming addons keep using the proxy. Reopen
  the page to see the live status. The tunnel stops only when you turn On / Off
  off, when the card leaves the player, or when the player exits.

FILES
  <card>/WireGuard/wg0.conf                    tunnel config (yours, never modified)
  Addons/wireguard/assets/bin/wireproxy        helper binary (built from source)
  Addons/wireguard/assets/bin/licenses/        helper licence and build metadata

SOURCE
  Addon code: this repository (GPL-3.0).
  Helper: windtf/wireproxy, branch master, commit
  e00074911d2e8b23bac6b74703fa1a2b522cff2b (ISC), built from pinned source by
  wireguard/tools/build-helper.py into assets/bin/wireproxy; see NOTICE.md.

WireGuard - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/wireguard/ - addon.json должен лежать
  прямо в этой папке, не уровнем глубже. Плитка появляется в Wireless.
  Конфигурация туннеля в стандартном формате wg-quick кладётся в
  <card>/WireGuard/wg0.conf ([Interface] с PrivateKey, Address и при
  необходимости DNS/MTU; [Peer] с PublicKey, Endpoint и при необходимости
  PresharedKey, AllowedIPs, PersistentKeepalive). Ключи аддон не создаёт.

ИСПОЛЬЗОВАНИЕ
  Откройте Wireless -> WireGuard и включите On / Off. Аддон запускает
  локальный userspace-помощник WireGuard, поднимает SOCKS5 на
  127.0.0.1:1080 и переводит HTTP-трафик плеера на него. На странице виден
  статус: Stopped, Starting..., Restarting..., Running 127.0.0.1:1080 или
  Error: <причина>, а также путь к файлу конфигурации. Помощник собран с
  урезанными буферами под
  57 МБ ОЗУ (8 пакетов за приём вместо 128, очередь 64/16, пул SOCKS5 4 КБ
  вместо 256 КБ) и имеет `oom_score_adj=1000`: при нехватке памяти ядро
  убивает туннель, а не плеер. При неожиданном выходе помощника аддон сразу
  снимает прокси (fail closed), ждёт и пробует запустить помощника снова до
  трёх раз с растущими паузами (2, 5, 10 с), если MemFree + Cached не меньше
  8 МБ, и показывает Restarting...; затем остаётся в Error с причиной. Нужна
  прошивка 1.3.4 (commit 6c4c374e) или новее с экспортируемыми хуками
  прокси плеера.

УХОД СО СТРАНИЦЫ
  Уход со страницы НЕ останавливает туннель и не сбрасывает прокси. Аддон не
  выгружается при возврате в оболочку и открытии других аддонов, поэтому
  радио, подкасты, тексты песен, обновления и стриминговые аддоны продолжают
  ходить через прокси. Откройте страницу снова, чтобы увидеть актуальный
  статус. Туннель останавливается только при выключении On / Off, при
  извлечении карты или при выходе из плеера.

ФАЙЛЫ
  <card>/WireGuard/wg0.conf                    конфигурация туннеля (ваша, не изменяется)
  Addons/wireguard/assets/bin/wireproxy        бинарник помощника (собирается из исходников)
  Addons/wireguard/assets/bin/licenses/        лицензия помощника и метаданные сборки

ИСТОЧНИК
  Код аддона: этот репозиторий (GPL-3.0).
  Помощник: windtf/wireproxy, ветка master, commit
  e00074911d2e8b23bac6b74703fa1a2b522cff2b (ISC), собирается из закреплённых
  исходников скриптом wireguard/tools/build-helper.py в assets/bin/wireproxy;
  см. NOTICE.md.
