Snake - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/snake/. The tile appears in More.

WHAT IT IS
  Swipe anywhere on the field to turn the snake, eat the apples and do not touch a wall or yourself. The snake speeds up as it grows.

  Taken from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
  Changed for this addon: the screen is created by the addon, strings are plain
  English (an addon cannot use tr()), layout sizes go through SC(), the best
  scores and settings live in the addon's own settings.ini, and stop() joins
  the sound thread and frees timers and the drawing canvas.

CONTROLS
  Swipe    turn
Tap      start / play again

FILES
  Addons/snake/settings.ini    best scores and small settings

SOURCE
  Repository: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Files: sonix-player/src/gui/games/snake.c/.h plus the shared gamecanvas,
  gamekit, gamesound, highscore and gamefont_table helpers (and wordlist.h for
  Words). Changes: addon wrapper and stop hook, plain English labels, SC()
  scaling, common/store persistence in settings.ini, cleanup of timers and
  workers.

FULL INSTRUCTIONS
  docs/SETUP.md in the addons repository.

LICENCE
  GPL-3.0. The game comes from Simplyph0/sonix-plus, GPL-3.0.

Змейка - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/snake/. Плитка появляется в More.

ЧТО ЭТО
  Свайп по полю поворачивает змейку; ешьте яблоки и не врезайтесь в стену или в себя. С каждым яблоком змейка ускоряется.

  Взято из Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
  Изменено для аддона: экран создаёт сам аддон, строки написаны на английском
  (аддон не может пользоваться tr()), размеры макета проходят через SC(),
  рекорды и настройки хранятся в собственном settings.ini аддона, а stop()
  завершает поток звука и освобождает таймеры и канвас.

УПРАВЛЕНИЕ
  Свайп    поворот
Тап      старт / играть снова

ФАЙЛЫ
  Addons/snake/settings.ini    рекорды и небольшие настройки

ИСТОЧНИК
  Репозиторий: Simplyph0/sonix-plus, ветка main, коммит 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Файлы: sonix-player/src/gui/games/snake.c/.h и общие помощники gamecanvas,
  gamekit, gamesound, highscore, gamefont_table (и wordlist.h для Words).
  Изменения: обёртка аддона и stop-hook, английские подписи, масштабирование
  через SC(), сохранение через common/store в settings.ini, очистка таймеров
  и потоков.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  docs/SETUP.md в репозитории аддонов.

ЛИЦЕНЗИЯ
  GPL-3.0. Игра взята из Simplyph0/sonix-plus, GPL-3.0.
