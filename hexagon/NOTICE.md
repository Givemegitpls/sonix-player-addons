# Hexagon — provenance

The game in `hexagon.c` is original code written for this repository in the
style of Super Hexagon (a triangle orbiting the centre of an arena while
six-sided walls with a gap close in). No code, artwork, sound or other asset
from Terry Cavanagh's Super Hexagon is used.

The landscape page is drawn rotated a quarter turn on the portrait panel and
controlled by taps on the physical top/bottom halves; there is no click wheel
and no artwork from any fork.

Music is not bundled: the addon plays audio files already on the card (from
`Addons/hexagon/music/` or the card's `Music/` folder) through the player's
exported `audio_play()`/`audio_pause()`/`audio_resume()`/`audio_stop()` API.
No music files are shipped with the addon.

The addon is licensed under GPL-3.0, the same as the repository. The
difficulty mechanics (fixed walls, timed speed/spin increments, beat pulse on
the player radius) follow the logic of **SSVOpenHexagon** (vittorioromeo/
SSVOpenHexagon, AFL-3.0) and are tuned lower for this device; no code from it
was copied, only the mechanic values/formulas.
