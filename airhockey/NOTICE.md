# Air Hockey — provenance

This addon ports the `rally` game from **Simplyph0/sonix-plus**, branch `main`,
commit `4b7dce0e3c717612b6f92baced13be47bcdd1e17` (`sonix-player/src/gui/games/rally.c/.h` and the shared
gamecanvas/gamekit/gamesound/highscore/gamefont_table helpers; wordlist.h for
Words) and presents it as **Air Hockey**. The 140x140 RGBA tile icon `icon.png`
was drawn for this addon in the player's own tile style (not copied from the
fork).

The upstream code is licensed under GPL-3.0. Modified for this addon repository:
addon entry/stop wrapper, plain English labels instead of the player's `tr()`,
`SC()` layout scaling, card-local settings via `common/store`, cleanup of
timers and worker threads in `stop()`, and opponent AI that intercepts the ball
from its live trajectory.
