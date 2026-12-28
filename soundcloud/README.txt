SoundCloud - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/soundcloud/ - addon.json has to sit
  directly in that folder, not a level deeper. The tile appears in Streaming
  when the card is read; a restart is normally not needed.

SETUP (SOUNDCLOUD APPLICATION)
  SoundCloud's API requires an application of your own, and SoundCloud now
  requires an Artist Pro subscription to register one (the API CLI answers
  "Application registration is not available for your account" without it).
  Create one via the SoundCloud API CLI or https://soundcloud.com/you/apps and
  put its client id and client secret into <card>/Addons/soundcloud/settings.ini:

    client_id = your_client_id
    client_secret = your_client_secret
    redirect_uri = https://tartarus6.github.io/sonix-player/soundcloud/callback
    base_url = https://api.soundcloud.com
    auth_url = https://secure.soundcloud.com

  The redirect_uri may be the default above or any URI registered for your
  application; it only has to match the value SoundCloud has for the app.
  Without client_id/client_secret the page says SoundCloud is not configured
  and makes no network request. This addon is not released: without API
  application keys the OAuth sign-in could not be tried on a device.

SIGN IN
  Tap "Sign in with SoundCloud". The page shows a sign-in URL (tap it to select
  the text); open that URL in a browser on any device, approve access, and copy
  the code from the redirect URL. Paste the code into the field on the player
  and accept it. The tokens are saved in <card>/Addons/soundcloud/session.ini
  and refreshed automatically; the sign-in code is bound to this player by
  PKCE.

FILES
  Addons/soundcloud/settings.ini   client_id/client_secret and endpoints
  Addons/soundcloud/session.ini    access/refresh tokens and verifier
  Addons/soundcloud/cache/         downloaded tracks with their .tags and
                                   .jpg cover sidecars, written after audio
                                   starts (cleared by sign-out or factory
                                   reset)

USAGE
  After signing in: Search SoundCloud (tracks or playlists), Likes, Reposts
  and Playlists. A track plays from Addons/soundcloud/cache/; tapping likes
  writes to the account. "Clear cache" empties downloaded tracks; "Sign out"
  clears the cache and the session.

SOURCE
  Ported from CookieCaptainD/sonix-player, branch feat/soundcloud-17, feature
  commit 7010f05cc and tip commit 30ad720185 (GPL-3.0):
    sonix-player/src/system/streaming/soundcloud.{c,h}
    sonix-player/src/system/streaming/soundcloudcache.{c,h}
    sonix-player/src/system/streaming/soundcloudsync.{c,h}
    sonix-player/src/gui/streaming/soundcloudpage.{c,h}
    sonix-player/assets/icons/soundcloud.png (tile icon)
    sonix-player/assets/icons/soundcloud-badge.png (service badge)
  Adapted for the addon API: settings in Addons/soundcloud/settings.ini,
  session in Addons/soundcloud/session.ini, cache in Addons/soundcloud/cache/,
  paced card writes (common/cardpace), service table for the player's star and
  playlists, stop() hooks, SC() layout scaling, and addon-local English
  strings. The player gained the unified http_stream_open(st, url, opts) with first-hop
  extra_headers from the same commit (see NOTICE.md); addon API is 2.

SoundCloud - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/soundcloud/ - addon.json должен лежать
  прямо в этой папке, не уровнем глубже. Плитка появляется в Streaming, когда
  карта прочитана; перезапуск обычно не нужен.

НАСТРОЙКА (ПРИЛОЖЕНИЕ SOUNDCLOUD)
  API SoundCloud требует собственное приложение, и для регистрации приложения
  SoundCloud теперь нужна подписка Artist Pro (иначе API CLI отвечает
  "Application registration is not available for your account"). Создайте его
  через SoundCloud API CLI или https://soundcloud.com/you/apps и впишите
  client_id и client_secret в <card>/Addons/soundcloud/settings.ini:

    client_id = ваш_client_id
    client_secret = ваш_client_secret
    redirect_uri = https://tartarus6.github.io/sonix-player/soundcloud/callback
    base_url = https://api.soundcloud.com
    auth_url = https://secure.soundcloud.com

  redirect_uri может быть значением по умолчанию или любым URI, указанным
  для вашего приложения; он должен совпадать со значением в SoundCloud. Без
  client_id/client_secret страница сообщает, что SoundCloud не настроен, и не
  делает сетевых запросов. Аддон не релизится: без ключей приложения
  OAuth-вход не удалось проверить на устройстве.

ВХОД
  Нажмите "Sign in with SoundCloud". Страница покажет ссылку для входа
  (нажмите, чтобы выделить текст); откройте её в браузере на любом устройстве,
  разрешите доступ и скопируйте код из URL перенаправления. Вставьте код в
  поле на плеере и подтвердите. Токены сохраняются в
  <card>/Addons/soundcloud/session.ini и обновляются автоматически; код входа
  привязан к этому плееру через PKCE.

ФАЙЛЫ
  Addons/soundcloud/settings.ini   client_id/client_secret и адреса API
  Addons/soundcloud/session.ini    токены доступа/обновления и verifier
  Addons/soundcloud/cache/         скачанные треки с боковыми файлами .tags и
                                   .jpg (обложка), создаваемыми после начала
                                   звука (очищаются при выходе или сбросе к
                                   заводским настройкам)

ИСПОЛЬЗОВАНИЕ
  После входа: Search SoundCloud (треки или плейлисты), Likes, Reposts и
  Playlists. Трек играет из Addons/soundcloud/cache/; нажатие лайка
  записывается в аккаунт. "Clear cache" очищает скачанные треки; "Sign out"
  очищает кеш и сессию.

ИСТОЧНИК
  Портировано из CookieCaptainD/sonix-player, ветка feat/soundcloud-17, коммит
  функции 7010f05cc и вершина 30ad720185 (GPL-3.0):
    sonix-player/src/system/streaming/soundcloud.{c,h}
    sonix-player/src/system/streaming/soundcloudcache.{c,h}
    sonix-player/src/system/streaming/soundcloudsync.{c,h}
    sonix-player/src/gui/streaming/soundcloudpage.{c,h}
    sonix-player/assets/icons/soundcloud.png (иконка плитки)
    sonix-player/assets/icons/soundcloud-badge.png (значок сервиса)
  Адаптировано под API аддонов: настройки в Addons/soundcloud/settings.ini,
  сессия в Addons/soundcloud/session.ini, кеш в Addons/soundcloud/cache/,
  запись на карту с ограничением скорости (common/cardpace), таблица сервиса
  для звезды и плейлистов плеера, хуки stop(), масштабирование макета через
  SC() и английские строки внутри аддона. В плеере единая http_stream_open(st, url, opts) с
  extra_headers только на первом запросе из того же коммита (см. NOTICE.md); API аддонов — 2.
