# Arcade (Ribbon Arcade) as an addon.
#
# The sources are under src/gui/arcade/ so that the include paths inside them
# keep working as they were written: the addon's own folder is on the include
# path, and from there the tree looks like the player's.
arcade_CFLAGS = -I$(CURDIR)/arcade -O3
arcade_CXXFLAGS = $(arcade_CFLAGS)

arcade_CFLAGS += -include $(PLAYER_DIR)/src/gui/shell/scale.h
