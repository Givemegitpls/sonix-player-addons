# Words, from Simplyph0/sonix-plus. Sources keep the src/gui/games/ paths they
# shared with the other games so the includes resolve inside the addon.
words_CFLAGS = -I$(CURDIR)/words -O3
words_CXXFLAGS = $(words_CFLAGS)
