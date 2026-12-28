# Gearboy cover art — provenance

Cover art support in `src/gui/gearboy/gearboypage.c` comes from
**CookieCaptainD/sonix-player**, branch `feat/gearboy-game-art`, commit
`4ca75e07881c1635537115e8bb82daaca76cec69` (GPL-3.0). Adapted for this addon: async cover loading through
the exported `cover_load_image_memory`/`cover_free` path, row cleanup on rescan,
screen unload and in `stop()`, and the addon's row layout using `SC()`.
