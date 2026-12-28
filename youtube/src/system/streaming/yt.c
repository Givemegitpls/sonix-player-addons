// Source: original InnerTube client for the youtube addon, written for the
// Sonix addon API 2.
//
// Provenance and adaptation:
//   * Request contexts, endpoint URLs, client versions and the search/browse
//     shapes follow libre-tube/NewPipeExtractor (GPL-3.0), commit
//     894ae973d29b7c26502c72834bad636a72e345ca, especially ClientsConstants,
//     InnertubeClientRequestInfo, YoutubeParsingHelper, YoutubeStreamHelper,
//     YoutubeSearchExtractor, YoutubeChannelTabExtractor, YoutubePlaylistExtractor
//     and the YoutubeTrendingExtractor. LibreTube (GPL-3.0, commit
//     4d53e4fe0e572314e1480074b67a32bc46177c7f) was inspected for its
//     NewPipeDownloader/poToken handling; no Android/Java is used here.
//   * The JSON token walker, error handling and the overall layout are adapted
//     from addons/youtubemusic/src/system/streaming/ytm.{c,h} in this tree
//     (trianayulianto/sonix-ap80, branch main, commit
//     be54bfd15e356512c387aefed83d00f074f52f0a, GPL-3.0).
//   * No poToken is generated: there is no JavaScript engine on the device.
//     Direct audio URLs were returned by the mobile clients in settings.ini
//     without one (verified live December 2026); bot-check refusals become
//     "YouTube refused playback (bot check)".
#include "yt.h"

#include <ctype.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "src/system/core/json.h"
#include "src/system/net/http.h"
#include "src/system/streaming/ytconf.h"

#define YT_TIMEOUT_SECS 20
#define YT_BODY_LIMIT (4 * 1024 * 1024)

#define YT_WEB_API "https://www.youtube.com/youtubei/v1/"
#define YT_MOBILE_API "https://youtubei.googleapis.com/youtubei/v1/"

// NewPipeExtractor ClientsConstants, commit 894ae97.
#define YT_WEB_VERSION "2.20260120.01.00"
#define YT_WEB_CLIENT_ID "1"
#define YT_UA_DESKTOP                                                                                                 \
	"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 "           \
	"Safari/537.36"

#define YT_PLAYER_CLIENTS_DEFAULT "visionos,visionos_102,ios,android_vr_old,android_vr"

// ---------------------------------------------------------------------------
// state
// ---------------------------------------------------------------------------

static int quality = YT_QUALITY_OPUS160;
static char hl[8] = "en";
static char gl[8] = "US";
static char player_clients[256] = YT_PLAYER_CLIENTS_DEFAULT;

static __thread char last_error[256];

static void set_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_error(const char *fmt, ...) {
	va_list args;
	va_start(args, fmt);
	vsnprintf(last_error, sizeof(last_error), fmt, args);
	va_end(args);
}

static void clear_error(void) { last_error[0] = '\0'; }

const char *yt_last_error(void) { return last_error; }

static bool contains_ci(const char *hay, const char *needle) {
	if (!hay || !needle || !needle[0]) {
		return false;
	}
	size_t n = strlen(needle);
	for (const char *p = hay; *p; p++) {
		if (strncasecmp(p, needle, n) == 0) {
			return true;
		}
	}
	return false;
}

// ---------------------------------------------------------------------------
// quality
// ---------------------------------------------------------------------------

int yt_get_quality(void) { return quality; }

void yt_set_quality(int q) {
	if (q != YT_QUALITY_AAC128 && q != YT_QUALITY_OPUS160 && q != YT_QUALITY_OPUS70) {
		return;
	}
	quality = q;
	ytconf_set_int("quality", quality);
}

const char *yt_quality_name(int q) {
	if (q == YT_QUALITY_AAC128) {
		return "AAC 128";
	}
	return q == YT_QUALITY_OPUS70 ? "Opus 70" : "Opus 160";
}

const char *yt_expected_mime(void) { return quality == YT_QUALITY_AAC128 ? "audio/aac" : "audio/opus"; }

void yt_cover_for_video(const char *video_id, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	if (!video_id || !video_id[0]) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "https://i.ytimg.com/vi/%s/hqdefault.jpg", video_id);
}

// ---------------------------------------------------------------------------
// proxy (player-global proxy slot)
// ---------------------------------------------------------------------------
//
// Policy for the whole player: every network request goes through the
// player's active proxy (whatever proxy addon set the global slot, for example
// a VPN client) when one is set, and directly when none is set. The player's
// HTTP layer already does that from its global slot; this addon must neither
// install a proxy of its own nor clear one somebody else set.

bool yt_proxy_apply(void) {
	fprintf(stderr, "youtube: %s\n", http_proxy_active() ? "using the active player proxy"
													   : "no proxy active; using a direct connection");
	return true;
}

void yt_proxy_clear(void) {
	// The global proxy belongs to whichever proxy addon set it; nothing of
	// ours is installed.
}

static bool proxy_ready(void) { return true; }

// ---------------------------------------------------------------------------
// small text helpers
// ---------------------------------------------------------------------------

static void json_escape(const char *s, char *out, size_t size) {
	size_t n = 0;
	if (!out || size == 0) {
		return;
	}
	for (; s && *s && n + 7 < size; s++) {
		unsigned char c = (unsigned char)*s;
		if (c == '"' || c == '\\') {
			out[n++] = '\\';
			out[n++] = (char)c;
		} else if (c < 0x20) {
			n += (size_t)snprintf(out + n, size - n, "\\u%04x", c);
		} else {
			out[n++] = (char)c;
		}
	}
	out[n] = '\0';
}

static void random_nonce(char out[17]) {
	static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	uint32_t x = (uint32_t)ts.tv_nsec ^ ((uint32_t)ts.tv_sec << 7) ^ (uint32_t)getpid();
	for (int i = 0; i < 16; i++) {
		x = x * 1664525u + 1013904223u;
		out[i] = alphabet[(x >> 16) % 62];
	}
	out[16] = '\0';
}

static int hex_digit(int c) {
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

static void url_decode_into(const char *in, char *out, size_t size) {
	size_t n = 0;
	if (!out || size == 0) {
		return;
	}
	for (const char *p = in ? in : ""; *p && n + 1 < size; p++) {
		if (*p == '%' && p[1] && p[2]) {
			int hi = hex_digit((unsigned char)p[1]);
			int lo = hex_digit((unsigned char)p[2]);
			if (hi >= 0 && lo >= 0) {
				out[n++] = (char)((hi << 4) | lo);
				p += 2;
				continue;
			}
		} else if (*p == '+') {
			out[n++] = ' ';
			continue;
		}
		out[n++] = *p;
	}
	out[n] = '\0';
}

static bool url_has_n_param(const char *url) {
	if (!url) {
		return false;
	}
	const char *q = strchr(url, '?');
	if (!q) {
		return false;
	}
	for (const char *p = q; *p; p++) {
		if ((p == q && strncmp(p + 1, "n=", 2) == 0) || (p[0] == '&' && strncmp(p + 1, "n=", 2) == 0)) {
			return true;
		}
	}
	return false;
}

// Parses a signatureCipher/cipher query string. Only a direct `url` (or a
// cipher with no `s`, which does not happen in practice) can be used: an
// obfuscated `s` requires running YouTube's JavaScript player, which this
// device has no engine for. Refusing it clearly is better than building a URL
// that returns 403.
static bool cipher_url(const char *cipher, char *out, size_t size) {
	if (!cipher || !cipher[0] || !out || size == 0) {
		return false;
	}
	out[0] = '\0';
	char *copy = malloc(strlen(cipher) + 1);
	if (!copy) {
		return false;
	}
	snprintf(copy, strlen(cipher) + 1, "%s", cipher);
	char url[YT_URL_MAX] = "";
	char s[128] = "";
	bool have_s = false;
	char *save = NULL;
	for (char *part = strtok_r(copy, "&", &save); part; part = strtok_r(NULL, "&", &save)) {
		char *eq = strchr(part, '=');
		if (!eq) {
			continue;
		}
		*eq = '\0';
		char key[32];
		char value[YT_URL_MAX];
		url_decode_into(part, key, sizeof(key));
		url_decode_into(eq + 1, value, sizeof(value));
		if (strcmp(key, "url") == 0) {
			snprintf(url, sizeof(url), "%s", value);
		} else if (strcmp(key, "s") == 0) {
			snprintf(s, sizeof(s), "%.*s", (int)sizeof(s) - 1, value);
			have_s = s[0] != '\0';
		}
	}
	free(copy);
	if (!url[0]) {
		return false;
	}
	if (have_s) {
		return false; // ciphered signature: needs JS deobfuscation
	}
	if (strlen(url) >= size) {
		return false;
	}
	snprintf(out, size, "%s", url);
	return true;
}

// ---------------------------------------------------------------------------
// visitorData
// ---------------------------------------------------------------------------

static pthread_mutex_t visitor_lock = PTHREAD_MUTEX_INITIALIZER;
static char visitor_id[512];

static bool visitor_copy(char *out, size_t size) {
	if (!out || size == 0) {
		return false;
	}
	pthread_mutex_lock(&visitor_lock);
	snprintf(out, size, "%s", visitor_id);
	pthread_mutex_unlock(&visitor_lock);
	return out[0] != '\0';
}

static void visitor_store(const char *value) {
	if (!value || !value[0]) {
		return;
	}
	pthread_mutex_lock(&visitor_lock);
	snprintf(visitor_id, sizeof(visitor_id), "%s", value);
	pthread_mutex_unlock(&visitor_lock);
}

static void visitor_clear(void) {
	pthread_mutex_lock(&visitor_lock);
	visitor_id[0] = '\0';
	pthread_mutex_unlock(&visitor_lock);
}

static void update_visitor_from_doc(const json_doc_t *doc) {
	int root = json_root(doc);
	int rc = json_get(doc, root, "responseContext");
	if (rc < 0) {
		return;
	}
	char v[512] = "";
	if (json_obj_str(doc, rc, "visitorData", v, sizeof(v)) && v[0]) {
		visitor_store(v);
	}
}

// ---------------------------------------------------------------------------
// HTTP helpers
// ---------------------------------------------------------------------------

static bool post_text_raw(const char *url, const char *body, const char *headers, char **out, int *status_out) {
	if (!out) {
		return false;
	}
	*out = NULL;
	if (status_out) {
		*status_out = 0;
	}
	if (!proxy_ready()) {
		return false;
	}
	http_req_t req = {0};
	req.method = "POST";
	req.body = body;
	req.content_type = "application/json";
	req.extra_headers = headers;
	req.want_error_body = true;
	size_t len = 0;
	int status = 0;
	bool ok = http_request(url, &req, out, &len, YT_BODY_LIMIT, YT_TIMEOUT_SECS, &status);
	if (status_out) {
		*status_out = status;
	}
	if (!ok || !*out) {
		const char *why = http_last_error();
		if (!last_error[0]) {
			set_error("%s", why && why[0] ? why : "Could not reach YouTube");
		}
		free(*out);
		*out = NULL;
		return false;
	}
	return true;
}

static void json_error_message(const char *text, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	out[0] = '\0';
	json_doc_t doc;
	if (!text || !json_parse(text, &doc)) {
		return;
	}
	int root = json_root(&doc);
	int err = json_get(&doc, root, "error");
	if (err >= 0) {
		json_obj_str(&doc, err, "message", out, size);
	}
	json_free(&doc);
}

// POST and parse a 2xx JSON response. On failure *text is NULL and last_error
// is set. 403/429 is reported as a bot-check refusal.
static bool post_json_url(const char *url, const char *body, const char *headers, char **text, json_doc_t *doc) {
	char *raw = NULL;
	int status = 0;
	if (!post_text_raw(url, body, headers, &raw, &status)) {
		return false;
	}
	if (status == 403 || status == 429) {
		set_error("YouTube refused the request (bot check)");
		free(raw);
		return false;
	}
	if (status < 200 || status >= 300) {
		char msg[160] = "";
		json_error_message(raw, msg, sizeof(msg));
		if (msg[0]) {
			set_error("YouTube answered with HTTP %d: %s", status, msg);
		} else {
			set_error("YouTube answered with HTTP %d", status);
		}
		free(raw);
		return false;
	}
	if (!json_parse(raw, doc)) {
		set_error("YouTube sent an unreadable reply");
		free(raw);
		return false;
	}
	*text = raw;
	return true;
}

// ---------------------------------------------------------------------------
// player clients (contexts adapted from NewPipeExtractor / youtubemusic)
// ---------------------------------------------------------------------------

typedef struct {
	const char *name;
	const char *id;
	const char *client_name;
	const char *version;
	const char *ctx_fields; // JSON fields after clientName/clientVersion/hl/gl
	const char *agent;
} player_client_t;

static const player_client_t PLAYER_CLIENTS[] = {
	{"android_vr", "28", "ANDROID_VR", "1.64.34",
	 ",\"platform\":\"MOBILE\",\"deviceMake\":\"Pico\",\"deviceModel\":\"A8110\",\"osName\":\"Android\","
	 "\"osVersion\":\"10\",\"androidSdkVersion\":29",
	 "com.google.android.apps.youtube.vr.pico/1.64.34 (Linux; U; Android 10; en_US; A8110 Build/5.13.7)"},
	{"visionos", "101", "VISIONOS", "1.03",
	 ",\"platform\":\"MOBILE\",\"clientScreen\":\"WATCH\",\"deviceMake\":\"Apple\",\"deviceModel\":"
	 "\"RealityDevice17,1\",\"osName\":\"visionOS\",\"osVersion\":\"26.6.1\"",
	 "com.google.visionos.youtube/1.03 (RealityDevice17,1; U; CPU visionOS 26_6_1 like Mac OS X; en_US) gzip"},
	{"visionos_102", "101", "VISIONOS", "1.02",
	 ",\"platform\":\"MOBILE\",\"clientScreen\":\"WATCH\",\"deviceMake\":\"Apple\",\"deviceModel\":"
	 "\"RealityDevice14,1\",\"osName\":\"visionOS\",\"osVersion\":\"25.6.0.23O471\"",
	 "com.google.visionos.youtube/1.02(RealityDevice14,1; U; CPU visionOS 25_6_0 like Mac OS X; US)"},
	{"android_vr_old", "28", "ANDROID_VR", "1.62.27",
	 ",\"platform\":\"MOBILE\",\"deviceMake\":\"Oculus\",\"deviceModel\":\"Quest 3\",\"osName\":\"Android\","
	 "\"osVersion\":\"12L\",\"androidSdkVersion\":32",
	 "com.google.android.apps.youtube.vr.oculus/1.62.27 (Linux; U; Android 12L; eureka-user "
	 "Build/SQ3A.220605.009.A1) gzip"},
	{"ios", "5", "IOS", "21.03.2",
	 ",\"platform\":\"MOBILE\",\"clientScreen\":\"WATCH\",\"deviceMake\":\"Apple\",\"deviceModel\":"
	 "\"iPhone16,2\",\"osName\":\"iOS\",\"osVersion\":\"18.7.2.22H124\"",
	 "com.google.ios.youtube/21.03.2(iPhone16,2; U; CPU iOS 18_7_2 like Mac OS X; US)"},
};

static const player_client_t *find_client(const char *name) {
	for (size_t i = 0; i < sizeof(PLAYER_CLIENTS) / sizeof(PLAYER_CLIENTS[0]); i++) {
		if (strcmp(PLAYER_CLIENTS[i].name, name) == 0) {
			return &PLAYER_CLIENTS[i];
		}
	}
	return NULL;
}

static void build_client_json(const char *client_name, const char *version, const char *ctx_fields, const char *visitor,
							  char *out, size_t size) {
	char esc_hl[32], esc_gl[32], esc_vis[1200];
	json_escape(hl, esc_hl, sizeof(esc_hl));
	json_escape(gl, esc_gl, sizeof(esc_gl));
	json_escape(visitor ? visitor : "", esc_vis, sizeof(esc_vis));
	char vfrag[1260];
	if (esc_vis[0]) {
		snprintf(vfrag, sizeof(vfrag), ",\"visitorData\":\"%s\"", esc_vis);
	} else {
		vfrag[0] = '\0';
	}
	snprintf(out, size,
			 "{\"clientName\":\"%s\",\"clientVersion\":\"%s\",\"hl\":\"%s\",\"gl\":\"%s\",\"utcOffsetMinutes\":0%s%s}",
			 client_name, version, esc_hl, esc_gl, ctx_fields ? ctx_fields : "", vfrag);
}

static void web_headers(const char *visitor, char *out, size_t size) {
	char vh[700];
	if (visitor && visitor[0]) {
		snprintf(vh, sizeof(vh), "X-Goog-Visitor-Id: %s\r\n", visitor);
	} else {
		vh[0] = '\0';
	}
	snprintf(out, size,
			 "User-Agent: " YT_UA_DESKTOP "\r\nOrigin: https://www.youtube.com\r\nReferer: "
			 "https://www.youtube.com/\r\nX-YouTube-Client-Name: " YT_WEB_CLIENT_ID
			 "\r\nX-YouTube-Client-Version: " YT_WEB_VERSION "\r\n%s",
			 vh);
}

static void mobile_headers(const player_client_t *c, const char *visitor, char *out, size_t size) {
	char vh[700];
	if (visitor && visitor[0]) {
		snprintf(vh, sizeof(vh), "X-Goog-Visitor-Id: %s\r\n", visitor);
	} else {
		vh[0] = '\0';
	}
	snprintf(out, size,
			 "User-Agent: %s\r\nX-Goog-Api-Format-Version: 2\r\nX-YouTube-Client-Name: %s\r\n"
			 "X-YouTube-Client-Version: %s\r\nOrigin: https://youtubei.googleapis.com\r\n%s",
			 c->agent, c->id, c->version, vh);
}

static bool fetch_visitor_mobile(const player_client_t *c) {
	char client[2048];
	build_client_json(c->client_name, c->version, c->ctx_fields, "", client, sizeof(client));
	char body[2600];
	snprintf(body, sizeof(body),
			 "{\"context\":{\"client\":%s,\"user\":{\"lockedSafetyMode\":false},\"request\":{\"useSsl\":true,"
			 "\"internalExperimentFlags\":[]}},\"fetchLiveState\":false}",
			 client);
	char headers[900];
	mobile_headers(c, "", headers, sizeof(headers));
	char *text = NULL;
	int status = 0;
	if (!post_text_raw(YT_MOBILE_API "visitor_id?prettyPrint=false", body, headers, &text, &status)) {
		free(text);
		return false;
	}
	bool ok = false;
	if (status == 200 && text) {
		json_doc_t doc;
		if (json_parse(text, &doc)) {
			int root = json_root(&doc);
			int rc = json_get(&doc, root, "responseContext");
			char v[512] = "";
			if (rc >= 0 && json_obj_str(&doc, rc, "visitorData", v, sizeof(v)) && v[0]) {
				visitor_store(v);
				ok = true;
			}
			json_free(&doc);
		}
	}
	free(text);
	return ok;
}

static bool ensure_visitor(const player_client_t *c) {
	char current[512];
	if (visitor_copy(current, sizeof(current))) {
		return true;
	}
	bool ok = false;
	if (c) {
		ok = fetch_visitor_mobile(c);
	}
	if (!ok) {
		const player_client_t *first = &PLAYER_CLIENTS[0];
		ok = fetch_visitor_mobile(first);
	}
	return ok;
}

static bool web_call(const char *endpoint, const char *fields, char **text, json_doc_t *doc) {
	char visitor[512] = "";
	visitor_copy(visitor, sizeof(visitor));
	if (!visitor[0]) {
		ensure_visitor(NULL);
		visitor_copy(visitor, sizeof(visitor));
	}
	char client[2600];
	build_client_json("WEB", YT_WEB_VERSION, ",\"platform\":\"DESKTOP\"", visitor, client, sizeof(client));
	size_t fields_len = fields ? strlen(fields) : 0;
	size_t cap = strlen(client) + fields_len + 384;
	char *body = malloc(cap);
	if (!body) {
		set_error("Out of memory");
		return false;
	}
	snprintf(body, cap,
			 "{\"context\":{\"client\":%s,\"user\":{\"lockedSafetyMode\":false},\"request\":{\"useSsl\":true,"
			 "\"internalExperimentFlags\":[]}}%s%s}",
			 client, fields_len ? "," : "", fields ? fields : "");
	char headers[1200];
	web_headers(visitor, headers, sizeof(headers));
	char url[256];
	snprintf(url, sizeof(url), YT_WEB_API "%s?prettyPrint=false", endpoint);
	bool ok = post_json_url(url, body, headers, text, doc);
	free(body);
	if (ok) {
		update_visitor_from_doc(doc);
	}
	return ok;
}

// ---------------------------------------------------------------------------
// JSON tree helpers (same style as youtubemusic's ytm.c)
// ---------------------------------------------------------------------------

static bool key_is(const json_doc_t *doc, int tok, const char *key) {
	const json_tok_t *t = &doc->toks[tok];
	size_t n = strlen(key);
	return t->type == JSON_STRING && (size_t)(t->end - t->start) == n && memcmp(doc->text + t->start, key, n) == 0;
}

static bool is_key(const json_doc_t *doc, int tok) {
	if (tok < 0 || tok >= doc->count) {
		return false;
	}
	int p = doc->toks[tok].parent;
	return doc->toks[tok].type == JSON_STRING && p >= 0 && doc->toks[p].type == JSON_OBJECT;
}

static int tok_end(const json_doc_t *doc, int tok) {
	int end = doc->toks[tok].end;
	int i = tok + 1;
	while (i < doc->count && doc->toks[i].start < end) {
		i++;
	}
	return i;
}

static int find_in(const json_doc_t *doc, int tok, int from, const char *key) {
	int end = tok_end(doc, tok);
	for (int i = from + 1; i < end; i++) {
		if (is_key(doc, i) && key_is(doc, i, key)) {
			return i + 1 < doc->count ? i + 1 : -1;
		}
	}
	return -1;
}


// The concatenated text of {"content":...}, {"simpleText":...} or {"runs":[...]}.
static void text_of(const json_doc_t *doc, int obj, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	out[0] = '\0';
	if (obj < 0 || obj >= doc->count) {
		return;
	}
	if (doc->toks[obj].type == JSON_STRING) {
		json_str(doc, obj, out, size);
		return;
	}
	if (doc->toks[obj].type != JSON_OBJECT) {
		return;
	}
	int simple = json_get(doc, obj, "simpleText");
	if (simple >= 0 && json_str(doc, simple, out, size) && out[0]) {
		return;
	}
	int content = json_get(doc, obj, "content");
	if (content >= 0 && doc->toks[content].type == JSON_STRING) {
		json_str(doc, content, out, size);
		if (out[0]) {
			return;
		}
	}
	int text = json_get(doc, obj, "text");
	if (text >= 0 && doc->toks[text].type == JSON_STRING) {
		json_str(doc, text, out, size);
		if (out[0]) {
			return;
		}
	}
	int runs = json_get(doc, obj, "runs");
	int n = json_len(doc, runs);
	size_t used = 0;
	out[0] = '\0';
	for (int i = 0; i < n && used + 1 < size; i++) {
		int run = json_at(doc, runs, i);
		char piece[512];
		piece[0] = '\0';
		if (json_obj_str(doc, run, "text", piece, sizeof(piece)) && piece[0]) {
			used += (size_t)snprintf(out + used, size - used, "%s", piece);
		} else if (json_obj_str(doc, run, "content", piece, sizeof(piece)) && piece[0]) {
			used += (size_t)snprintf(out + used, size - used, "%s", piece);
		}
	}
}

static void text_at(const json_doc_t *doc, int obj, const char *key, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	out[0] = '\0';
	int t = json_get(doc, obj, key);
	if (t >= 0) {
		text_of(doc, t, out, size);
	}
}

// Within `tok`, looks for an array value under `key` whose elements are
// objects carrying a "url" string, and keeps the last (largest) URL found.
static bool urls_array_in(const json_doc_t *doc, int tok, const char *key, char *out, size_t size) {
	int end = tok_end(doc, tok);
	bool found = false;
	for (int i = tok + 1; i < end; i++) {
		if (!is_key(doc, i) || !key_is(doc, i, key)) {
			continue;
		}
		int arr = i + 1;
		if (arr >= doc->count || doc->toks[arr].type != JSON_ARRAY) {
			continue;
		}
		int n = json_len(doc, arr);
		for (int k = 0; k < n; k++) {
			int el = json_at(doc, arr, k);
			if (el < 0 || doc->toks[el].type != JSON_OBJECT) {
				continue;
			}
			int ut = json_get(doc, el, "url");
			if (ut >= 0 && doc->toks[ut].type == JSON_STRING) {
				char url[YT_COVER_MAX];
				if (json_str(doc, ut, url, sizeof(url)) && url[0]) {
					snprintf(out, size, "%s", url);
					found = true;
				}
			}
		}
	}
	return found;
}

static void cover_from(const json_doc_t *doc, int tok, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	out[0] = '\0';
	if (tok < 0 || doc->toks[tok].type != JSON_OBJECT) {
		return;
	}
	if (urls_array_in(doc, tok, "thumbnails", out, size)) {
		return;
	}
	int ci = find_in(doc, tok, tok, "contentImage");
	if (ci >= 0 && urls_array_in(doc, ci, "sources", out, size)) {
		return;
	}
	// Icons also have "sources" arrays without urls (clientResource); the
	// helper skips those and keeps looking for a real image.
	urls_array_in(doc, tok, "sources", out, size);
}

// "3:45" or "1:02:03" -> seconds; 0 when not a duration.
static int parse_duration(const char *s) {
	if (!s || !s[0]) {
		return 0;
	}
	int total = 0, parts = 0;
	const char *p = s;
	while (*p) {
		if (!isdigit((unsigned char)*p)) {
			return 0;
		}
		int v = 0;
		while (isdigit((unsigned char)*p)) {
			v = v * 10 + (*p - '0');
			p++;
		}
		total = total * 60 + v;
		parts++;
		if (*p == ':') {
			p++;
		} else if (*p) {
			return 0;
		}
	}
	return parts >= 2 ? total : 0;
}

// Iterates every object under key `name` anywhere in the document.
typedef bool (*renderer_cb)(const json_doc_t *doc, int obj, void *user);

static void for_each_renderer(const json_doc_t *doc, const char *name, renderer_cb each, void *user) {
	for (int i = 0; i < doc->count; i++) {
		if (is_key(doc, i) && key_is(doc, i, name) && i + 1 < doc->count && doc->toks[i + 1].type == JSON_OBJECT) {
			if (!each(doc, i + 1, user)) {
				return;
			}
			i = tok_end(doc, i + 1) - 1;
		}
	}
}

// Iterates objects stored under key `name` without skipping other renderers;
// used to find a single badge inside a lockup.
static int find_first_object_with_text(const json_doc_t *doc, int tok, const char *key, bool want_duration,
										char *text_out, size_t text_size) {
	int end = tok_end(doc, tok);
	for (int i = tok + 1; i < end; i++) {
		if (!is_key(doc, i) || !key_is(doc, i, key)) {
			continue;
		}
		int obj = i + 1;
		if (obj >= doc->count || doc->toks[obj].type != JSON_OBJECT) {
			continue;
		}
		char text[64] = "";
		text_at(doc, obj, "text", text, sizeof(text));
		if (!text[0]) {
			continue;
		}
		if (want_duration) {
			if (parse_duration(text) > 0) {
				if (text_out && text_size) {
					snprintf(text_out, text_size, "%s", text);
				}
				return obj;
			}
		} else if (text_out && text_size) {
			snprintf(text_out, text_size, "%s", text);
			return obj;
		}
	}
	return -1;
}

// ---------------------------------------------------------------------------
// videos / channels / playlists from renderers
// ---------------------------------------------------------------------------

static bool video_from_renderer(const json_doc_t *doc, int vr, yt_video_t *v) {
	memset(v, 0, sizeof(*v));
	json_obj_str(doc, vr, "videoId", v->id, sizeof(v->id));
	if (!v->id[0]) {
		return false;
	}
	text_at(doc, vr, "title", v->title, sizeof(v->title));
	int ot = json_get(doc, vr, "ownerText");
	if (ot < 0) {
		ot = json_get(doc, vr, "longBylineText");
	}
	if (ot < 0) {
		ot = json_get(doc, vr, "shortBylineText");
	}
	if (ot >= 0) {
		text_of(doc, ot, v->channel, sizeof(v->channel));
		int runs = json_get(doc, ot, "runs");
		int r0 = json_at(doc, runs, 0);
		if (r0 >= 0) {
			int be = find_in(doc, r0, r0, "browseEndpoint");
			if (be >= 0) {
				json_obj_str(doc, be, "browseId", v->channel_id, sizeof(v->channel_id));
			}
		}
	}
	char len[32] = "";
	text_at(doc, vr, "lengthText", len, sizeof(len));
	v->duration = parse_duration(len);
	text_at(doc, vr, "viewCountText", v->views, sizeof(v->views));
	int thumb = json_get(doc, vr, "thumbnail");
	if (thumb >= 0) {
		cover_from(doc, thumb, v->cover, sizeof(v->cover));
	}
	if (!v->cover[0]) {
		yt_cover_for_video(v->id, v->cover, sizeof(v->cover));
	}
	v->streamable = true;
	return true;
}

static bool video_from_lockup(const json_doc_t *doc, int lm, yt_video_t *v) {
	char ctype[96] = "";
	json_obj_str(doc, lm, "contentType", ctype, sizeof(ctype));
	if (!strstr(ctype, "VIDEO")) {
		return false;
	}
	memset(v, 0, sizeof(*v));
	json_obj_str(doc, lm, "contentId", v->id, sizeof(v->id));
	if (!v->id[0]) {
		return false;
	}
	int md = json_path(doc, lm, "metadata.lockupMetadataViewModel");
	if (md < 0) {
		return false;
	}
	text_at(doc, md, "title", v->title, sizeof(v->title));
	if (!v->title[0]) {
		// Older lockups put runs under title.
		int title = json_get(doc, md, "title");
		text_of(doc, title, v->title, sizeof(v->title));
	}
	int rows = json_path(doc, md, "metadata.contentMetadataViewModel.metadataRows");
	int nrows = json_len(doc, rows);
	for (int r = 0; r < nrows; r++) {
		int row = json_at(doc, rows, r);
		if (row < 0) {
			continue;
		}
		int ext = json_get(doc, row, "lockupContentMetadataRowExtension");
		char ext_type[64] = "";
		if (ext >= 0) {
			json_obj_str(doc, ext, "contentType", ext_type, sizeof(ext_type));
		}
		bool byline = strstr(ext_type, "BYLINE") != NULL;
		int parts = json_get(doc, row, "metadataParts");
		int np = json_len(doc, parts);
		for (int p = 0; p < np; p++) {
			int part = json_at(doc, parts, p);
			int text_tok = part >= 0 ? json_get(doc, part, "text") : -1;
			char text[YT_TITLE_MAX];
			text[0] = '\0';
			text_of(doc, text_tok, text, sizeof(text));
			if (!text[0]) {
				continue;
			}
			bool looks_like_byline = byline || (r == 0 && np == 1 && !contains_ci(text, "view") &&
												!contains_ci(text, "ago"));
			if (looks_like_byline && !v->channel[0] && strcasecmp(text, "Playlist") != 0 &&
				strcasecmp(text, "Video") != 0 && strcasecmp(text, "Song") != 0) {
				snprintf(v->channel, sizeof(v->channel), "%.*s", (int)sizeof(v->channel) - 1, text);
			}
			if (contains_ci(text, "view") && !v->views[0]) {
				snprintf(v->views, sizeof(v->views), "%.*s", (int)sizeof(v->views) - 1, text);
			}
		}
	}
	char badge[64] = "";
	if (find_first_object_with_text(doc, lm, "thumbnailBadgeViewModel", true, badge, sizeof(badge)) >= 0) {
		v->duration = parse_duration(badge);
	}
	int ci = json_get(doc, lm, "contentImage");
	if (ci >= 0) {
		cover_from(doc, ci, v->cover, sizeof(v->cover));
	}
	if (!v->cover[0]) {
		yt_cover_for_video(v->id, v->cover, sizeof(v->cover));
	}
	v->streamable = true;
	return true;
}

static bool channel_from_renderer(const json_doc_t *doc, int cr, yt_channel_t *c) {
	memset(c, 0, sizeof(*c));
	json_obj_str(doc, cr, "channelId", c->id, sizeof(c->id));
	if (!c->id[0]) {
		int nav = json_get(doc, cr, "navigationEndpoint");
		int be = nav >= 0 ? find_in(doc, nav, nav, "browseEndpoint") : -1;
		if (be >= 0) {
			json_obj_str(doc, be, "browseId", c->id, sizeof(c->id));
		}
	}
	if (!c->id[0]) {
		return false;
	}
	text_at(doc, cr, "title", c->name, sizeof(c->name));
	if (!c->name[0]) {
		char desc[YT_TITLE_MAX];
		text_at(doc, cr, "descriptionSnippet", desc, sizeof(desc));
		if (desc[0]) {
			snprintf(c->name, sizeof(c->name), "%.*s", (int)sizeof(c->name) - 1, desc);
		}
	}
	char a[96] = "", b[96] = "";
	text_at(doc, cr, "subscriberCountText", a, sizeof(a));
	text_at(doc, cr, "videoCountText", b, sizeof(b));
	// The web renderer names these two inversely in some responses; sort by
	// content rather than trusting the key: a '@' is the handle, "subscriber"
	// is the audience figure.
	if (contains_ci(a, "subscriber")) {
		snprintf(c->subscribers, sizeof(c->subscribers), "%.*s", (int)sizeof(c->subscribers) - 1, a);
		snprintf(c->handle, sizeof(c->handle), "%s", b);
	} else {
		snprintf(c->handle, sizeof(c->handle), "%s", a);
		snprintf(c->subscribers, sizeof(c->subscribers), "%.*s", (int)sizeof(c->subscribers) - 1, b);
	}
	int thumb = json_get(doc, cr, "thumbnail");
	if (thumb >= 0) {
		cover_from(doc, thumb, c->cover, sizeof(c->cover));
	}
	return c->name[0] != '\0';
}

static bool playlist_from_lockup(const json_doc_t *doc, int lm, yt_playlist_t *p) {
	char ctype[96] = "";
	json_obj_str(doc, lm, "contentType", ctype, sizeof(ctype));
	if (!strstr(ctype, "PLAYLIST")) {
		return false;
	}
	memset(p, 0, sizeof(*p));
	json_obj_str(doc, lm, "contentId", p->id, sizeof(p->id));
	if (!p->id[0]) {
		return false;
	}
	int md = json_path(doc, lm, "metadata.lockupMetadataViewModel");
	if (md >= 0) {
		text_at(doc, md, "title", p->title, sizeof(p->title));
		int rows = json_path(doc, md, "metadata.contentMetadataViewModel.metadataRows");
		int nrows = json_len(doc, rows);
		for (int r = 0; r < nrows; r++) {
			int row = json_at(doc, rows, r);
			if (row < 0) {
				continue;
			}
			int ext = json_get(doc, row, "lockupContentMetadataRowExtension");
			char ext_type[64] = "";
			if (ext >= 0) {
				json_obj_str(doc, ext, "contentType", ext_type, sizeof(ext_type));
			}
			bool byline = strstr(ext_type, "BYLINE") != NULL;
			int parts = json_get(doc, row, "metadataParts");
			int np = json_len(doc, parts);
			for (int k = 0; k < np; k++) {
				int part = json_at(doc, parts, k);
				int text_tok = part >= 0 ? json_get(doc, part, "text") : -1;
				char text[YT_TITLE_MAX];
				text[0] = '\0';
				text_of(doc, text_tok, text, sizeof(text));
				if (!text[0]) {
					continue;
				}
				bool looks_like_byline = byline || (r == 0 && np == 1 && !contains_ci(text, "view") &&
													!contains_ci(text, "ago"));
				if (looks_like_byline && !p->owner[0] && strcasecmp(text, "Playlist") != 0) {
					snprintf(p->owner, sizeof(p->owner), "%.*s", (int)sizeof(p->owner) - 1, text);
				}
				if (contains_ci(text, "video") && p->video_count == 0) {
					p->video_count = atoi(text);
				}
			}
		}
	}
	char badge[64] = "";
	int end = tok_end(doc, lm);
	for (int i = lm + 1; i < end; i++) {
		if (!is_key(doc, i) || !key_is(doc, i, "thumbnailBadgeViewModel")) {
			continue;
		}
		int obj = i + 1;
		if (obj >= doc->count || doc->toks[obj].type != JSON_OBJECT) {
			continue;
		}
		text_at(doc, obj, "text", badge, sizeof(badge));
		if (badge[0] && contains_ci(badge, "video")) {
			p->video_count = atoi(badge);
			break;
		}
	}
	int ci = json_get(doc, lm, "contentImage");
	if (ci >= 0) {
		cover_from(doc, ci, p->cover, sizeof(p->cover));
	}
	return p->title[0] != '\0';
}

static bool playlist_from_renderer(const json_doc_t *doc, int pr, yt_playlist_t *p) {
	memset(p, 0, sizeof(*p));
	json_obj_str(doc, pr, "playlistId", p->id, sizeof(p->id));
	if (!p->id[0]) {
		return false;
	}
	text_at(doc, pr, "title", p->title, sizeof(p->title));
	int byline = json_get(doc, pr, "shortBylineText");
	if (byline < 0) {
		byline = json_get(doc, pr, "longBylineText");
	}
	if (byline < 0) {
		byline = json_get(doc, pr, "ownerText");
	}
	if (byline >= 0) {
		text_of(doc, byline, p->owner, sizeof(p->owner));
	}
	char count[64] = "";
	text_at(doc, pr, "videoCountText", count, sizeof(count));
	p->video_count = atoi(count);
	int thumb = json_get(doc, pr, "thumbnail");
	if (thumb >= 0) {
		cover_from(doc, thumb, p->cover, sizeof(p->cover));
	}
	return p->title[0] != '\0';
}

// ---------------------------------------------------------------------------
// continuation (next page)
// ---------------------------------------------------------------------------

static __thread char cont_owner[320];
static __thread char cont_token[4096];
static __thread bool cont_valid;

bool yt_more_pages(void) { return cont_valid && cont_token[0] != '\0'; }

static void remember_continuation(const json_doc_t *doc, const char *owner) {
	cont_valid = false;
	cont_token[0] = '\0';
	cont_owner[0] = '\0';
	char best[4096] = "";
	// Only continuationItemRenderer carries a list continuation. Search and
	// browse headers also contain continuationCommand tokens on their filter
	// chips (All/Videos/...); picking one of those instead loads a different
	// list (with no videoRenderer items) instead of the next page. The main
	// list item is the longest continuationItemRenderer token.
	for (int i = 0; i < doc->count; i++) {
		if (!is_key(doc, i) || !key_is(doc, i, "continuationItemRenderer")) {
			continue;
		}
		int obj = i + 1;
		if (obj >= doc->count || doc->toks[obj].type != JSON_OBJECT) {
			continue;
		}
		int ep = json_get(doc, obj, "continuationEndpoint");
		if (ep < 0) {
			continue;
		}
		int cc = json_get(doc, ep, "continuationCommand");
		if (cc < 0) {
			continue;
		}
		char tok[4096] = "";
		if (json_obj_str(doc, cc, "token", tok, sizeof(tok)) && tok[0] && strlen(tok) > strlen(best)) {
			snprintf(best, sizeof(best), "%s", tok);
		}
	}
	if (best[0]) {
		snprintf(cont_token, sizeof(cont_token), "%s", best);
		snprintf(cont_owner, sizeof(cont_owner), "%s", owner);
		cont_valid = true;
	}
}

static bool continue_call(const char *endpoint, const char *owner, char **text, json_doc_t *doc) {
	if (!cont_valid || !cont_token[0] || strcmp(cont_owner, owner) != 0) {
		return false;
	}
	char token[4096];
	snprintf(token, sizeof(token), "%s", cont_token);
	cont_token[0] = '\0';
	cont_valid = false;
	char esc[8200];
	json_escape(token, esc, sizeof(esc));
	size_t cap = strlen(esc) + 64;
	char *fields = malloc(cap);
	if (!fields) {
		set_error("Out of memory");
		return false;
	}
	snprintf(fields, cap, "\"continuation\":\"%s\"", esc);
	bool ok = web_call(endpoint, fields, text, doc);
	free(fields);
	return ok;
}

// ---------------------------------------------------------------------------
// result sinks
// ---------------------------------------------------------------------------

typedef struct {
	yt_video_t *out;
	int max;
	int count;
} video_sink_t;

static void video_add(video_sink_t *s, const yt_video_t *v) {
	if (!v->id[0] || !v->title[0] || s->count >= s->max) {
		return;
	}
	for (int i = 0; i < s->count; i++) {
		if (strcmp(s->out[i].id, v->id) == 0) {
			return;
		}
	}
	s->out[s->count++] = *v;
}

static bool video_renderer_cb(const json_doc_t *doc, int obj, void *user) {
	video_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	yt_video_t v;
	if (video_from_renderer(doc, obj, &v)) {
		video_add(sink, &v);
	}
	return sink->count < sink->max;
}

static bool video_lockup_cb(const json_doc_t *doc, int obj, void *user) {
	video_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	yt_video_t v;
	if (video_from_lockup(doc, obj, &v)) {
		video_add(sink, &v);
	}
	return sink->count < sink->max;
}

static int parse_videos(const json_doc_t *doc, yt_video_t *out, int max) {
	video_sink_t sink = {.out = out, .max = max, .count = 0};
	if (max <= 0) {
		return 0;
	}
	for_each_renderer(doc, "videoRenderer", video_renderer_cb, &sink);
	if (sink.count < max) {
		for_each_renderer(doc, "lockupViewModel", video_lockup_cb, &sink);
	}
	return sink.count;
}

typedef struct {
	yt_channel_t *out;
	int max;
	int count;
} channel_sink_t;

static bool channel_renderer_cb(const json_doc_t *doc, int obj, void *user) {
	channel_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	yt_channel_t c;
	if (!channel_from_renderer(doc, obj, &c)) {
		return true;
	}
	for (int i = 0; i < sink->count; i++) {
		if (strcmp(sink->out[i].id, c.id) == 0) {
			return true;
		}
	}
	sink->out[sink->count++] = c;
	return sink->count < sink->max;
}

typedef struct {
	yt_playlist_t *out;
	int max;
	int count;
} playlist_sink_t;

static void playlist_add(playlist_sink_t *sink, const yt_playlist_t *p) {
	if (!p->id[0] || !p->title[0] || sink->count >= sink->max) {
		return;
	}
	for (int i = 0; i < sink->count; i++) {
		if (strcmp(sink->out[i].id, p->id) == 0) {
			return;
		}
	}
	sink->out[sink->count++] = *p;
}

static bool playlist_lockup_cb(const json_doc_t *doc, int obj, void *user) {
	playlist_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	yt_playlist_t p;
	if (playlist_from_lockup(doc, obj, &p)) {
		playlist_add(sink, &p);
	}
	return sink->count < sink->max;
}

static bool playlist_renderer_cb(const json_doc_t *doc, int obj, void *user) {
	playlist_sink_t *sink = user;
	if (sink->count >= sink->max) {
		return false;
	}
	yt_playlist_t p;
	if (playlist_from_renderer(doc, obj, &p)) {
		playlist_add(sink, &p);
	}
	return sink->count < sink->max;
}

// ---------------------------------------------------------------------------
// search
// ---------------------------------------------------------------------------

#define PARAMS_VIDEOS "EgIQAfABAQ=="
#define PARAMS_CHANNELS "EgIQAvABAQ=="
#define PARAMS_PLAYLISTS "EgIQA_ABAQ=="
#define PARAMS_CHANNEL_VIDEOS "EgZ2aWRlb3PyBgQKAjoA"
#define PARAMS_PLAYLIST "wgYCCAA%3D"
#define PARAMS_TRENDING "4gIOGgxtb3N0X3BvcHVsYXI%3D"

static bool search_call(const char *query, const char *params, const char *owner, int offset, char **text,
						json_doc_t *doc) {
	if (offset > 0) {
		if (!continue_call("search", owner, text, doc)) {
			return false;
		}
	} else {
		char q[1024];
		json_escape(query, q, sizeof(q));
		char fields[1400];
		snprintf(fields, sizeof(fields), "\"query\":\"%s\",\"params\":\"%s\"", q, params);
		if (!web_call("search", fields, text, doc)) {
			return false;
		}
	}
	remember_continuation(doc, owner);
	return true;
}

int yt_search_videos(const char *query, int offset, yt_video_t *out, int max) {
	clear_error();
	if (!query || !query[0] || !out || max <= 0) {
		return 0;
	}
	char owner[340];
	snprintf(owner, sizeof(owner), "search_videos|%.250s", query);
	char *text = NULL;
	json_doc_t doc;
	if (!search_call(query, PARAMS_VIDEOS, owner, offset, &text, &doc)) {
		return offset > 0 ? 0 : -1;
	}
	int count = parse_videos(&doc, out, max);
	json_free(&doc);
	free(text);
	return count;
}

int yt_search_channels(const char *query, int offset, yt_channel_t *out, int max) {
	clear_error();
	if (!query || !query[0] || !out || max <= 0) {
		return 0;
	}
	char owner[340];
	snprintf(owner, sizeof(owner), "search_channels|%.250s", query);
	char *text = NULL;
	json_doc_t doc;
	if (!search_call(query, PARAMS_CHANNELS, owner, offset, &text, &doc)) {
		return offset > 0 ? 0 : -1;
	}
	channel_sink_t sink = {.out = out, .max = max, .count = 0};
	for_each_renderer(&doc, "channelRenderer", channel_renderer_cb, &sink);
	json_free(&doc);
	free(text);
	return sink.count;
}

int yt_search_playlists(const char *query, int offset, yt_playlist_t *out, int max) {
	clear_error();
	if (!query || !query[0] || !out || max <= 0) {
		return 0;
	}
	char owner[340];
	snprintf(owner, sizeof(owner), "search_playlists|%.250s", query);
	char *text = NULL;
	json_doc_t doc;
	if (!search_call(query, PARAMS_PLAYLISTS, owner, offset, &text, &doc)) {
		return offset > 0 ? 0 : -1;
	}
	playlist_sink_t sink = {.out = out, .max = max, .count = 0};
	for_each_renderer(&doc, "lockupViewModel", playlist_lockup_cb, &sink);
	if (sink.count < max) {
		for_each_renderer(&doc, "playlistRenderer", playlist_renderer_cb, &sink);
	}
	json_free(&doc);
	free(text);
	return sink.count;
}

// ---------------------------------------------------------------------------
// browse: home, trending, channel videos, playlist videos
// ---------------------------------------------------------------------------

static int browse_videos(const char *browse_id, const char *params, const char *owner_suffix, int offset,
						 yt_video_t *out, int max, bool report_nudge) {
	clear_error();
	if (!browse_id || !browse_id[0] || !out || max <= 0) {
		return 0;
	}
	char owner[320];
	snprintf(owner, sizeof(owner), "browse|%.250s", owner_suffix ? owner_suffix : browse_id);
	char *text = NULL;
	json_doc_t doc;
	if (offset > 0) {
		if (!continue_call("browse", owner, &text, &doc)) {
			return 0;
		}
	} else {
		char id[160];
		json_escape(browse_id, id, sizeof(id));
		char fields[512];
		if (params && params[0]) {
			snprintf(fields, sizeof(fields), "\"browseId\":\"%s\",\"params\":\"%s\"", id, params);
		} else {
			snprintf(fields, sizeof(fields), "\"browseId\":\"%s\"", id);
		}
		if (!web_call("browse", fields, &text, &doc)) {
			return -1;
		}
	}
	remember_continuation(&doc, owner);
	int count = parse_videos(&doc, out, max);
	if (count == 0 && report_nudge) {
		// YouTube's logged-out home feed may answer with a "watch history is
		// off" nudge instead of videos; surface its title rather than an empty
		// list with no explanation.
		int root = json_root(&doc);
		int nudge = find_in(&doc, root, root, "feedNudgeRenderer");
		if (nudge >= 0) {
			char title[160] = "";
			text_at(&doc, nudge, "title", title, sizeof(title));
			if (title[0]) {
				set_error("YouTube: %s", title);
			}
		}
	}
	json_free(&doc);
	free(text);
	return count;
}

int yt_home(int offset, yt_video_t *out, int max) {
	return browse_videos("FEwhat_to_watch", NULL, "home", offset, out, max, true);
}

int yt_trending(int offset, yt_video_t *out, int max) {
	if (offset > 0) {
		return browse_videos("FEtrending", PARAMS_TRENDING, "trending", offset, out, max, false);
	}
	int n = browse_videos("FEtrending", PARAMS_TRENDING, "trending", 0, out, max, false);
	if (n < 0) {
		// Some regions reject the params form; try the bare browse id before
		// giving up, but keep the first error if that also fails.
		char first[256];
		snprintf(first, sizeof(first), "%s", yt_last_error());
		int n2 = browse_videos("FEtrending", NULL, "trending", 0, out, max, false);
		if (n2 >= 0) {
			return n2;
		}
		if (first[0]) {
			set_error("%s", first);
		}
	}
	return n;
}

int yt_channel_videos(const char *channel_id, int offset, yt_video_t *out, int max) {
	if (!channel_id || !channel_id[0]) {
		clear_error();
		set_error("This channel has no identifier");
		return -1;
	}
	char suffix[380];
	snprintf(suffix, sizeof(suffix), "channel|%.250s", channel_id);
	return browse_videos(channel_id, PARAMS_CHANNEL_VIDEOS, suffix, offset, out, max, false);
}

int yt_playlist_videos(const char *playlist_id, int offset, yt_video_t *out, int max) {
	if (!playlist_id || !playlist_id[0]) {
		clear_error();
		set_error("This playlist has no identifier");
		return -1;
	}
	char browse_id[YT_ID_MAX + 8];
	if (strncmp(playlist_id, "VL", 2) == 0) {
		snprintf(browse_id, sizeof(browse_id), "%s", playlist_id);
	} else {
		snprintf(browse_id, sizeof(browse_id), "VL%s", playlist_id);
	}
	char suffix[380];
	snprintf(suffix, sizeof(suffix), "playlist|%.250s", browse_id);
	return browse_videos(browse_id, PARAMS_PLAYLIST, suffix, offset, out, max, false);
}

// ---------------------------------------------------------------------------
// video details (WEB player metadata response)
// ---------------------------------------------------------------------------

bool yt_video_details(const char *video_id, yt_details_t *out) {
	clear_error();
	if (!video_id || !video_id[0] || !out) {
		set_error("This video has no identifier");
		return false;
	}
	memset(out, 0, sizeof(*out));
	snprintf(out->id, sizeof(out->id), "%s", video_id);

	char visitor[512] = "";
	visitor_copy(visitor, sizeof(visitor));
	if (!visitor[0]) {
		ensure_visitor(NULL);
		visitor_copy(visitor, sizeof(visitor));
	}
	char client[2600];
	build_client_json("WEB", YT_WEB_VERSION, ",\"platform\":\"DESKTOP\"", visitor, client, sizeof(client));
	char video_esc[128], cpn[20];
	json_escape(video_id, video_esc, sizeof(video_esc));
	random_nonce(cpn);
	size_t cap = strlen(client) + 1024;
	char *body = malloc(cap);
	if (!body) {
		set_error("Out of memory");
		return false;
	}
	snprintf(body, cap,
			 "{\"context\":{\"client\":%s,\"user\":{\"lockedSafetyMode\":false},\"request\":{\"useSsl\":true,"
			 "\"internalExperimentFlags\":[]}},\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true,"
			 "\"cpn\":\"%s\"}",
			 client, video_esc, cpn);
	char headers[1200];
	web_headers(visitor, headers, sizeof(headers));
	char *text = NULL;
	json_doc_t doc;
	bool ok = post_json_url(YT_WEB_API "player?prettyPrint=false&$fields=microformat,videoDetails,playabilityStatus,"
										"responseContext",
							body, headers, &text, &doc);
	free(body);
	if (!ok) {
		return false;
	}
	update_visitor_from_doc(&doc);
	int root = json_root(&doc);
	int vd = json_get(&doc, root, "videoDetails");
	int mf = json_path(&doc, root, "microformat.playerMicroformatRenderer");
	bool have = false;
	if (vd >= 0) {
		if (json_obj_str(&doc, vd, "title", out->title, sizeof(out->title)) && out->title[0]) {
			have = true;
		}
		json_obj_str(&doc, vd, "author", out->channel, sizeof(out->channel));
		json_obj_str(&doc, vd, "channelId", out->channel_id, sizeof(out->channel_id));
		char len[24] = "", views[64] = "";
		if (json_obj_str(&doc, vd, "lengthSeconds", len, sizeof(len))) {
			out->duration = atoi(len);
		}
		if (json_obj_str(&doc, vd, "viewCount", views, sizeof(views))) {
			snprintf(out->views, sizeof(out->views), "%s", views);
		}
		json_obj_str(&doc, vd, "shortDescription", out->description, sizeof(out->description));
		int thumb = json_get(&doc, vd, "thumbnail");
		if (thumb >= 0) {
			cover_from(&doc, thumb, out->cover, sizeof(out->cover));
		}
	}
	if (mf >= 0) {
		if (!out->title[0]) {
			char title[YT_TITLE_MAX];
			text_at(&doc, mf, "title", title, sizeof(title));
			if (title[0]) {
				snprintf(out->title, sizeof(out->title), "%s", title);
				have = true;
			}
		}
		if (!out->channel[0]) {
			char owner[96] = "";
			text_at(&doc, mf, "ownerChannelName", owner, sizeof(owner));
			if (!owner[0]) {
				json_obj_str(&doc, mf, "ownerChannelName", owner, sizeof(owner));
			}
			if (owner[0]) {
				snprintf(out->channel, sizeof(out->channel), "%s", owner);
			}
		}
		if (!out->cover[0]) {
			int thumb = json_get(&doc, mf, "thumbnail");
			if (thumb >= 0) {
				cover_from(&doc, thumb, out->cover, sizeof(out->cover));
			}
		}
	}
	if (!out->cover[0]) {
		yt_cover_for_video(video_id, out->cover, sizeof(out->cover));
	}
	json_free(&doc);
	free(text);
	if (!have) {
		set_error("YouTube returned no video details");
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// player: direct audio stream
// ---------------------------------------------------------------------------

static void normalize_audio_format(const json_doc_t *doc, int f, yt_stream_t *out) {
	char mime_type[128] = "";
	json_obj_str(doc, f, "mimeType", mime_type, sizeof(mime_type));
	bool opus = contains_ci(mime_type, "opus") || contains_ci(mime_type, "webm");
	if (opus) {
		snprintf(out->mime, sizeof(out->mime), "audio/opus");
		snprintf(out->codecs, sizeof(out->codecs), "opus");
	} else {
		snprintf(out->mime, sizeof(out->mime), "audio/aac");
		snprintf(out->codecs, sizeof(out->codecs), "mp4a.40.2");
	}
	long rate = json_obj_long(doc, f, "audioSampleRate", 0);
	if (rate <= 0) {
		rate = opus ? 48000 : 44100;
	}
	out->sample_rate = (int)rate;
	out->bit_depth = 16;
	out->content_length = (long)json_obj_llong(doc, f, "contentLength", 0);
}

static bool try_player(const player_client_t *c, const char *video_id, yt_stream_t *out, char *reason,
					   size_t reason_size) {
	char visitor[512] = "";
	visitor_copy(visitor, sizeof(visitor));
	char client[2600];
	build_client_json(c->client_name, c->version, c->ctx_fields, visitor, client, sizeof(client));
	char video_esc[128], cpn[20];
	json_escape(video_id, video_esc, sizeof(video_esc));
	random_nonce(cpn);
	size_t cap = strlen(client) + 1024;
	char *body = malloc(cap);
	if (!body) {
		snprintf(reason, reason_size, "Out of memory");
		return false;
	}
	snprintf(body, cap,
			 "{\"context\":{\"client\":%s,\"user\":{\"lockedSafetyMode\":false},\"request\":{\"useSsl\":true,"
			 "\"internalExperimentFlags\":[]}},\"videoId\":\"%s\",\"contentCheckOk\":true,\"racyCheckOk\":true,"
			 "\"cpn\":\"%s\"}",
			 client, video_esc, cpn);
	char headers[1400];
	mobile_headers(c, visitor, headers, sizeof(headers));
	char url[256];
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	snprintf(url, sizeof(url), YT_MOBILE_API "player?prettyPrint=false&t=%ld", (long)(ts.tv_nsec ^ (ts.tv_sec << 20)));
	char *text = NULL;
	int status = 0;
	bool posted = post_text_raw(url, body, headers, &text, &status);
	free(body);
	if (!posted) {
		snprintf(reason, reason_size, "%s", last_error[0] ? last_error : "Could not reach YouTube");
		free(text);
		return false;
	}
	if (status == 403 || status == 429) {
		snprintf(reason, reason_size, "YouTube refused playback (bot check)");
		free(text);
		return false;
	}
	if (status < 200 || status >= 300) {
		char msg[160] = "";
		json_error_message(text, msg, sizeof(msg));
		if (msg[0]) {
			snprintf(reason, reason_size, "YouTube answered with HTTP %d: %s", status, msg);
		} else {
			snprintf(reason, reason_size, "YouTube answered with HTTP %d", status);
		}
		free(text);
		return false;
	}
	json_doc_t doc;
	if (!text || !json_parse(text, &doc)) {
		snprintf(reason, reason_size, "YouTube sent an unreadable reply");
		free(text);
		return false;
	}
	update_visitor_from_doc(&doc);
	int root = json_root(&doc);

	// videoDetails is present on successful mobile player responses too; it
	// gives the sidecar metadata without a second request.
	int vd = json_get(&doc, root, "videoDetails");
	if (vd >= 0) {
		json_obj_str(&doc, vd, "title", out->title, sizeof(out->title));
		json_obj_str(&doc, vd, "author", out->channel, sizeof(out->channel));
		char len[24] = "";
		if (json_obj_str(&doc, vd, "lengthSeconds", len, sizeof(len))) {
			out->duration_secs = atoi(len);
		}
		int thumb = json_get(&doc, vd, "thumbnail");
		if (thumb >= 0) {
			cover_from(&doc, thumb, out->cover, sizeof(out->cover));
		}
	}
	if (!out->cover[0]) {
		yt_cover_for_video(video_id, out->cover, sizeof(out->cover));
	}

	int ps = json_get(&doc, root, "playabilityStatus");
	char state[64] = "", why[256] = "";
	if (ps >= 0) {
		json_obj_str(&doc, ps, "status", state, sizeof(state));
		json_obj_str(&doc, ps, "reason", why, sizeof(why));
	}
	if (state[0] && strcmp(state, "OK") != 0) {
		if (strcmp(state, "LOGIN_REQUIRED") == 0 || contains_ci(why, "bot") || contains_ci(why, "sign in")) {
			snprintf(reason, reason_size, "YouTube refused playback (bot check)");
		} else if (why[0]) {
			snprintf(reason, reason_size, "%s", why);
		} else {
			snprintf(reason, reason_size, "%s", state);
		}
		json_free(&doc);
		free(text);
		return false;
	}

	int formats = json_path(&doc, root, "streamingData.adaptiveFormats");
	int n = json_len(&doc, formats);
	if (formats < 0 || n <= 0) {
		snprintf(reason, reason_size, "YouTube returned no audio stream");
		json_free(&doc);
		free(text);
		return false;
	}
	// Opus first or AAC first, with the other as fallback and lower bitrates
	// after both main formats.
	static const long WANT_OPUS[] = {251, 140, 250, 249, 139};
	static const long WANT_OPUS70[] = {250, 249, 251, 140, 139};
	static const long WANT_AAC[] = {140, 251, 139, 249, 250};
	const long *wanted = quality == YT_QUALITY_AAC128 ? WANT_AAC : quality == YT_QUALITY_OPUS70 ? WANT_OPUS70 : WANT_OPUS;
	bool found = false;
	bool ciphered = false;
	for (int pass = 0; pass < 2 && !found; pass++) {
		for (size_t w = 0; w < 5 && !found; w++) {
			for (int i = 0; i < n && !found; i++) {
				int f = json_at(&doc, formats, i);
				if (f < 0 || json_obj_long(&doc, f, "itag", 0) != wanted[w]) {
					continue;
				}
				char fmt_url[YT_URL_MAX] = "";
				int ut = json_get(&doc, f, "url");
				if (ut >= 0 && doc.toks[ut].type == JSON_STRING && doc.toks[ut].end - doc.toks[ut].start < (int)sizeof(fmt_url)) {
					json_str(&doc, ut, fmt_url, sizeof(fmt_url));
				}
				if (!fmt_url[0]) {
					char cipher[YT_URL_MAX];
					cipher[0] = '\0';
					if (!json_obj_str(&doc, f, "signatureCipher", cipher, sizeof(cipher)) ||
						!cipher[0]) {
						json_obj_str(&doc, f, "cipher", cipher, sizeof(cipher));
					}
					if (cipher[0]) {
						if (cipher_url(cipher, fmt_url, sizeof(fmt_url))) {
							// direct url extracted from cipher (no s)
						} else {
							ciphered = true;
							continue;
						}
					}
				}
				if (!fmt_url[0]) {
					continue;
				}
				bool has_n = url_has_n_param(fmt_url);
				if (pass == 0 && has_n) {
					continue; // prefer an unthrottled URL when one exists
				}
				snprintf(out->url, sizeof(out->url), "%s", fmt_url);
				normalize_audio_format(&doc, f, out);
				out->has_n = has_n;
				snprintf(out->user_agent, sizeof(out->user_agent), "%s", c->agent);
				found = true;
			}
		}
	}
	if (!found) {
		if (ciphered) {
			snprintf(reason, reason_size,
					 "YouTube returned only ciphered audio streams (signatureCipher needs JavaScript)");
		} else {
			snprintf(reason, reason_size, "YouTube returned no playable audio stream");
		}
		json_free(&doc);
		free(text);
		return false;
	}
	json_free(&doc);
	free(text);
	return true;
}

static bool client_is_excluded(const char *name, const char *excluded) {
	if (!excluded || !excluded[0] || !name) {
		return false;
	}
	size_t n = strlen(name);
	const char *p = excluded;
	while (*p) {
		while (*p == ',' || *p == ' ') {
			p++;
		}
		const char *start = p;
		while (*p && *p != ',') {
			p++;
		}
		const char *end = p;
		while (end > start && end[-1] == ' ') {
			end--;
		}
		if ((size_t)(end - start) == n && strncmp(start, name, n) == 0) {
			return true;
		}
	}
	return false;
}

static bool yt_video_stream_try(const char *video_id, yt_stream_t *out, const char *excluded) {
	clear_error();
	if (!video_id || !video_id[0] || !out) {
		set_error("This video has no identifier");
		return false;
	}
	memset(out, 0, sizeof(*out));

	// Fetch a visitor id with the first preferred non-excluded client if one
	// is not known yet (visitor_id endpoint, same context).
	char list[256];
	snprintf(list, sizeof(list), "%s", player_clients);
	const player_client_t *first = NULL;
	int available = 0;
	char *save = NULL;
	for (char *name = strtok_r(list, ", ", &save); name; name = strtok_r(NULL, ", ", &save)) {
		const player_client_t *c = find_client(name);
		if (c && !client_is_excluded(c->name, excluded)) {
			available++;
			if (!first) {
				first = c;
			}
		}
	}
	if (available == 0) {
		set_error("No player client left to try");
		return false;
	}
	if (first && !ensure_visitor(first)) {
		fprintf(stderr, "youtube: could not fetch visitorData before player request\n");
	}

	char saved_list[256];
	snprintf(saved_list, sizeof(saved_list), "%s", player_clients);
	char last_reason[256] = "";
	bool saw_bot = false;
	bool tried = false;
	save = NULL;
	for (char *name = strtok_r(saved_list, ", ", &save); name; name = strtok_r(NULL, ", ", &save)) {
		const player_client_t *c = find_client(name);
		if (!c) {
			fprintf(stderr, "youtube: unknown player client '%s'\n", name);
			continue;
		}
		if (client_is_excluded(c->name, excluded)) {
			continue;
		}
		tried = true;
		for (int attempt = 0; attempt < 2; attempt++) {
			char reason[256] = "";
			if (try_player(c, video_id, out, reason, sizeof(reason))) {
				snprintf(out->client, sizeof(out->client), "%s", c->name);
				printf("youtube: %s via %s, itag %s, %ld bytes%s\n", video_id, c->name,
					   strcmp(out->mime, "audio/opus") == 0 ? "opus" : "aac", out->content_length,
					   out->has_n ? " (n-throttled URL)" : "");
				if (out->has_n) {
					fprintf(stderr, "youtube: %s: only URL found carries YouTube's n throttling parameter; "
									"using it without deobfuscation\n",
							video_id);
				}
				return true;
			}
			if (reason[0]) {
				snprintf(last_reason, sizeof(last_reason), "%s", reason);
			}
			if (strstr(reason, "bot check")) {
				saw_bot = true;
			}
			// A bot/login refusal on a stale visitor may clear up with a fresh
			// visitor id; try the same client once more before moving on.
			if (attempt == 0 && (strstr(reason, "bot") || strstr(reason, "sign in") || strstr(reason, "LOGIN"))) {
				visitor_clear();
				ensure_visitor(c);
				continue;
			}
			break;
		}
		fprintf(stderr, "youtube: %s refused by %s: %s\n", video_id, c->name,
				last_reason[0] ? last_reason : "no reason");
	}
	if (!tried) {
		set_error("No player client left to try");
		return false;
	}
	if (saw_bot && !last_reason[0]) {
		set_error("YouTube refused playback (bot check)");
	} else if (last_reason[0]) {
		set_error("%s", last_reason);
	} else {
		set_error("YouTube did not return a playable audio stream");
	}
	return false;
}

bool yt_video_stream(const char *video_id, yt_stream_t *out) {
	return yt_video_stream_try(video_id, out, NULL);
}

bool yt_video_stream_excluding(const char *video_id, yt_stream_t *out, const char *excluded) {
	return yt_video_stream_try(video_id, out, excluded);
}

// ---------------------------------------------------------------------------
// init/forget
// ---------------------------------------------------------------------------

void yt_init(void) {
	ytconf_get("hl", "en", hl, sizeof(hl));
	ytconf_get("gl", "US", gl, sizeof(gl));
	ytconf_get("player_clients", YT_PLAYER_CLIENTS_DEFAULT, player_clients, sizeof(player_clients));
	int q = ytconf_get_int("quality", YT_QUALITY_OPUS70);
	quality = (q == YT_QUALITY_AAC128 || q == YT_QUALITY_OPUS160) ? q : YT_QUALITY_OPUS70;
	visitor_clear();
	printf("youtube: hl=%s gl=%s quality=%s clients=%s\n", hl, gl, yt_quality_name(quality), player_clients);
}

void yt_forget(void) {
	visitor_clear();
}
