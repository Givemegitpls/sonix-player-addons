Subsonic - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/subsonic/ - addon.json has to sit directly
  in that folder, not a level deeper. The tile appears in Streaming when the
  card is read; a restart is normally not needed.

SIGN IN
  Tap "Sign in" and answer three questions: Server, User name, Password.
  Server accepts 192.168.1.10:4533, http://host:4533 or https://host - the
  scheme is kept and trailing slashes dropped. A server behind a proxy that
  redirects plain HTTP is asked again over https.

BROWSING AND ACCOUNT
  Artists, Newest, Random, Playlists, Starred and Search are on the home page.
  Rows draw their cover art. Track menus offer Play, Play next, Add to end,
  Add to playlist, Star/Unstar and Show album; album menus offer Play next,
  Add to end, Download and Star/Unstar. Star toggles update the account's
  starred songs, and plays are scrobbled to the server when a track starts and
  again once half of it (or four minutes) has been heard. The playback cache
  starts the audio first, then writes a track's tags and fetches its cover in
  the background so artwork never delays playback.

PERMANENT DOWNLOADS (OFFLINE MUSIC)
  The download button in the corner of an album, a playlist or the Starred
  list saves the collection permanently under <card>/Subsonic/<artist>/<album>/.
  Tracks already on the card are skipped; album covers are saved beside them.
  Downloads are paced to the card, give way to playback, and can be stopped
  from the Cancel downloads row on the home page. Saved tracks play from the
  card even when the server is unreachable. The Subsonic folder is user data:
  it is never cleared on exit, by a factory reset, or with the playback cache.

FILES
  Addons/subsonic/servers/<slug>.ini  one account per file
  Addons/subsonic/servers/active      the one in use
  Addons/subsonic/cache/              temporary playback cache (cleared)
  <card>/Subsonic/                    permanent downloaded music (kept)

SOURCE
  The addon is adapted from two GPLv3 forks of sonix-player:
  - Rekkod-Tree/sonix-player-rekkod-mod, branch main, commit 1db1fa8cc3:
    subsonicsync (starring, scrobbling, playlist writes), page menus, star
    state and cover rows, queue actions.
  - siesta5787/sonix-player, branch main, commit c79aeec65f:
    subsonicdl (permanent album/playlist/starred downloads) and the
    matching download button, progress and cancel UI.
  Adapted for this addon: multi-server sessions in Addons/subsonic/servers,
  the addon service table (star, album star, playlists, cache ownership),
  the player's widgets and literal strings, card-paced writes (1 MB/s), and
  stoppable/counted workers; the permanent Subsonic folder is not an addon
  cache and is never wiped.

FULL INSTRUCTIONS
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#4-subsonic

Subsonic - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/subsonic/ - addon.json должен лежать прямо
  в этой папке, не уровнем глубже. Плитка появляется в Streaming, когда карта
  прочитана; перезапуск обычно не нужен.

ВХОД
  Нажать "Sign in" и ответить на три вопроса: Server, User name, Password.
  Server принимает 192.168.1.10:4533, http://host:4533 или https://host - схема
  сохраняется, завершающие слэши убираются. Сервер за прокси, отвечающий
  редиректом на обычный HTTP, переспрашивается по https.

ПРОСМОТР И АККАУНТ
  На главной есть Artists, Newest, Random, Playlists, Starred и Search. В
  строках рисуются обложки. В меню трека есть Play, Play next, Add to end,
  Add to playlist, Star/Unstar и Show album; в меню альбома - Play next,
  Add to end, Download и Star/Unstar. Звёздочка меняет избранные песни
  аккаунта, а прослушивания отправляются на сервер как scrobble в начале
  трека и ещё раз, когда пройдена половина (или четыре минуты). Кэш
  воспроизведения сначала запускает звук, затем записывает теги и загружает
  обложку в фоне, чтобы обложка не задерживала воспроизведение.

ПОСТОЯННЫЕ ЗАГРУЗКИ (МУЗЫКА БЕЗ СЕТИ)
  Кнопка загрузки в углу альбома, плейлиста или списка Starred сохраняет
  коллекцию навсегда в <card>/Subsonic/<исполнитель>/<альбом>/. Уже лежащие
  на карте треки пропускаются; обложка альбома сохраняется рядом. Запись на
  карту ограничена по скорости, загрузка уступает воспроизведению и
  останавливается строкой Cancel downloads на главной. Сохранённые треки
  играют с карты даже без сервера. Папка Subsonic - данные пользователя: она
  не очищается при выходе, сбросе настроек или вместе с кэшем воспроизведения.

ФАЙЛЫ
  Addons/subsonic/servers/<slug>.ini  один аккаунт на файл
  Addons/subsonic/servers/active      используемый
  Addons/subsonic/cache/              временный кэш воспроизведения (очищается)
  <card>/Subsonic/                    постоянная скачанная музыка (хранится)

ИСТОЧНИКИ
  Аддон адаптирован из двух GPLv3-форков sonix-player:
  - Rekkod-Tree/sonix-player-rekkod-mod, ветка main, коммит 1db1fa8cc3:
    subsonicsync (звёздочки, scrobble, запись в плейлисты), меню страницы,
    состояние звёздочек и обложки в строках, действия очереди.
  - siesta5787/sonix-player, ветка main, коммит c79aeec65f:
    subsonicdl (постоянные загрузки альбомов/плейлистов/избранного) и
    соответствующие кнопка загрузки, прогресс и отмена.
  Адаптация под этот аддон: несколько серверов в Addons/subsonic/servers,
  таблица сервиса аддона (звёздочка, звёздочка альбома, плейлисты, владение
  кэшем), виджеты плеера и строки без tr(), запись на карту с ограничением
  скорости (1 МБ/с), останавливаемые и учитываемые рабочие потоки; постоянная
  папка Subsonic не является кэшем аддона и никогда не очищается.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#4-subsonic
