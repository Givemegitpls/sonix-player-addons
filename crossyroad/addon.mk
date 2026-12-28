# Crossy Road, from davidcharles283-collab/sonix-player. Sources keep the
# src/gui/crossyroad/ paths they had in the player.
crossyroad_CFLAGS = -I$(CURDIR)/crossyroad -O3
crossyroad_CXXFLAGS = $(crossyroad_CFLAGS)

crossyroad_CFLAGS += -include $(PLAYER_DIR)/src/gui/shell/scale.h
