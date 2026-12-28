# Where this addon's code and art come from

The Arcade hub and its games come from **Drane22/Ribbon-UI**:

    https://github.com/Drane22/Ribbon-UI
    branch main, commit 8924aee684

Files taken from `sonix-player/src/gui/arcade/`:

- `arcade_fb.c`, `arcade_fb.h`
- `arcade_scene.c`, `arcade_scene.h`
- `arcade_sfx.c`, `arcade_sfx.h`
- `arcade_shell.c`, `arcade_shell.h`
- `gameshub.c`, `gameshub.h`
- `game_blockmosaic.c`
- `game_breakwater.c`
- `game_towerblast.c`
- `game_prism.c`, `game_prism.h`
- `game_ribbondrop.c`, `game_ribbondrop.h`
- `game_word.c`, `game_word.h`, `word_guesses.inc`
- `scenery.S` (replaced by runtime loading; see below)

Assets taken from `sonix-player/assets/`:

- `arcade/cliffs.rgb565`, `arcade/column.rgb565`, `arcade/crystal.rgb565`,
  `arcade/enamel.rgb565`, `arcade/limestone.rgb565`, `arcade/reef.rgb565`
- `icons/atelier-blockblast.png`, `atelier-breakwater.png`,
  `atelier-games.png` (also copied unchanged to `icon.png`), `atelier-prism.png`,
  `atelier-ribbondrop.png`, `atelier-towerblast.png`, `atelier-word.png`

## Licence

Ribbon-UI and this repository are licensed under the **GNU General Public
License, version 3** (see the repository's root `LICENSE`). The copyright of
the imported code and artwork remains with its authors in Drane22/Ribbon-UI;
this addon is a derivative work and is not associated with them.

## What was changed for the addon

- The fork's `tr()` calls became plain English literals and, for dynamic keys,
  a small local table in `arcade_compat.c` (addons have no translation table).
- The fork's `config_get`/`config_set`/`config_save` calls became
  `arcade_config.c`, backed by `common/store` in
  `<card>/Addons/arcade/settings.ini`. Ribbon Word's small counters are packed
  into one physical store value so the addon fits `STORE_KEYS` (32).
- Fonts not exported by the player were mapped to the exported faces:
  `font_ui_20_bold` -> `font_ui_20`, `font_ui_24_bold` -> `font_ui_24`,
  `font_ui_28` -> `font_ui_26`, `font_ui_32` -> `font_ui_36_bold`.
- Player-internal icons (`icon_atelier_*`, `icon_hub_*`, `ribbon_midnight`/
  `porcelain`) and `theme_bind_artwork` were replaced with generated
  `arcade_icons.c` descriptors from the fork's atelier PNGs (produced by
  `tools/gen_icons.py`) and the active player palette derived in
  `arcade_compat.c`.
- The unexported music-envelope API was removed (no pulse animation).
- `scenery.S`'s `.incbin` was replaced by `arcade_scene_load()`, which reads
  `assets/arcade/*.rgb565` at runtime; the addon build only compiles C.
  Breakwater calls it for the reef painting on open.
- The framebuffer scales its logical scene into a native-resolution output
  buffer for the panel (compact 240x400 scenes and the 480-wide Prism/Tower
  Blast design space on the 320x480 glass); the shell and Word layouts use
  `SC()` and the generated 56 px icons scale with the panel.
- Wrapped as an addon: `addon.c` creates the hub in `init()`, every game
  screen is registered with `sonix_addon_own_screen()`, and `stop()` joins the
  SFX mixer thread, deletes timers, frees framebuffers/caches, unregisters the
  theme refresh callbacks and resets static pointers.
- The hub's 2048 card and the direct links to Flappy Bird and Gearboy were
  removed; that gameplay code (`game_2048.c`) was not imported.
