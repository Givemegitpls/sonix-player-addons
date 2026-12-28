# Tetris, from Simplyph0/sonix-plus. Sources keep the src/gui/games/ paths they
# shared with the other games so the includes resolve inside the addon.
tetris_CFLAGS = -I$(CURDIR)/tetris -O3
tetris_CXXFLAGS = $(tetris_CFLAGS)
