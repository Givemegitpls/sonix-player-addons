Air Hockey - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/airhockey/. The tile appears in More.

WHAT IT IS
  Air hockey on your screen: slide a finger sideways to move the bottom paddle, while the opponent defends the top goal and gets quicker with every goal. A point for each return, five for a goal, three lives.

  Taken from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
  Changed for this addon: the screen is created by the addon, strings are plain
  English (an addon cannot use tr()), layout sizes go through SC(), the best
  scores and settings live in the addon's own settings.ini, and stop() joins
  the sound thread and frees timers and the drawing canvas.

CONTROLS
  Drag sideways   move the paddle
Tap / release   serve / play again

FILES
  Addons/airhockey/settings.ini    best scores and small settings

SOURCE
  Repository: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Files: sonix-player/src/gui/games/rally.c/.h plus the shared gamecanvas,
  gamekit, gamesound, highscore and gamefont_table helpers (and wordlist.h for
  Words). Changes: addon wrapper and stop hook, plain English labels, SC()
  scaling, common/store persistence in settings.ini, cleanup of timers and
  workers, opponent AI interception from the ball's live trajectory.

FULL INSTRUCTIONS
  docs/SETUP.md in the addons repository.

LICENCE
  GPL-3.0. The game comes from Simplyph0/sonix-plus, GPL-3.0.

Аэрохоккей - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/airhockey/. Плитка появляется в More.

ЧТО ЭТО
  Аэрохоккей на экране: водите пальцем по горизонтали, чтобы двигать нижнюю биту, а соперник защищает верхние ворота и становится быстрее с каждым голом. Очко за каждое отбивание, пять за гол, три жизни.

  Взято из Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
  Изменено для аддона: экран создаёт сам аддон, строки написаны на английском
  (аддон не может пользоваться tr()), размеры макета проходят через SC(),
  рекорды и настройки хранятся в собственном settings.ini аддона, а stop()
  завершает поток звука и освобождает таймеры и канвас.

УПРАВЛЕНИЕ
  Свайп влево-вправо   двигать биту
Тап / отпускание     подача / играть снова

ФАЙЛЫ
  Addons/airhockey/settings.ini    рекорды и небольшие настройки

ИСТОЧНИК
  Репозиторий: Simplyph0/sonix-plus, ветка main, коммит 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Файлы: sonix-player/src/gui/games/rally.c/.h и общие помощники gamecanvas,
  gamekit, gamesound, highscore, gamefont_table (и wordlist.h для Words).
  Изменения: обёртка аддона и stop-hook, английские подписи, масштабирование
  через SC(), сохранение через common/store в settings.ini, очистка таймеров
  и потоков, ИИ соперника считает перехват по текущей траектории мяча.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  docs/SETUP.md в репозитории аддонов.

ЛИЦЕНЗИЯ
  GPL-3.0. Игра взята из Simplyph0/sonix-plus, GPL-3.0.
