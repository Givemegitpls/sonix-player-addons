# Crossy Road — provenance

This addon ports Crossy Road from **davidcharles283-collab/sonix-player**, branch
`feat/crossy-road`, commit `ac3486cbdb9d590f72ff0c5eb2afb78ffb582430` (`sonix-player/src/gui/crossyroad/*`,
GPL-3.0). The tile icon `icon.png` was generated at 112x112 RGBA by the fork's
`tools/gen_crossy_icon.py`, unchanged.

Modified for this addon repository: addon entry/stop wrapper, plain English
labels instead of `tr()`, settings via `common/store`, the sound mixer rewritten
to the exported `audio_external_*` path, and cleanup of the tick timer and sound
mixer in `stop()`.
