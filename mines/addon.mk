# Mines, from Simplyph0/sonix-plus. Sources keep the src/gui/games/ paths they
# shared with the other games so the includes resolve inside the addon.
mines_CFLAGS = -I$(CURDIR)/mines -O3
mines_CXXFLAGS = $(mines_CFLAGS)
