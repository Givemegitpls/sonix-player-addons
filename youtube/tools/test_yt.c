// Host-side unit tests for the youtube addon's InnerTube parser/request
// builder. Run: youtube/tools/run_tests.sh
//
// The test links the real yt.c/ytconf.c/json.c/store.c with a fake http_request
// and embedded sanitized fixtures shaped like the live December 2026 responses
// (no real tokens, URLs or visitor ids).
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "src/system/net/http.h"
#include "src/system/streaming/yt.h"
#include "src/system/streaming/ytconf.h"

// ---------------------------------------------------------------------------
// fake HTTP layer
// ---------------------------------------------------------------------------

static const char *g_last_url;
static char g_last_url_buf[1024];
static char g_last_body[8192];
static char g_last_headers[2048];
static const char *g_search_body;
static const char *g_browse_body;
static const char *g_details_body;
static const char *g_player_body;
static int g_player_status = 200;
static bool g_proxy_active;
static int g_failures;

#define CHECK(cond, msg, ...)                                                                                        \
	do {                                                                                                             \
		if (!(cond)) {                                                                                               \
			fprintf(stderr, "FAIL %s:%d: " msg "\n", __FILE__, __LINE__, ##__VA_ARGS__);                             \
			g_failures++;                                                                                            \
		} else {                                                                                                     \
			printf("ok   " msg "\n", ##__VA_ARGS__);                                                                 \
		}                                                                                                            \
	} while (0)

const char *http_last_error(void) { return NULL; }
bool http_proxy_set(const char *url) {
	g_proxy_active = url && url[0];
	return true;
}
void http_proxy_clear(void) { g_proxy_active = false; }
bool http_proxy_active(void) { return g_proxy_active; }
char *http_url_encode(const char *in, char *out, size_t out_size) {
	snprintf(out, out_size, "%s", in ? in : "");
	return out;
}

static const char *pick_body(const char *url) {
	if (strstr(url, "/visitor_id")) {
		return "{\"responseContext\":{\"visitorData\":\"visitor-test\"}}";
	}
	if (strstr(url, "player") && strstr(url, "$fields")) {
		return g_details_body;
	}
	if (strstr(url, "player")) {
		return g_player_body;
	}
	if (strstr(url, "/search")) {
		return g_search_body;
	}
	if (strstr(url, "/browse")) {
		return g_browse_body;
	}
	return NULL;
}

bool http_request(const char *url, const http_req_t *req, char **out, size_t *out_len, size_t limit, int timeout_secs,
				  int *status_out) {
	(void)timeout_secs;
	snprintf(g_last_url_buf, sizeof(g_last_url_buf), "%s", url);
	g_last_url = g_last_url_buf;
	snprintf(g_last_body, sizeof(g_last_body), "%s", req && req->body ? req->body : "");
	snprintf(g_last_headers, sizeof(g_last_headers), "%s", req && req->extra_headers ? req->extra_headers : "");
	int status = 200;
	const char *body = pick_body(url);
	if (strstr(url, "player") && !strstr(url, "visitor_id") && !strstr(url, "$fields")) {
		status = g_player_status;
	}
	if (!body) {
		body = "{\"error\":{\"message\":\"no fake\"}}";
		status = 400;
	}
	if (status_out) {
		*status_out = status;
	}
	if (limit == 0) {
		limit = 1024 * 1024;
	}
	size_t n = strlen(body);
	if (n > limit) {
		n = limit;
	}
	*out = malloc(n + 1);
	if (!*out) {
		return false;
	}
	memcpy(*out, body, n);
	(*out)[n] = '\0';
	if (out_len) {
		*out_len = n;
	}
	(void)status;
	return true;
}

// ---------------------------------------------------------------------------
// sanitized fixtures (shapes copied from live InnerTube answers)
// ---------------------------------------------------------------------------

static const char *SEARCH_VIDEOS =
	"{\"contents\":{\"twoColumnSearchResultsRenderer\":{\"primaryContents\":{\"sectionListRenderer\":{\"contents\":[{\"itemSectionRenderer\":{\"contents\":[{\"videoRender"
	"er\":{\"videoId\":\"vid00000001\",\"title\":{\"runs\":[{\"text\":\"First Video\"}]},\"ownerText\":{\"runs\":[{\"text\":\"Test Channel\",\"navigationEndpoint\":{\"browseEndpoi"
	"nt\":{\"browseId\":\"UCchan00000000000000001\"}}}]},\"lengthText\":{\"simpleText\":\"3:34\"},\"viewCountText\":{\"simpleText\":\"1,234 views\"},\"thumbnail\":{\"thumbnail"
	"s\":[{\"url\":\"https://i.ytimg.com/vi/vid00000001/hqdefault.jpg\"}]}}},{\"videoRenderer\":{\"videoId\":\"vid00000002\",\"title\":{\"runs\":[{\"text\":\"Second Video\"}]"
	"},\"ownerText\":{\"runs\":[{\"text\":\"Other Channel\",\"navigationEndpoint\":{\"browseEndpoint\":{\"browseId\":\"UCchan00000000000000002\"}}}]},\"lengthText\":{\"simple"
	"Text\":\"1:02:03\"},\"viewCountText\":{\"simpleText\":\"7 views\"},\"thumbnail\":{\"thumbnails\":[{\"url\":\"https://i.ytimg.com/vi/vid00000002/hqdefault.jpg\"}]}}}]}}"
	",{\"continuationItemRenderer\":{\"trigger\":\"CONTINUATION_TRIGGER_ON_ITEM_SHOWN\",\"continuationEndpoint\":{\"continuationCommand\":{\"token\":\"CONT_TOKEN_ONE\"}}"
	"}}]}}}},\"responseContext\":{\"visitorData\":\"visitor-from-search\"},\"header\":{\"searchHeaderRenderer\":{\"chipBar\":{\"chipCloudRenderer\":{\"chips\":[{\"chipCloud"
	"ChipRenderer\":{\"navigationEndpoint\":{\"continuationCommand\":{\"token\":\"DECOY_HEADER_CHIP_TOKEN_THAT_IS_MUCH_LONGER_THAN_THE_MAIN_LIST_TOKEN_0123456789_0"
	"123456789_0123456789\"}}}}]}}}}}";

static const char *SEARCH_VIDEOS_PAGE2 =
	"{\"onResponseReceivedCommands\":[{\"appendContinuationItemsAction\":{\"continuationItems\":["
	"{\"itemSectionRenderer\":{\"contents\":["
	"{\"videoRenderer\":{\"videoId\":\"vid00000003\",\"title\":{\"runs\":[{\"text\":\"Third Video\"}]},"
	"\"ownerText\":{\"runs\":[{\"text\":\"Third Channel\"}]},\"lengthText\":{\"simpleText\":\"4:05\"},"
	"\"thumbnail\":{\"thumbnails\":[{\"url\":\"https://i.ytimg.com/vi/vid00000003/hqdefault.jpg\"}]}}}"
	"]}}]}}]}";

static const char *SEARCH_CHANNELS =
	"{\"contents\":[{\"itemSectionRenderer\":{\"contents\":["
	"{\"channelRenderer\":{\"channelId\":\"UCchan00000000000000001\",\"title\":{\"simpleText\":\"Test Channel\"},"
	"\"subscriberCountText\":{\"simpleText\":\"@testhandle\"},\"videoCountText\":{\"simpleText\":\"4.5M subscribers\"},"
	"\"thumbnail\":{\"thumbnails\":[{\"url\":\"https://yt3.ggpht.com/test-avatar=s176\"}]}}}"
	"]}}]}";

static const char *SEARCH_PLAYLISTS =
	"{\"contents\":[{\"itemSectionRenderer\":{\"contents\":[{\"lockupViewModel\":{\"contentId\":\"PLtest0000000000000000000000001\",\"contentType\":\"LOCKUP_CONTENT_TYPE_"
	"PLAYLIST\",\"contentImage\":{\"collectionThumbnailViewModel\":{\"primaryThumbnail\":{\"thumbnailViewModel\":{\"image\":{\"sources\":[{\"url\":\"https://i.ytimg.com/vi"
	"/vid00000001/hq720.jpg\",\"width\":360,\"height\":202}]},\"overlays\":[{\"thumbnailOverlayBadgeViewModel\":{\"thumbnailBadges\":[{\"thumbnailBadgeViewModel\":{\"tex"
	"t\":\"10 videos\"}}]}}]}}}},\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"Test Playlist\"},\"metadata\":{\"contentMetadataViewModel\":{\"metadataR"
	"ows\":[{\"metadataParts\":[{\"text\":{\"content\":\"Test Owner\"}},{\"text\":{\"content\":\"Playlist\"}}],\"lockupContentMetadataRowExtension\":{\"contentType\":\"METADAT"
	"A_ROW_CONTENT_TYPE_BYLINE\"}},{\"isSpacerRow\":true},{\"metadataParts\":[{\"text\":{\"content\":\"Song\"}}]}]}}}}}}]}}]}";

static const char *CHANNEL_VIDEOS =
	"{\"contents\":{\"twoColumnBrowseResultsRenderer\":{\"tabs\":[{\"tabRenderer\":{\"content\":{\"richGridRenderer\":{\"contents\":[{\"richItemRenderer\":{\"content\":{\"loc"
	"kupViewModel\":{\"contentId\":\"chanvid00001\",\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\",\"contentImage\":{\"thumbnailViewModel\":{\"image\":{\"sources\":[{\"url\":\""
	"https://i.ytimg.com/vi/chanvid00001/hq720.jpg\"}]},\"overlays\":[{\"thumbnailBottomOverlayViewModel\":{\"badges\":[{\"thumbnailBadgeViewModel\":{\"text\":\"4:37\"}"
	"}]}}]}},\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"Channel Video\"},\"metadata\":{\"contentMetadataViewModel\":{\"metadataRows\":[{\"metadataP"
	"arts\":[{\"text\":{\"content\":\"29K views\"}},{\"text\":{\"content\":\"1 month ago\"}}]}]}}}}}}}},{\"continuationItemRenderer\":{\"continuationEndpoint\":{\"continuati"
	"onCommand\":{\"token\":\"CHAN_CONT_TOKEN\"}}}}]}}}}]}}}";

static const char *PLAYLIST_BROWSE =
	"{\"contents\":{\"twoColumnBrowseResultsRenderer\":{\"tabs\":[{\"tabRenderer\":{\"content\":{\"richGridRenderer\":{\"contents\":[{\"richItemRenderer\":{\"content\":{\"loc"
	"kupViewModel\":{\"contentId\":\"plvid0000001\",\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\",\"contentImage\":{\"thumbnailViewModel\":{\"image\":{\"sources\":[{\"url\":\""
	"https://i.ytimg.com/vi/plvid0000001/hqdefault.jpg\"}]},\"overlays\":[{\"thumbnailBottomOverlayViewModel\":{\"badges\":[{\"thumbnailBadgeViewModel\":{\"text\":\"3:"
	"21\"}}]}}]}},\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"Playlist Video\"},\"metadata\":{\"contentMetadataViewModel\":{\"metadataRows\":[{\"meta"
	"dataParts\":[{\"text\":{\"content\":\"Playlist Owner\"}}]},{\"metadataParts\":[{\"text\":{\"content\":\"210M views\"}},{\"text\":{\"content\":\"17 years ago\"}}]}]}}}}}}}}"
	"]}}}}]}}}";

static const char *DETAILS_BODY =
	"{\"playabilityStatus\":{\"status\":\"UNPLAYABLE\",\"reason\":\"The page needs to be reloaded.\"},"
	"\"videoDetails\":{\"videoId\":\"vid00000001\",\"title\":\"Details Title\",\"lengthSeconds\":\"213\","
	"\"author\":\"Details Channel\",\"channelId\":\"UCchan00000000000000001\",\"viewCount\":\"123456\","
	"\"shortDescription\":\"A description\",\"thumbnail\":{\"thumbnails\":[{\"url\":\"https://i.ytimg.com/vi/vid00000001/hq720.jpg\"}]}}}";

static const char *PLAYER_OK =
	"{\"playabilityStatus\":{\"status\":\"OK\"},"
	"\"videoDetails\":{\"title\":\"Stream Title\",\"author\":\"Stream Channel\",\"lengthSeconds\":\"213\","
	"\"thumbnail\":{\"thumbnails\":[{\"url\":\"https://i.ytimg.com/vi/vid00000001/hq720.jpg\"}]}},"
	"\"streamingData\":{\"adaptiveFormats\":["
	"{\"itag\":140,\"mimeType\":\"audio/mp4; codecs=\\\"mp4a.40.2\\\"\",\"bitrate\":130000,\"contentLength\":\"3449447\","
	"\"audioSampleRate\":\"44100\",\"url\":\"https://rr.example/videoplayback?itag=140\"},"
	"{\"itag\":251,\"mimeType\":\"audio/webm; codecs=\\\"opus\\\"\",\"bitrate\":136000,\"contentLength\":\"3433755\","
	"\"url\":\"https://rr.example/videoplayback?itag=251\"}]}}";

static const char *PLAYER_BOT =
	"{\"playabilityStatus\":{\"status\":\"LOGIN_REQUIRED\",\"reason\":\"Sign in to confirm you're not a bot\"},"
	"\"streamingData\":{\"adaptiveFormats\":[]}}";

static const char *PLAYER_CIPHER =
	"{\"playabilityStatus\":{\"status\":\"OK\"},"
	"\"streamingData\":{\"adaptiveFormats\":[{\"itag\":251,\"mimeType\":\"audio/webm\",\"contentLength\":\"1000\","
	"\"signatureCipher\":\"s=obfuscated&sp=sig&url=https%3A%2F%2Frr.example%2Fvideoplayback%3Fitag%3D251\"}]}}";

static const char *PLAYER_N =
	"{\"playabilityStatus\":{\"status\":\"OK\"},"
	"\"streamingData\":{\"adaptiveFormats\":[{\"itag\":251,\"mimeType\":\"audio/webm\",\"contentLength\":\"1000\","
	"\"url\":\"https://rr.example/videoplayback?itag=251&n=slow\"}]}}";

static void write_settings(const char *dir, const char *extra) {
	char path[512];
	mkdir(dir, 0700);
	snprintf(path, sizeof(path), "%s/settings.ini", dir);
	FILE *f = fopen(path, "w");
	if (!f) {
		perror("settings");
		exit(1);
	}
	fprintf(f, "proxy = socks5h://127.0.0.1:2080\nquality = 1\nhl = en\ngl = US\nplayer_clients = visionos,ios\n%s", extra);
	fclose(f);
}

int main(void) {
	const char *dir = "/tmp/yt_addon_unit";
	write_settings(dir, "");
	ytconf_init(dir, dir);
	CHECK(yt_proxy_apply(), "proxy apply succeeds");
	yt_init();

	// --- search videos + continuation ---
	g_search_body = SEARCH_VIDEOS;
	yt_video_t vids[8];
	int n = yt_search_videos("test query", 0, vids, 8);
	CHECK(n == 2, "search videos parsed 2 (got %d)", n);
	CHECK(strcmp(vids[0].id, "vid00000001") == 0, "video id");
	CHECK(strcmp(vids[0].title, "First Video") == 0, "video title");
	CHECK(strcmp(vids[0].channel, "Test Channel") == 0, "video channel");
	CHECK(strcmp(vids[0].channel_id, "UCchan00000000000000001") == 0, "video channel id");
	CHECK(vids[0].duration == 214, "duration 3:34 -> %d", vids[0].duration);
	CHECK(vids[1].duration == 3723, "duration 1:02:03 -> %d", vids[1].duration);
	CHECK(strstr(g_last_body, "\"query\":\"test query\"") != NULL, "search body has query");
	CHECK(strstr(g_last_body, "\"params\":\"EgIQAfABAQ==\"") != NULL, "search body has video params");
	CHECK(yt_more_pages(), "search left a continuation");
	g_search_body = SEARCH_VIDEOS_PAGE2;
	n = yt_search_videos("test query", 2, vids, 8);
	CHECK(n == 1, "search page 2 parsed 1 (got %d)", n);
	CHECK(strcmp(vids[0].id, "vid00000003") == 0, "page2 video id");
	CHECK(strstr(g_last_body, "\"continuation\":\"CONT_TOKEN_ONE\"") != NULL, "page2 body has continuation token");
	CHECK(!yt_more_pages(), "no further continuation");

	// --- channels ---
	g_search_body = SEARCH_CHANNELS;
	yt_channel_t chs[4];
	n = yt_search_channels("test", 0, chs, 4);
	CHECK(n == 1, "search channels parsed 1 (got %d)", n);
	CHECK(strcmp(chs[0].id, "UCchan00000000000000001") == 0, "channel id");
	CHECK(strcmp(chs[0].name, "Test Channel") == 0, "channel name");
	CHECK(strcmp(chs[0].handle, "@testhandle") == 0, "channel handle (%s)", chs[0].handle);
	CHECK(strcmp(chs[0].subscribers, "4.5M subscribers") == 0, "channel subscribers");
	CHECK(strstr(chs[0].cover, "yt3.ggpht.com") != NULL, "channel cover");

	// --- playlists ---
	g_search_body = SEARCH_PLAYLISTS;
	yt_playlist_t pls[4];
	n = yt_search_playlists("test", 0, pls, 4);
	CHECK(n == 1, "search playlists parsed 1 (got %d)", n);
	CHECK(strcmp(pls[0].id, "PLtest0000000000000000000000001") == 0, "playlist id");
	CHECK(strcmp(pls[0].title, "Test Playlist") == 0, "playlist title");
	CHECK(strcmp(pls[0].owner, "Test Owner") == 0, "playlist owner");
	CHECK(pls[0].video_count == 10, "playlist count %d", pls[0].video_count);
	CHECK(strstr(g_last_body, "EgIQA_ABAQ==") != NULL, "playlist search params");

	// --- channel videos ---
	g_browse_body = CHANNEL_VIDEOS;
	yt_video_t cv[4];
	n = yt_channel_videos("UCchan00000000000000001", 0, cv, 4);
	CHECK(n == 1, "channel videos parsed 1 (got %d)", n);
	CHECK(strcmp(cv[0].id, "chanvid00001") == 0, "channel video id");
	CHECK(strcmp(cv[0].title, "Channel Video") == 0, "channel video title");
	CHECK(cv[0].duration == 277, "channel video duration %d", cv[0].duration);
	CHECK(cv[0].channel[0] == '\0', "channel row has no byline (views/age row not mistaken)");
	CHECK(strstr(g_last_body, "\"params\":\"EgZ2aWRlb3PyBgQKAjoA\"") != NULL, "channel videos params");
	CHECK(yt_more_pages(), "channel videos continuation");
	g_browse_body = PLAYLIST_BROWSE;
	n = yt_playlist_videos("PLtest0000000000000000000000001", 0, cv, 4);
	CHECK(n == 1, "playlist videos parsed 1 (got %d)", n);
	CHECK(strcmp(cv[0].id, "plvid0000001") == 0, "playlist video id");
	CHECK(strcmp(cv[0].channel, "Playlist Owner") == 0, "playlist video byline (%s)", cv[0].channel);
	CHECK(cv[0].duration == 201, "playlist video duration %d", cv[0].duration);
	CHECK(strstr(g_last_body, "\"browseId\":\"VLPLtest0000000000000000000000001\"") != NULL, "playlist VL browse id");

	// --- details ---
	g_details_body = DETAILS_BODY;
	yt_details_t d;
	CHECK(yt_video_details("vid00000001", &d), "details ok");
	CHECK(strcmp(d.title, "Details Title") == 0, "details title");
	CHECK(strcmp(d.channel, "Details Channel") == 0, "details channel");
	CHECK(d.duration == 213, "details duration");
	CHECK(strcmp(d.views, "123456") == 0, "details views");
	CHECK(strcmp(d.description, "A description") == 0, "details description");
	CHECK(strstr(d.cover, "i.ytimg.com") != NULL, "details cover");

	// --- stream success (Opus preferred) ---
	g_player_body = PLAYER_OK;
	g_player_status = 200;
	yt_stream_t s;
	CHECK(yt_video_stream("vid00000001", &s), "stream ok");
	CHECK(strcmp(s.mime, "audio/opus") == 0, "stream chooses opus mime (%s)", s.mime);
	CHECK(s.content_length == 3433755, "stream content length %ld", s.content_length);
	CHECK(s.duration_secs == 213, "stream duration");
	CHECK(strcmp(s.title, "Stream Title") == 0, "stream title");
	CHECK(strcmp(s.channel, "Stream Channel") == 0, "stream channel");
	CHECK(strstr(g_last_url, "youtubei.googleapis.com/youtubei/v1/player") != NULL, "mobile player URL");
	CHECK(strstr(g_last_body, "\"videoId\":\"vid00000001\"") != NULL, "player body videoId");
	CHECK(strstr(g_last_headers, "X-Goog-Api-Format-Version: 2") != NULL, "player headers format 2");
	CHECK(strcmp(s.client, "visionos") == 0, "stream reports chosen client (%s)", s.client);
	// Excluding visionos must pick the next configured client (ios).
	yt_stream_t s2;
	memset(&s2, 0, sizeof(s2));
	CHECK(yt_video_stream_excluding("vid00000001", &s2, "visionos"), "excluding visionos picks ios");
	CHECK(strcmp(s2.client, "ios") == 0, "excluded stream reports ios (%s)", s2.client);
	CHECK(strstr(g_last_body, "\"clientName\":\"IOS\"") != NULL, "player body switched to IOS client");
	CHECK(!yt_video_stream_excluding("vid00000001", &s2, "visionos,ios"), "all clients excluded fails");
	CHECK(strstr(yt_last_error(), "No player client left") != NULL, "no-client message (%s)", yt_last_error());
	// AAC quality picks 140
	yt_set_quality(YT_QUALITY_AAC128);
	CHECK(yt_video_stream("vid00000001", &s), "stream ok aac");
	CHECK(strcmp(s.mime, "audio/aac") == 0, "stream chooses aac mime (%s)", s.mime);
	CHECK(s.content_length == 3449447, "stream aac length %ld", s.content_length);
	yt_set_quality(YT_QUALITY_OPUS160);

	// --- bot check ---
	g_player_body = PLAYER_BOT;
	CHECK(!yt_video_stream("vid00000001", &s), "bot check refused");
	CHECK(strcmp(yt_last_error(), "YouTube refused playback (bot check)") == 0, "bot check message (%s)",
		  yt_last_error());
	// HTTP 403 maps to the same message
	g_player_body = PLAYER_OK;
	g_player_status = 403;
	CHECK(!yt_video_stream("vid00000001", &s), "http 403 refused");
	CHECK(strcmp(yt_last_error(), "YouTube refused playback (bot check)") == 0, "http 403 bot message (%s)",
		  yt_last_error());
	g_player_status = 200;

	// --- ciphered only ---
	g_player_body = PLAYER_CIPHER;
	CHECK(!yt_video_stream("vid00000001", &s), "cipher-only refused");
	CHECK(strstr(yt_last_error(), "ciphered") != NULL, "cipher message (%s)", yt_last_error());

	// --- n-only URL used with warning flag ---
	g_player_body = PLAYER_N;
	CHECK(yt_video_stream("vid00000001", &s), "n-only url accepted with has_n");
	CHECK(s.has_n, "n flag set");

	yt_proxy_clear();
	CHECK(!g_proxy_active, "proxy cleared");
	yt_forget();
	printf("\n%s (%d failure%s)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures, g_failures == 1 ? "" : "s");
	return g_failures == 0 ? 0 : 1;
}
