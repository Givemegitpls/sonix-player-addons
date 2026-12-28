// Source: original for the youtube addon. The InnerTube request contexts and
// player client selections follow libre-tube/NewPipeExtractor (commit
// 894ae973d29b7c26502c72834bad636a72e345ca, GPL-3.0) and LibreTube (commit
// 4d53e4fe0e572314e1480074b67a32bc46177c7f, GPL-3.0), and the JSON walker /
// parser style is adapted from the youtubemusic addon in this tree
// (trianayulianto/sonix-ap80 main be54bfd15e356512c387aefed83d00f074f52f0a).
#ifndef YT_H
#define YT_H

#include <stdbool.h>
#include <stddef.h>

// Regular YouTube (www.youtube.com), spoken to directly over InnerTube in C:
// catalogue search/browse with the WEB client, video details with the WEB
// player endpoint, and audio-only playback through mobile player clients whose
// responses carry direct (unciphered) googlevideo URLs.
//
// No Piped, no NewPipeExtractor, no JavaScript engine and no account are used.
// There is no poToken generator here: the mobile clients listed in
// settings.ini are tried without one and an explicit bot-check refusal is
// reported as "YouTube refused playback (bot check)".

// ---------------------------------------------------------------------------
// Quality
// ---------------------------------------------------------------------------

// itag 251 (Opus ~136 kbps, WebM rewritten to Ogg Opus) or itag 140
// (AAC-LC ~130 kbps, fragmented MP4 rewritten to ADTS AAC). Both are audio-only
// adaptive streams; no video stream is ever downloaded.
typedef enum {
	YT_QUALITY_AAC128 = 0,
	YT_QUALITY_OPUS160 = 1,
	YT_QUALITY_OPUS70 = 2, // itag 250 (~70 kbps), lighter for slow tunnels
} yt_quality_t;

int yt_get_quality(void);
void yt_set_quality(int quality);
const char *yt_quality_name(int quality);
const char *yt_expected_mime(void);

// ---------------------------------------------------------------------------
// What the lists show
// ---------------------------------------------------------------------------

#define YT_TITLE_MAX 200
#define YT_NAME_MAX 128
#define YT_ID_MAX 48
#define YT_COVER_MAX 512
#define YT_URL_MAX 4096

typedef struct {
	char id[YT_ID_MAX]; // 11-character video id
	char title[YT_TITLE_MAX];
	char channel[YT_NAME_MAX];
	char channel_id[YT_ID_MAX];
	char cover[YT_COVER_MAX];
	char views[64];
	int duration; // seconds, 0 when unknown/live
	bool streamable;
} yt_video_t;

typedef struct {
	char id[YT_ID_MAX]; // UC...
	char name[YT_NAME_MAX];
	char handle[YT_NAME_MAX];
	char subscribers[64];
	char cover[YT_COVER_MAX];
} yt_channel_t;

typedef struct {
	char id[YT_ID_MAX]; // PL... (without the browse "VL" prefix)
	char title[YT_TITLE_MAX];
	char owner[YT_NAME_MAX];
	char cover[YT_COVER_MAX];
	int video_count;
} yt_playlist_t;

typedef struct {
	char id[YT_ID_MAX];
	char title[YT_TITLE_MAX];
	char channel[YT_NAME_MAX];
	char channel_id[YT_ID_MAX];
	char cover[YT_COVER_MAX];
	char views[64];
	char description[2048];
	int duration;
} yt_details_t;

typedef struct {
	char url[YT_URL_MAX];
	char mime[64];	 // normalized "audio/opus" or "audio/aac"
	char codecs[32]; // "opus" or "mp4a.40.2"
	int sample_rate;
	int bit_depth;
	int duration_secs;
	long content_length; // bytes, 0 when unknown
	char user_agent[200];
	char client[32]; // player client name that produced this URL
	char title[YT_TITLE_MAX];
	char channel[YT_NAME_MAX];
	char cover[YT_COVER_MAX];
	bool has_n; // URL carries YouTube's 'n' throttling parameter
} yt_stream_t;

// ---------------------------------------------------------------------------
// Settings/session state
// ---------------------------------------------------------------------------

// Reads settings (ytconf) and prepares state. No network.
void yt_init(void);
// Drops the remembered visitor id and thread state for addon unload.
void yt_forget(void);

// Why the last call on this thread failed, fit to display. Empty on success.
const char *yt_last_error(void);

// ---------------------------------------------------------------------------
// Requests. Each blocks; call from worker threads only. Return the number of
// items written or -1 on error (0 when there is no next page).
// ---------------------------------------------------------------------------

int yt_search_videos(const char *query, int offset, yt_video_t *out, int max);
int yt_search_channels(const char *query, int offset, yt_channel_t *out, int max);
int yt_search_playlists(const char *query, int offset, yt_playlist_t *out, int max);

// YouTube's own recommendation feed and trending endpoint. Both are implemented
// against the InnerTube endpoints NewPipeExtractor uses (FEwhat_to_watch,
// FEtrending); YouTube may answer them with a sign-in/history notice or a
// region refusal for anonymous clients, which is surfaced as an error/text.
int yt_home(int offset, yt_video_t *out, int max);
int yt_trending(int offset, yt_video_t *out, int max);

int yt_channel_videos(const char *channel_id, int offset, yt_video_t *out, int max);
int yt_playlist_videos(const char *playlist_id, int offset, yt_video_t *out, int max);

// Whether the previous request on this thread left a continuation behind.
bool yt_more_pages(void);

// Title/channel/thumbnail/duration/views/description via the WEB player
// endpoint (works even when that endpoint's playability is UNPLAYABLE).
bool yt_video_details(const char *video_id, yt_details_t *out);

// Asks the configured mobile player clients for a direct audio stream URL.
// On refusal due to YouTube's bot check, yt_last_error() is
// "YouTube refused playback (bot check)".
bool yt_video_stream(const char *video_id, yt_stream_t *out);
// Same but skips player client names listed in `excluded` (comma separated).
// Used when YouTube refuses media for one client's URL (HTTP 403): a fresh
// player response from another client gives a new URL. If every configured
// client is excluded the call fails with "No player client left to try".
bool yt_video_stream_excluding(const char *video_id, yt_stream_t *out, const char *excluded);

// Builds the canonical thumbnail URL for a video id.
void yt_cover_for_video(const char *video_id, char *out, size_t size);

// The player's HTTP layer (http.c) applies the active global proxy to every
// request by itself; the addon has no proxy setting of its own and neither
// installs nor clears the slot. yt_proxy_apply() only logs whether a proxy is
// active; yt_proxy_clear() does nothing.
bool yt_proxy_apply(void);
void yt_proxy_clear(void);

#endif /* YT_H */
