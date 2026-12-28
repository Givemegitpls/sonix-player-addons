Yandex Music - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/yandex/ - addon.json has to sit directly
  in that folder, not a level deeper. The tile appears in Streaming when the
  card is read; a restart is normally not needed.

KEYS
  settings.ini in this folder already carries the four keys, so there is nothing
  to fill in. They are the official client's own and the MarshalX/yandex-music-api
  library publishes them. If playback starts being refused after a Yandex
  update, bump the version in client_header there (the whole header line, name
  included) - see docs/SETUP.md, section 3. Do not overwrite your settings.ini
  when updating the addon.

SIGN IN
  Nothing to paste. Tap "Sign in with a code": the page shows Where
  (ya.ru/device) and Code (eight characters). Open that address on a phone
  already signed in, type the code, confirm - the addon signs in by itself.
  The page also says on its own what is missing: with no keys it names
  settings.ini and the four keys, and says no code can be asked for without
  them.

FILES
  Addons/yandex/settings.ini          the four keys, quality
  Addons/yandex/yandex_session.ini    the account
  Addons/yandex/token.txt             only from an older card
  Addons/yandex/cache/, saved.tsv     downloads and their index

PLAYBACK
  Audio starts first: for the selected track the stream is resolved and the
  cache download/prebuffer starts immediately, so playback begins without
  waiting for cover or metadata requests. The tag sidecar and the cover are
  written only after the audio has started; a failed cover is logged and
  skipped and never affects playback. Only one audio download runs at a time,
  the next track is prefetched only after the current download has finished
  (its audio starts before its tags and cover too), and the page defers
  row/list covers while a track is being fetched or streamed. Audio is fetched
  in 4 MB ranged windows so a dropped connection resumes from the next byte
  instead of the start of the track, with the card writes paced
  (common/cardpace) so the card does not time out.

FULL INSTRUCTIONS
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#3-yandex-music

Яндекс Музыка - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/yandex/ - addon.json должен лежать прямо в
  этой папке, не уровнем глубже. Плитка появляется в Streaming, когда карта
  прочитана; перезапуск обычно не нужен.

КЛЮЧИ
  В этой папке settings.ini уже содержит все четыре ключа, заполнять нечего. Они
  принадлежат официальному клиенту и опубликованы библиотекой
  MarshalX/yandex-music-api. Если после обновления Яндекса воспроизведение
  начало отказывать, поднимите версию в client_header (там лежит вся строка
  заголовка, вместе с именем) - см. docs/SETUP.md, раздел 3. При обновлении
  аддона не перезаписывайте свой settings.ini.

ВХОД
  Вписывать ничего не нужно. Нажать "Sign in with a code": страница покажет
  Where (ya.ru/device) и Code (восемь символов). Открыть адрес на телефоне, где
  уже выполнен вход, ввести код, подтвердить - аддон войдёт сам. Страница сама
  пишет, чего не хватает: без ключей она называет settings.ini и четыре ключа,
  и говорит, что без них код не выдадут.

ФАЙЛЫ
  Addons/yandex/settings.ini          ключи, качество
  Addons/yandex/yandex_session.ini    аккаунт
  Addons/yandex/token.txt             только со старой карты
  Addons/yandex/cache/, saved.tsv     загрузки и индекс

ВОСПРОИЗВЕДЕНИЕ
  Звук запускается первым: для выбранного трека сначала определяется поток и
  сразу начинается загрузка/prebuffer в кеш, поэтому воспроизведение не ждёт
  запросов обложки или метаданных. Файл тегов и обложка пишутся только после
  старта звука; неудачная загрузка обложки пишется в лог и пропускается и
  никогда не влияет на воспроизведение. Одновременно идёт только одна загрузка
  звука, следующий трек предзагружается лишь после окончания текущей (его звук
  тоже стартует раньше тегов и обложки), а страница откладывает обложки строк
  списка, пока трек загружается или играет. Звук загружается окнами по 4 МБ, так
  что оборвавшееся соединение продолжается со следующего байта, а не с начала
  трека; запись на карту ограничена по скорости (common/cardpace), чтобы карта
  не уходила в таймауты.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#3-yandex-music
