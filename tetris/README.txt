Tetris - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/tetris/. The tile appears in More.

WHAT IT IS
  Falling pieces that fill a line and clear it. Drag sideways to move, down to speed up, tap to turn, flick down to drop. Every touch locks to its first axis: a sideways drag only moves the piece, a downward drag only speeds it up or drops it, so finger drift does not nudge the piece sideways. A ghost shows where the piece will land; every ten lines is a level and each level multiplies the falling speed by 1.2.

  Ported from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0) and renamed from blocks to tetris. Changed for this addon: the screen is created by the addon, strings are plain English (an addon cannot use tr()), layout sizes go through SC(), the best scores and settings live in the addon's own settings.ini, stop() joins the sound thread and frees timers and the drawing canvas, and touches use the axis-locked gestures above. The tile icon is original, drawn with tools/make_icon.py from tetris/icon.svg.

CONTROLS
  Drag sideways   move
  Drag down       speed up
  Tap             turn
  Flick down      hard drop

FILES
  Addons/tetris/settings.ini    best scores and small settings

SOURCE
  Repository: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Files: upstream sonix-player/src/gui/games/blocks.c/.h (ported here as
  tetris.c/.h) plus the shared gamecanvas, gamekit, gamesound, highscore and
  gamefont_table helpers (and wordlist.h for Words). Changes: addon wrapper and
  stop hook, plain English labels, SC() scaling, common/store persistence in
  settings.ini, cleanup of timers and workers, axis-locked gestures.

FULL INSTRUCTIONS
  docs/SETUP.md in the addons repository.

LICENCE
  GPL-3.0. The game comes from Simplyph0/sonix-plus, GPL-3.0.

Тетрис - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/tetris/. Плитка появляется в More.

ЧТО ЭТО
  Падающие фигуры, которые заполняют и очищают линии. Свайп в сторону — сдвиг, вниз — ускорить, тап — поворот, резкий свайп вниз — сброс. Каждое касание фиксируется на своей первой оси: горизонтальный свайп только двигает фигуру, вертикальный только ускоряет или сбрасывает, поэтому дрожание пальца не сдвигает фигуру в сторону. Призрак показывает, куда упадёт фигура; каждые десять линий — новый уровень, и каждый уровень умножает скорость падения на 1.2.

  Взято из Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0), переименовано из blocks в tetris. Изменено для аддона: экран создаёт сам аддон, строки написаны на английском (аддон не может пользоваться tr()), размеры макета проходят через SC(), рекорды и настройки хранятся в собственном settings.ini аддона, stop() завершает поток звука и освобождает таймеры и канвас, жесты разделены по осям. Иконка плитки оригинальная, сделана через tools/make_icon.py из tetris/icon.svg.

УПРАВЛЕНИЕ
  Свайп в сторону   сдвиг
Свайп вниз        ускорить
Тап               поворот
Резкий свайп вниз сброс

ФАЙЛЫ
  Addons/tetris/settings.ini    рекорды и небольшие настройки

ИСТОЧНИК
  Репозиторий: Simplyph0/sonix-plus, ветка main, коммит 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Файлы: исходные sonix-player/src/gui/games/blocks.c/.h (здесь tetris.c/.h) и
  общие помощники gamecanvas, gamekit, gamesound, highscore, gamefont_table (и
  wordlist.h для Words). Изменения: обёртка аддона и stop-hook, английские
  подписи, масштабирование через SC(), сохранение через common/store в
  settings.ini, очистка таймеров и потоков, раздельные жесты.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  docs/SETUP.md в репозитории аддонов.

ЛИЦЕНЗИЯ
  GPL-3.0. Игра взята из Simplyph0/sonix-plus, GPL-3.0.
