NOTICE — Books addon

Reader source and native helper
  lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35
  (GPL-3.0). The reader pages, library/search/bookmark/dictionary/font code and
  tools/native-reader (booktool.c, build.py, sources.json, test_formats.py) are
  adapted from that tree for this addon.

Native engine sources pinned by tools/native-reader/sources.json
  MuPDF 1.28.6 — AGPL-3.0-or-later
  libarchive 3.8.11 — BSD-2-Clause
  libmobi 0.12 — LGPL-3.0-or-later

The build script copies the projects' COPYING/LICENSE/NOTICE files into
assets/bin/licenses and writes assets/bin/native-reader-sources.json with the
pinned commits and binary checksums. Distribute those files with the addon and
keep the corresponding source available as required by the licenses.

Buttons
  The evdev grab and power-key forwarding follow gravity/platform/touch.c in
  this repository (GPL-3.0).

Tile icon
  books/icon.png is a byte-for-byte copy of
  sonix-player/sonix-player/assets/icons/ebook.png; it is not modified.
