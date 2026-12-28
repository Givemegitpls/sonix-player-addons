Qobuz - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/qobuz/ - addon.json has to sit directly
  in that folder, not a level deeper. The tile appears in Streaming when the
  card is read; a restart is normally not needed.

SIGN IN
  There is no password form. The account's user_auth_token goes into
  Addons/qobuz/token.txt, and the addon checks it when its page is built (or on
  "Sign in from the card").

  Take the token from the web player: play.qobuz.com in a browser, developer
  tools, Network tab, any API request (user/login), Headers, Request Headers,
  x-user-auth-token.

PLAYBACK
  Tapping a track starts its audio download and prebuffer first, and only then
  writes the tags sidecar and fetches the cover, so cover network requests do
  not delay the music; a track prefetched for the queue follows the same order.
  Only one audio download runs at a time, and cover fetches are serialized so
  they do not fan out across the queue. If a cover fails, the audio still
  downloads and plays.

FILES
  Addons/qobuz/token.txt      the token you paste
  Addons/qobuz/session.ini    the accepted account
  Addons/qobuz/settings.ini   the application pair
  Addons/qobuz/cache/         downloaded tracks

FULL INSTRUCTIONS
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#2-qobuz

Qobuz - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/qobuz/ - addon.json должен лежать прямо
  в этой папке, не уровнем глубже. Плитка появляется в Streaming, когда карта
  прочитана; перезапуск обычно не нужен.

ВХОД
  Формы с паролем нет. user_auth_token аккаунта кладётся в
  Addons/qobuz/token.txt, аддон проверяет его при построении страницы (или по
  "Sign in from the card").

  Токен берётся из веб-плеера: play.qobuz.com в браузере, инструменты
  разработчика, вкладка Network, любой запрос к API (user/login), Headers,
  Request Headers, x-user-auth-token.

ВОСПРОИЗВЕДЕНИЕ
  При нажатии на трек сначала стартуют загрузка звука и prebuffer, и только
  затем записываются теги и скачивается обложка, чтобы запросы обложек не
  задерживали музыку; трек, предзагружаемый для очереди, идёт в том же порядке.
  Одновременно идёт только одна загрузка звука, а загрузки обложек
  сериализованы и не запускаются параллельно для всей очереди. Если обложка не
  скачалась, звук всё равно загружается и играет.

ФАЙЛЫ
  Addons/qobuz/token.txt      вписанный токен
  Addons/qobuz/session.ini    принятый аккаунт
  Addons/qobuz/settings.ini   пара приложений
  Addons/qobuz/cache/         скачанные треки

ПОДРОБНАЯ ИНСТРУКЦИЯ
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#2-qobuz
