Mines - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/mines/. The tile appears in More.

WHAT IT IS
  Open every square that is not hiding a mine. A number says how many of the eight squares around it do. The first tap is always safe; three field sizes, with the best time of each kept.

  Taken from Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
  Changed for this addon: the screen is created by the addon, strings are plain
  English (an addon cannot use tr()), layout sizes go through SC(), the best
  scores and settings live in the addon's own settings.ini, and stop() joins
  the sound thread and frees timers and the drawing canvas.

CONTROLS
  Tap                open a square
Hold / FLAG mode   put or remove a flag
Tap a number with all flags around it   open the rest
Bar buttons        level / DIG-FLAG / new game

FILES
  Addons/mines/settings.ini    best scores and small settings

SOURCE
  Repository: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Files: sonix-player/src/gui/games/mines.c/.h plus the shared gamecanvas,
  gamekit, gamesound, highscore and gamefont_table helpers (and wordlist.h for
  Words). Changes: addon wrapper and stop hook, plain English labels, SC()
  scaling, common/store persistence in settings.ini, cleanup of timers and
  workers.

FULL INSTRUCTIONS
  docs/SETUP.md in the addons repository.

LICENCE
  GPL-3.0. The game comes from Simplyph0/sonix-plus, GPL-3.0.

Сапёр - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/mines/. Плитка появляется в More.

ЧТО ЭТО
  Откройте все клетки, где нет мины. Число показывает, сколько мин в восьми соседних клетках. Первый тап всегда безопасен; три размера поля, для каждого хранится лучшее время.

  Взято из Simplyph0/sonix-plus (sonix-player/src/gui/games/*, GPL-3.0).
  Изменено для аддона: экран создаёт сам аддон, строки написаны на английском
  (аддон не может пользоваться tr()), размеры макета проходят через SC(),
  рекорды и настройки хранятся в собственном settings.ini аддона, а stop()
  завершает поток звука и освобождает таймеры и канвас.

УПРАВЛЕНИЕ
  Тап                открыть клетку
Удержание / режим FLAG   поставить или снять флажок
Тап по числу, когда все флажки вокруг стоят   открыть остальные
Кнопки внизу      уровень / DIG-FLAG / новая игра

ФАЙЛЫ
  Addons/mines/settings.ini    рекорды и небольшие настройки

ИСТОЧНИК
  Репозиторий: Simplyph0/sonix-plus, ветка main, коммит 4b7dce0e3c717612b6f92baced13be47bcdd1e17.
  Файлы: sonix-player/src/gui/games/mines.c/.h и общие помощники gamecanvas,
  gamekit, gamesound, highscore, gamefont_table (и wordlist.h для Words).
  Изменения: обёртка аддона и stop-hook, английские подписи, масштабирование
  через SC(), сохранение через common/store в settings.ini, очистка таймеров
  и потоков.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  docs/SETUP.md в репозитории аддонов.

ЛИЦЕНЗИЯ
  GPL-3.0. Игра взята из Simplyph0/sonix-plus, GPL-3.0.
