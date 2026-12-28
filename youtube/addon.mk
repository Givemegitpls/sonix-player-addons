# YouTube, as an addon.
#
# The sources keep the addon's own tree layout (src/system/streaming/...,
# src/gui/streaming/..., src/system/library/...), as the other services do:
# the addon's own folder is on the include path and the #includes read like
# the player's.
#
# The InnerTube client and the page are adapted from the youtubemusic addon
# in this tree (GPL-3.0) and from the request/response shapes of
# libre-tube/NewPipeExtractor (GPL-3.0); see NOTICE.md.
youtube_CFLAGS = -I$(CURDIR)/youtube -O3
youtube_CXXFLAGS = $(youtube_CFLAGS)
