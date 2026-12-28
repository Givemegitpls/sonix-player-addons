YouTube - an addon for the Sonix Player (TempoTec V3 Analog, 320x480)

INSTALL
  Copy this folder to <card>/Addons/youtube/ so addon.json sits directly in
  it, not a level deeper. The tile appears in Streaming when the card is read;
  a restart is normally needed only after changing files on the card. Wi-Fi is
  required: the catalogue and audio are fetched directly from YouTube.

USAGE
  Search YouTube for videos, channels or playlists, open a channel's videos or
  a playlist's videos, or try Home and Trending. Tap a video to play its audio
  through the player's normal queue (no video is rendered). The three-dot menu
  on a video row opens Details: title, channel, duration, views, description
  and thumbnail. A tap on a channel or playlist loads its video list.
  The page downloads a track into Addons/youtube/cache/ (writes are paced with
  common/cardpace to protect the card) and remuxes it into Ogg Opus or ADTS
  AAC. Audio goes first: clean page cache is dropped (`drop_caches`), the audio
  request/128 KB prebuffer starts, and only after playback starts (or a
  prefetched audio download begins) are tags and the cover fetched; Ogg Opus
  keeps downloading while it plays (AAC waits for the whole file), so the
  progress bar, tags and covers work as with local music. Only one audio
  download runs at a time and covers are serialized; the cover never delays
  the music. Cached audio is temporary and pruned automatically; the cache is
  also cleared on shutdown and factory reset. Settings (the gear) offers Opus
  70 kbps (default, lighter for slow tunnels), Opus 160 kbps or AAC 128 kbps
  and shows the proxy in use.
  Home also has "Recently played" and "Search history". Recently played lists
  videos whose playback was started from the addon (including auto-advance to
  another queued YouTube track); tapping one bumps it to the top, opens
  Details, and its Play action starts playback (recording it again). Search
  history lists executed searches (trimmed, not every keystroke); tapping a
  query fills the Search page and runs it immediately. Both keep at most 20
  entries (deduped, newest first) and each screen has a trash-button Clear
  action (empty state text when there is nothing). History is in
  Addons/youtube/history.dat, separate from cache/.

PROXY
  There is no per-addon proxy setting. Every HTTP(S) request in the player and
  its addons uses the player's global proxy when one is active (set by any
  proxy/VPN addon) and goes directly when no proxy is active. Turning the
  proxy addon off clears that global proxy: the key indicator disappears and
  YouTube (like every other network feature) goes direct. An old
  `proxy = ...` line in <card>/Addons/youtube/settings.ini is ignored. The
  manifest is a service ("service": true), and the player never unloads a
  service on leaving its page even though "unload": "leave" is present in
  addon.json: once opened the library stays loaded until the card leaves or
  its files change.

FILES
  Addons/youtube/settings.ini   quality, hl, gl, player_clients
  Addons/youtube/history.dat    Recently played + Search history (max 20 each,
                                percent-encoded fields, atomic tmp+rename;
                                not in cache/, survives restarts/cache clears;
                                Clear button removes one history)
  Addons/youtube/cache/         temporary downloaded audio, tags and covers
                                (declared as cache_path/owns_paths)
  addon.json has "service": true; the service table exposes the cache hooks
  (cache_dir, owns_path, track_id, downloading, network_wanted, clear_on_exit,
  wipe). There are no account hooks, badge or open_album: the addon is
  anonymous only.

LIMITS
  This speaks YouTube's unofficial InnerTube API directly in C, with no Piped
  server and no helper binary. Catalogue requests use the WEB client; audio
  URLs come from the mobile player clients listed in settings.ini
  (visionos, visionos_102, ios, android_vr_old, android_vr by default), which
  returned direct audio-only URLs for itag 251 (Opus/WebM) and 140 (AAC/fMP4)
  in live tests in December 2026.
  There is no JavaScript engine on this device: streams that only come as
  signatureCipher (obfuscated `s`) are refused with a clear message, and an
  `n` throttling parameter is not deobfuscated (a URL without `n` is preferred
  and used URLs are reported in the log). No BotGuard/poToken can be generated
  on the device; if YouTube refuses playback with a bot/sign-in check the page
  says "YouTube refused playback (bot check)". Some googlevideo URLs refuse a
  bounded 256 KB Range GETs right from the start, logging each request's HTTP
  status and short error body. This avoids googlevideo throttling or cutting a
  long full-range response (measured 2-3 KB/s on a full-range stream versus
  ~76 KB/s on the same URL's Range chunks) and the first chunk covers the
  Opus prebuffer without waiting for a long stream. If the URL refuses ranges
  (403/429), the addon asks for a fresh player response
  from the next configured player client (two rounds over the client list);
  if every client is refused the page reports "YouTube refused playback (bot
  check)", and the failed download is not played or added to Recently played.
  android_vr URLs in host probes refused ranges past about 768 KB-1 MB, so it
  is last in the default order.
  Opus playback starts while the file is still downloading: after a 128 KB
  prebuffer (~16 s of 70 kbps audio) `ytcache_start()` hands the growing Ogg
  Opus to the player, whose Opus decoder (this player build) reads it through
  `growfile` and takes the duration from the sidecar `.tags` (`duration=`).
  The download continues on its own thread and the cache finishes before the
  track ends at normal tunnel speeds. AAC has no growing reader in the player,
  so it still waits for the whole file. Growing Opus is non-seekable while it
  downloads (seek is ignored rather than corrupting the position); a track
  already complete is seekable. Very long videos therefore stream like radio
  instead of waiting for the whole file. Auto-advance recording covers the
  queue's own next/prev transitions into another queued YouTube track; a track
  started outside this addon's queue is not detected.
  History files are plain text (no secrets) and the addon keeps its own copy
  in memory; corrupt/truncated lines are ignored on load.
  Home and Trending are implemented against the same InnerTube endpoints
  (FEwhat_to_watch, FEtrending) but YouTube currently answers anonymous home
  with "Your YouTube history is off" and Trending with HTTP 400 for the tested
  proxy region; the page shows that message. Signed-in accounts, favourites,
  playlists editing, comments, live streams and video rendering are not
  included. Audio is remuxed only for the AAC and Opus adaptive formats.

SOURCE
  Original C InnerTube client and pages for this addon (GPL-3.0), adapted from
  the youtubemusic addon in this tree (trianayulianto/sonix-ap80 main
  be54bfd15e356512c387aefed83d00f074f52f0a) and using request/response shapes
  from libre-tube/NewPipeExtractor commit
  894ae973d29b7c26502c72834bad636a72e345ca (GPL-3.0); see NOTICE.md for the
  per-file list and adaptations. The remuxers mp4adts.c and webmogg.c came
  through the youtubemusic addon from the same fork. No YouTube or Piped
  artwork is included; icon.png is supplied by the packager.

YouTube - аддон для Sonix Player (TempoTec V3 Analog, 320x480)

УСТАНОВКА
  Скопируйте эту папку в <card>/Addons/youtube/ так, чтобы addon.json лежал
  прямо в ней, не уровнем глубже. Плитка появляется в Streaming, когда карта
  прочитана; перезапуск обычно нужен только после изменения файлов на карте.
  Нужен Wi-Fi: каталог и звук загружаются напрямую из YouTube.

ИСПОЛЬЗОВАНИЕ
  Ищите на YouTube видео, каналы или плейлисты, открывайте видео канала или
  плейлиста, пробуйте Home и Trending. Нажатие на видео запускает только его
  звук через обычную очередь плеера (видео не отображается). Меню из трёх
  точек в строке видео открывает Details: название, канал, длительность,
  просмотры, описание и обложку. Нажатие на канал или плейлист открывает
  список его видео. Страница скачивает трек в Addons/youtube/cache/ (запись
  на карту ограничена через common/cardpace) и переупаковывает его в Ogg Opus
  или ADTS AAC. Сначала звук: сбрасывается чистый page cache (`drop_caches`),
  запускается загрузка аудио/128 КБ prebuffer, и только после начала
  воспроизведения (или старта фоновой загрузки следующего трека) пишутся теги
  и качается обложка; Ogg Opus докачивается во время воспроизведения (AAC ждёт
  полный файл), поэтому прогресс, теги и обложки работают как у локальной
  музыки. Одновременно идёт только одна загрузка аудио, обложки
  сериализованы, и обложка никогда не задерживает музыку. Кеш временный и
  вытесняется автоматически; он также очищается при выключении и сбросе к
  заводским настройкам. В настройках (шестерёнка) выбирается качество Opus
  70 кбит/с (по умолчанию, легче для медленных туннелей), Opus 160 кбит/с или
  AAC 128 кбит/с и показан используемый прокси.
  На главной странице также есть "Recently played" и "Search history".
  Recently played хранит видео, воспроизведение которых начато из аддона
  (включая автопереход к следующему видео очереди YouTube); нажатие
  поднимает запись наверх, открывает Details, а кнопка Play запускает
  воспроизведение (с очередным обновлением записи). Search history хранит
  выполненные поисковые запросы (обрезанные, не каждое нажатие клавиши);
  нажатие на запрос заполняет страницу Search и сразу запускает поиск. В
  каждом списке не более 20 записей (без дублей, новые сверху), у каждого
  экрана есть кнопка Clear с корзиной (и текст пустого состояния). История
  лежит в Addons/youtube/history.dat, отдельно от cache/.

ПРОКСИ
  Своего прокси у аддона нет. Все HTTP(S)-запросы плеера и аддонов идут через
  глобальный прокси плеера, когда он активен (его ставит любой прокси/VPN
  аддон), и напрямую, когда прокси не активен. Выключение прокси-аддона
  очищает этот глобальный прокси: индикатор ключа пропадает, и YouTube (как и
  остальные сетевые функции) идёт напрямую. Старая строка `proxy = ...` в
  <card>/Addons/youtube/settings.ini игнорируется. В манифесте
  "service": true, а сервисные аддоны плеер не выгружает при уходе со
  страницы даже при наличии "unload": "leave": после первого открытия
  библиотека остаётся загруженной, пока карта не извлечена или её файлы не
  изменились.

ФАЙЛЫ
  Addons/youtube/settings.ini   quality, hl, gl, player_clients
  Addons/youtube/history.dat    Recently played + Search history (до 20 каждой,
                                поля в percent-кодировке, атомарная запись
                                tmp+rename; не в cache/, переживает перезапуск
                                и очистку кеша; Clear очищает один список)
  Addons/youtube/cache/         временный звук, теги и обложки
                                (указан в cache_path/owns_paths)
  В addon.json стоит "service": true; таблица сервиса отдаёт хуки кеша
  (cache_dir, owns_path, track_id, downloading, network_wanted, clear_on_exit,
  wipe). Хуков аккаунта, значка и open_album нет: аддон работает анонимно.

ОГРАНИЧЕНИЯ
  Аддон обращается к неофициальному InnerTube API YouTube напрямую из C, без
  сервера Piped и без вспомогательного бинарника. Каталог запрашивается
  клиентом WEB; ссылки на звук дают мобильные клиенты-плееры из settings.ini
  (по умолчанию visionos, visionos_102, ios, android_vr_old, android_vr),
  которые в проверках декабря 2026 года возвращали прямые аудио-ссылки для
  itag 251 (Opus/WebM) и 140 (AAC/fMP4).
  На устройстве нет движка JavaScript: потоки только с signatureCipher
  (запутанный `s`) отклоняются с понятным сообщением, а параметр ускорения
  `n` не деобфусцируется (предпочитается ссылка без `n`, использованные
  ссылки отмечаются в логе). Сгенерировать BotGuard/poToken на устройстве
  нельзя; если YouTube отказывает в воспроизведении из-за проверки бота или
  входа, страница пишет "YouTube refused playback (bot check)". Часть ссылок
  googlevideo отклоняет один запрос всего диапазона с HTTP 403, но принимает
  запросы меньшими диапазонами; тогда загрузчик проверяет последний байт и
  сразу идут ограниченные Range GET по 256 КБ, записывая в лог HTTP-статус
  и короткое тело ошибки каждого запроса. Это обходит троттлинг/обрыв
  длинного полнодиапазонного ответа googlevideo (замер: 2–3 КБ/с на
  full-range потоке против ~76 КБ/с на Range-кусках того же URL), а первый
  кусок покрывает prebuffer Opus без ожидания длинного потока. Если ссылка не
  отдаёт диапазоны (403/429), аддон запрашивает новую ссылку у следующего
  клиента-плеера из настроек (два круга по списку); если все клиенты
  отказали, страница пишет "YouTube refused playback (bot check)", а
  неудавшаяся загрузка не играет и не попадает в Recently played. Ссылки
  android_vr в проверках на хосте отклоняли диапазоны после ~768 КБ–1 МБ,
  поэтому этот клиент последний.
  Воспроизведение Opus начинается, пока файл ещё скачивается: после 128 КБ
  prebuffer (~16 с звука 70 кбит/с) `ytcache_start()` отдаёт растущий Ogg Opus
  плееру, чей декодер Opus (в этой сборке плеера) читает его через `growfile`,
  а длительность берёт из sidecar-тегов (`.tags`, `duration=`). Загрузка идёт
  в отдельном потоке и при нормальной скорости туннеля кэш успевает дописаться
  до конца трека. У AAC растущего чтения в плеере нет, поэтому он по-прежнему
  ждёт полный файл. Растущий Opus не поддерживает seek, пока качается (seek
  игнорируется, а не сбивает позицию); полностью скачанный трек — умеет.
  Длинные ролики поэтому играют как радио, без ожидания всего файла. Запись
  при автопереходе охватывает переходы очереди вперёд/назад в другое видео
  YouTube из этой очереди; трек, запущенный вне очереди аддона, не
  обнаруживается. Файл истории — простой текст без секретов, аддон держит
  копию в памяти; повреждённые/обрезанные строки при загрузке игнорируются.
  Home и Trending реализованы через те же эндпоинты InnerTube
  (FEwhat_to_watch, FEtrending), но сейчас YouTube отвечает анонимному Home
  «Your YouTube history is off», а Trending — HTTP 400 для проверенного
  региона прокси; страница показывает это сообщение. Аккаунты со входом,
  избранное, редактирование плейлистов, комментарии, прямые трансляции и
  отображение видео не входят. Переупаковка сделана только для адаптивных
  форматов AAC и Opus.

ИСТОЧНИК
  Оригинальный C-клиент InnerTube и страницы этого аддона (GPL-3.0),
  адаптированные из аддона youtubemusic этого дерева
  (trianayulianto/sonix-ap80 main
  be54bfd15e356512c387aefed83d00f074f52f0a), с формами запросов/ответов из
  libre-tube/NewPipeExtractor коммит
  894ae973d29b7c26502c72834bad636a72e345ca (GPL-3.0); список файлов и
  правок — в NOTICE.md. Ремуксеры mp4adts.c и webmogg.c пришли через аддон
  youtubemusic из того же форка. Графика YouTube или Piped не включена;
  icon.png добавляется упаковщиком.
