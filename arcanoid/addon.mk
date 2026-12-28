# Arcanoid, renamed from Breakout in Simplyph0/sonix-plus. Sources keep the
# src/gui/games/ paths they shared with the other games so the includes resolve
# inside the addon.
arcanoid_CFLAGS = -I$(CURDIR)/arcanoid -O3
arcanoid_CXXFLAGS = $(arcanoid_CFLAGS)
