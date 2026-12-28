# Tetris — provenance

This addon ports the `blocks` game from **Simplyph0/sonix-plus**, branch `main`,
commit `4b7dce0e3c717612b6f92baced13be47bcdd1e17` (`sonix-player/src/gui/games/blocks.c/.h` and the shared
gamecanvas/gamekit/gamesound/highscore/gamefont_table helpers; wordlist.h for
Words), and renames it to `tetris` (`tetris.c/.h`, addon id and tile title).

The upstream code is licensed under GPL-3.0. Modified for this addon repository:
addon entry/stop wrapper, plain English labels instead of the player's `tr()`,
`SC()` layout scaling, card-local settings via `common/store`, cleanup of
timers and worker threads in `stop()`, and axis-locked touch gestures (one
touch moves sideways or drops vertically, never both).

The tile icon is original for this repository: `tetris/icon.svg` is a simple
T-tetromino drawn from four rounded cells, composed into `tetris/icon.png`
(140x140 RGBA) with `tools/make_icon.py --glyph tetris/icon.svg --hue 188`.
It is not copied from the upstream `blocks` icon.
