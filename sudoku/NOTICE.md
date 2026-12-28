# Sudoku — provenance

This addon ports the `sudoku` game from **Simplyph0/sonix-plus**, branch `main`,
commit `4b7dce0e3c717612b6f92baced13be47bcdd1e17` (`sonix-player/src/gui/games/sudoku.c/.h` and the shared
gamecanvas/gamekit/gamesound/highscore/gamefont_table helpers; wordlist.h for
Words), and copies its 112x112 RGBA tile icon from
`sonix-player/assets/icons/sudoku.png`.

The upstream code is licensed under GPL-3.0. Modified for this addon repository:
addon entry/stop wrapper, plain English labels instead of the player's `tr()`,
`SC()` layout scaling, card-local settings via `common/store`, and cleanup of
timers and worker threads in `stop()`.
