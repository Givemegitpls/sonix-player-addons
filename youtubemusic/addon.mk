# YouTube Music, as an app addon.
#
# The sources keep the paths they have in the fork (src/system/streaming/...,
# src/gui/streaming/..., src/system/library/...), so no #include inside them
# was rewritten: the addon's own folder is on the include path and from there
# the tree looks like the player's.
youtubemusic_CFLAGS = -I$(CURDIR)/youtubemusic -O3
youtubemusic_CXXFLAGS = $(youtubemusic_CFLAGS)
