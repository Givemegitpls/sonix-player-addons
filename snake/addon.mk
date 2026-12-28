# Snake, from Simplyph0/sonix-plus. Sources keep the src/gui/games/ paths they
# shared with the other games so the includes resolve inside the addon.
snake_CFLAGS = -I$(CURDIR)/snake -O3
snake_CXXFLAGS = $(snake_CFLAGS)
