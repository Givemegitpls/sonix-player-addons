Arcanoid - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/arcanoid/. The tile appears in More.

WHAT IT IS
  Slide a finger along the screen to move the paddle, tap to serve the ball and break every brick. The ball speeds up with higher walls and cleared levels; three lives.

  Ported from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0) and renamed from Breakout to Arcanoid.
  Changed for this addon: the screen is created by the addon, strings are plain
  English (an addon cannot use tr()), layout sizes go through SC(), the best
  scores and settings live in the addon's own settings.ini, and stop() joins
  the sound thread and frees timers and the drawing canvas.

CONTROLS
  Drag along the screen   move the paddle
Tap                     serve / play again

FILES
  Addons/arcanoid/settings.ini    best scores and small settings

SOURCE
  Repository: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Files: sonix-player/src/gui/games/breakout.c/.h plus the shared gamecanvas,
  gamekit, gamesound, highscore and gamefont_table helpers (and wordlist.h for
  Words). Changes: addon wrapper and stop hook, plain English labels, SC()
  scaling, common/store persistence in settings.ini, cleanup of timers and
  workers.

FULL INSTRUCTIONS
  docs/SETUP.md in the addons repository.

LICENCE
  GPL-3.0. The game comes from Simplyph0/sonix-plus, GPL-3.0.

Арканоид - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/arcanoid/. Плитка появляется в More.

ЧТО ЭТО
  Водите пальцем по экрану, чтобы двигать платформу, коснитесь, чтобы запустить мяч, и разбейте все кирпичи. Мяч ускоряется с каждым уровнем; три жизни.

  Взято из Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0), переименовано из Breakout в Арканоид.
  Изменено для аддона: экран создаёт сам аддон, строки написаны на английском
  (аддон не может пользоваться tr()), размеры макета проходят через SC(),
  рекорды и настройки хранятся в собственном settings.ini аддона, а stop()
  завершает поток звука и освобождает таймеры и канвас.

УПРАВЛЕНИЕ
  Свайп по экрану   двигать платформу
Тап               запуск / играть снова

ФАЙЛЫ
  Addons/arcanoid/settings.ini    рекорды и небольшие настройки

ИСТОЧНИК
  Репозиторий: Simplyph0/sonix-plus, ветка main, коммит 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Файлы: sonix-player/src/gui/games/breakout.c/.h и общие помощники gamecanvas,
  gamekit, gamesound, highscore, gamefont_table (и wordlist.h для Words).
  Изменения: обёртка аддона и stop-hook, английские подписи, масштабирование
  через SC(), сохранение через common/store в settings.ini, очистка таймеров
  и потоков.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  docs/SETUP.md в репозитории аддонов.

ЛИЦЕНЗИЯ
  GPL-3.0. Игра взята из Simplyph0/sonix-plus, GPL-3.0.
