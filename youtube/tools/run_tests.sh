#!/bin/sh
# Host-side unit tests for the youtube addon: InnerTube parser/request builder
# and the persistent history store.
# Usage: youtube/tools/run_tests.sh [PLAYER_DIR]
set -eu
here=$(cd "$(dirname "$0")/../.." && pwd)
player=${1:-${PLAYER_DIR:-$here/sonix-player/sonix-player}}
if [ ! -f "$player/src/system/core/json.c" ]; then
	echo "run_tests: set PLAYER_DIR to the player source tree" >&2
	exit 2
fi
cc -O1 -g -Wall -D_GNU_SOURCE \
	-I"$here" -I"$here/youtube" -I"$player" -I"$player/src/system/net" \
	"$here/youtube/tools/test_yt.c" \
	"$here/youtube/src/system/streaming/yt.c" \
	"$here/youtube/src/system/streaming/ytconf.c" \
	"$here/common/store.c" \
	"$player/src/system/core/json.c" \
	-o /tmp/yt_addon_unit_test
/tmp/yt_addon_unit_test

cc -O1 -g -Wall -D_GNU_SOURCE -pthread \
	-I"$here" -I"$here/youtube" \
	"$here/youtube/tools/test_history.c" \
	"$here/youtube/src/system/streaming/ythistory.c" \
	-o /tmp/yt_history_unit_test
/tmp/yt_history_unit_test
