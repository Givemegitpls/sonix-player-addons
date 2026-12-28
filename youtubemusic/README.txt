YouTube Music - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/youtubemusic/ - addon.json has to sit
  directly in that folder, not a level deeper. The tile appears in Streaming
  when the card is read; a restart is normally needed only after changing files
  on the card. Wi-Fi must be connected: the catalogue and the audio are fetched
  from YouTube Music over the network.

USAGE
  No account or key is needed to search, browse New releases, open artists,
  albums and playlists, play tracks, queue a list or start a mix. The page
  downloads each track into Addons/youtubemusic/cache/ (writes paced to protect
  the card), remuxes the fragmented audio into a playable file, starts Ogg Opus
  or FLAC playback as soon as the prebuffer is on the card (AAC has no growing
  reader in the player, so it waits for the whole file) and continues the Opus
  download while it plays, and then writes tags and fetches the cover beside it,
  so seeking, the progress bar, tags and covers work as with local music
  without delaying the music. Audio is fetched as bounded 256 KB Range GETs
  from the start; if a URL refuses a range with HTTP 403/429 the addon asks the
  next configured player client for a fresh URL.
  Settings (the gear) offers audio quality (Opus 160 kbps or AAC 128 kbps).
  Cached tracks are temporary scratch files and are pruned automatically.

SIGN IN (OPTIONAL)
  Signing in is only needed for the account's liked songs, favourite albums and
  personal playlists. Create an OAuth client of the "TV and Limited Input" /
  device-code kind in a Google Cloud project, then put its credentials in
  <card>/Addons/youtubemusic/settings.ini:

    client_id = your_client_id
    client_secret = your_client_secret

  A redirect_uri line may also be present; the device-code flow does not use it.
  Without these two lines the addon stays anonymous and hides the sign-in row;
  nothing else stops working. Tap Sign in, open the address or scan the QR code
  on a phone, and enter the code shown on the player. Tokens are written to
  Addons/youtubemusic/session.ini (mode 0600) and are never logged. No keys or
  secrets are shipped with the addon. Sign out removes the session and the
  cached tracks.

FILES
  Addons/youtubemusic/settings.ini   optional OAuth pair and preferences
                                     (client_id, client_secret, redirect_uri,
                                     quality, gl, hl, cover_size, player_clients,
                                     web_remix_version)
  Addons/youtubemusic/session.ini    saved OAuth tokens (created by sign-in)
  Addons/youtubemusic/cache/         temporary downloaded tracks, tags, covers
                                     (declared as cache_path/owns_paths)

SERVICE BEHAVIOUR
  The manifest declares "service": true with owns_paths/cache_path for
  Addons/youtubemusic/cache/. Once the addon is opened, the player asks its
  sonix_addon_service_entry table about that cache: which files are YouTube
  Music's, the track id of each, whether a download is running and whether the
  network is still wanted (so the device does not sleep or park Wi-Fi during
  playback), and the shutdown/factory-reset cache cleanup. With an account
  signed in, the now-playing star and the track row's "Add to favourites" write
  to YouTube Music through its favourite mirror, and the player's "Add to
  playlist" picker lists the account's playlists (add/create-with). "Show
  album" in the player's track menu opens the album's track list in this
  addon. Signed out or anonymous, the star is off, the playlist picker is empty
  and writes report a failure without crashing. Settings and the session file
  are not part of the cache and are never wiped by the cache hooks. There is no
  badge image: the player's icon set has no YouTube Music mark, so the sleeve
  keeps the cached cover.

LIMITS
  This talks to YouTube Music's unofficial InnerTube interface, which Google
  can change or refuse at any time. Catalogue browsing, search, artist/album/
  playlist/track lists, New releases, mixes, favourites (signed in), playback,
  queue prefetch and sign-in are implemented. Explore carousels/charts pages,
  podcast search and playlist editing are not included in this port. Album
  favourite writes are not supported by the source client. Playback uses the
  plain media URLs of the InnerTube player clients configured in settings.ini;
  a track that Google refuses (bot/PO-token check or region) stays unplayable.
  Audio is fetched with bounded 256 KB closed Range GETs from the start
  (`Range: bytes=start-end`), logging each request's HTTP status and short
  error body. This avoids googlevideo throttling or cutting a long full-range
  response (measured 2-3 KB/s full-range versus ~76 KB/s on Range chunks for
  the same URL), and the first chunk covers the prebuffer without waiting for a
  long stream. If a Range GET answers 403/429 the page requests a fresh player
  response from another configured player client (two rounds over the client
  list); if every client is refused it reports "YouTube refused playback (bot
  check)". The old full-range path is kept behind `YTM_RANGE_FIRST=0`.
  Opus playback starts while the file is still downloading: the player's Opus
  decoder reads the growing Ogg file through `growfile` and takes the duration
  from the sidecar tags. AAC has no growing reader in the player and waits for
  the whole file; DASH FLAC segments stream as the file grows. Downloads check
  for cancellation between bounded Range chunks, and `stop()` waits a bounded
  time for an in-flight chunk (or wakes the fallback full-range stream).
  There is no relay or helper binary in this addon; everything runs on the
  player.

SOURCE
  Ported from trianayulianto/sonix-ap80, branch main, commit
  be54bfd15e356512c387aefed83d00f074f52f0a (identical blobs to the local
  upstream cache ref refs/forks/Fos4ity__sonix-ap80/ap80 at
  36ab20d700d4c28e98c21066047803b8b1cad206), GPL-3.0:
    sonix-player/src/system/streaming/ytm.{c,h}
    sonix-player/src/system/streaming/ytmcache.{c,h}
    sonix-player/src/system/streaming/ytmsync.{c,h}
    sonix-player/src/gui/streaming/ytmpage.{c,h}
    sonix-player/src/system/library/mp4adts.{c,h}
    sonix-player/src/system/library/webmogg.{c,h}
    sonix-player/src/system/library/mp4flac.{c,h}
  Adapted for the addon API: service addon entry table (sonix_addon_service_entry
  via ytmservice.c), listing/registering cache and account hooks for the player,
  addon entry/stop lifecycle, settings/session in Addons/youtubemusic/, cache
  under Addons/youtubemusic/cache/ with common/cardpace pacing, bounded 256 KB
  Range GET downloads with next-client retry on 403/429 (http_stream_wake for
  the fallback full-range stream), listart covers, SC() layout scaling, English
  string fallbacks, and stop() cleanup of threads, timers and player hooks. See
  NOTICE.md for the detailed list.

YouTube Music - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/youtubemusic/ - addon.json должен лежать
  прямо в этой папке, не уровнем глубже. Плитка появляется в Streaming, когда
  карта прочитана; перезапуск обычно нужен только после изменения файлов на
  карте. Wi-Fi должен быть подключён: каталог и звук загружаются из YouTube
  Music по сети.

ИСПОЛЬЗОВАНИЕ
  Для поиска, раздела New releases, открытия исполнителей, альбомов и
  плейлистов, воспроизведения треков, очереди и запуска микса аккаунт и ключи
  не нужны. Страница скачивает трек в Addons/youtubemusic/cache/ (запись на
  карту ограничена по скорости), переупаковывает фрагментированный звук в
  воспроизводимый файл, запускает воспроизведение Ogg Opus или FLAC сразу после
  предзагрузки (AAC в плеере не умеет читать растущий файл, поэтому ждёт
  целиком) и продолжает загрузку Opus во время воспроизведения, а затем пишет
  теги и загружает обложку рядом, поэтому перемотка, прогресс, теги и обложки
  работают как у локальной музыки, не задерживая звук. Звук загружается
  ограниченными Range GET по 256 КБ с самого начала; если ссылка отвечает на
  диапазон HTTP 403/429, аддон запрашивает новую ссылку у следующего клиента
  из настроенных. В настройках (шестерёнка) выбирается качество звука (Opus
  160 кбит/с или AAC 128 кбит/с). Кешированные треки — временные и вытесняются
  автоматически.

ВХОД (НЕОБЯЗАТЕЛЬНО)
  Вход нужен только для любимых треков, альбомов и личных плейлистов аккаунта.
  Создайте OAuth-клиент типа "TV and Limited Input" / device-code в проекте
  Google Cloud и впишите его данные в <card>/Addons/youtubemusic/settings.ini:

    client_id = ваш_client_id
    client_secret = ваш_client_secret

  Строка redirect_uri тоже может присутствовать; поток device-code её не
  использует. Без этих двух строк аддон работает анонимно и прячет строку
  входа; остальное продолжает работать. Нажмите Sign in, откройте адрес или
  отсканируйте QR-код на телефоне и введите код, показанный на плеере. Токены
  сохраняются в Addons/youtubemusic/session.ini (права 0600) и никогда не
  пишутся в лог. Ключи и секреты в аддон не встроены. Выход удаляет сессию и
  кешированные треки.

ФАЙЛЫ
  Addons/youtubemusic/settings.ini   необязательная OAuth-пара и настройки
                                     (client_id, client_secret, redirect_uri,
                                     quality, gl, hl, cover_size,
                                     player_clients, web_remix_version)
  Addons/youtubemusic/session.ini    сохранённые OAuth-токены (после входа)
  Addons/youtubemusic/cache/         временные треки, теги, обложки
                                     (указан в cache_path/owns_paths)

РАБОТА КАК СЕРВИС
  В манифесте указано "service": true и owns_paths/cache_path для
  Addons/youtubemusic/cache/. После открытия аддона плеер запрашивает его
  таблицу sonix_addon_service_entry: какие файлы принадлежат YouTube Music,
  идентификатор трека для каждого, идёт ли загрузка и нужна ли ещё сеть (чтобы
  устройство не засыпало и Wi-Fi не отключался во время воспроизведения), а
  также очистку кеша при выключении и сбросе к заводским настройкам. При
  выполненном входе звезда в плеере и "Add to favourites" в строке трека
  записываются в аккаунт YouTube Music через зеркало любимого, а список "Add
  to playlist" показывает плейлисты аккаунта (добавление и создание с треком).
  "Show album" в меню трека открывает список треков альбома в этом аддоне. Без
  входа (анонимно) звезда выключена, список плейлистов пуст, а операции записи
  сообщают об ошибке без падения. Настройки и файл сессии не входят в кеш и
  этими хуками не стираются. Значка на обложке нет: в наборе иконок плеера
  нет марки YouTube Music, поэтому остаётся кешированная обложка.

ОГРАНИЧЕНИЯ
  Аддон обращается к неофициальному интерфейсу InnerTube YouTube Music,
  который Google может изменить или закрыть в любой момент. Реализованы
  каталог, поиск, списки исполнителей/альбомов/плейлистов/треков, New
  releases, миксы, любимое (после входа), воспроизведение, предзагрузка
  очереди и вход. Разделы Explore/чарты, поиск подкастов и редактирование
  плейлистов в этот порт не включены. Запись любимого альбома исходный клиент
  не поддерживает. Воспроизведение использует обычные медиа-ссылки клиентов
  InnerTube из settings.ini; трек, который Google отклонил (проверка
  бота/PO-token или регион), останется неиграбельным. Звук загружается
  ограниченными Range GET по 256 КБ с закрытым диапазоном
  (`Range: bytes=start-end`), HTTP-статус и короткое тело ошибки пишутся в
  лог. Это помогает против ограничения скорости или обрыва длинного
  full-range ответа googlevideo (измерено 2-3 КБ/с на full-range против
  ~76 КБ/с на Range-кусках того же URL), а первый кусок покрывает
  предзагрузку, не дожидаясь длинного потока. Если Range GET отвечает 403/429,
  страница запрашивает новый ответ плеера у другого настроенного клиента (два
  прохода по списку клиентов); если отказали все, сообщается "YouTube refused
  playback (bot check)". Старый путь full-range оставлен за `YTM_RANGE_FIRST=0`.
  Воспроизведение Opus начинается, пока файл ещё скачивается: декодер Opus
  плеера читает растущий Ogg через `growfile` и берёт длительность из тегов
  sidecar. AAC в плеере не умеет читать растущий файл и ждёт полный файл;
  FLAC-сегменты DASH отдаются по мере роста. Загрузка проверяет отмену между
  ограниченными Range-кусками, а `stop()` ограниченно ждёт текущий кусок (или
  будит fallback-поток full-range). В аддоне нет relay и вспомогательных
  бинарников; всё работает на плеере.

ИСТОЧНИК
  Портировано из trianayulianto/sonix-ap80, ветка main, коммит
  be54bfd15e356512c387aefed83d00f074f52f0a (те же blob-ы, что в локальной
  ссылке кеша refs/forks/Fos4ity__sonix-ap80/ap80 на
  36ab20d700d4c28e98c21066047803b8b1cad206), GPL-3.0:
    sonix-player/src/system/streaming/ytm.{c,h}
    sonix-player/src/system/streaming/ytmcache.{c,h}
    sonix-player/src/system/streaming/ytmsync.{c,h}
    sonix-player/src/gui/streaming/ytmpage.{c,h}
    sonix-player/src/system/library/mp4adts.{c,h}
    sonix-player/src/system/library/webmogg.{c,h}
    sonix-player/src/system/library/mp4flac.{c,h}
  Адаптировано под API аддонов: таблица сервиса (sonix_addon_service_entry
  через ytmservice.c), регистрация хуков кеша и аккаунта для плеера, точки
  входа/остановки, настройки и сессия в Addons/youtubemusic/, кеш в
  Addons/youtubemusic/cache/ с ограничением скорости common/cardpace,
  ограниченные Range GET по 256 КБ с повтором на другом клиенте при 403/429
  (http_stream_wake для fallback-потока full-range), обложки через listart,
  масштабирование макета через SC(), английские строки-заглушки и очистка
  потоков, таймеров и хуков плеера в stop(). Подробности в NOTICE.md.
