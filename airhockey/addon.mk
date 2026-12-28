# Air Hockey, from Simplyph0/sonix-plus. Sources keep the src/gui/games/ paths
# they shared with the other games so the includes resolve inside the addon.
airhockey_CFLAGS = -I$(CURDIR)/airhockey -O3
airhockey_CXXFLAGS = $(airhockey_CFLAGS)
