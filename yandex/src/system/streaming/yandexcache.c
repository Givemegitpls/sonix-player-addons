#include "yandexcache.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common/cardpace.h"

#include "src/system/core/lang.h"
#include "src/system/core/utils.h"
#include "src/system/decode/growfile.h"
#include "src/system/library/mp4flac.h"
#include "src/system/net/crypto.h"
#include "src/system/net/http.h"
#include "src/system/streaming/service.h"
#include "src/system/streaming/streamturn.h"
#include "src/system/streaming/streamcover.h"
#include "src/system/streaming/yandexcompat.h"
#include "src/system/streaming/yandexlive.h"
#include "src/system/device/system.h"

// See yandexcache.h.

#define PREBUFFER_BYTES (384L * 1024)
#define MAX_BOX (32L * 1024 * 1024) // a flac-mp4 fragment larger than this is refused
#define MAX_INIT (1024L * 1024)
#define RANGE_WINDOW (4L * 1024 * 1024) // the fork's window, in bytes
// A buffered Range GET holds its whole body in RAM (d->mem); keep the
// fallback window small on this 57 MB board.
#define RANGE_BUFFERED_MAX (256L * 1024)
#define RANGE_TIMEOUT_SECS 20

// What the server does with a closed Range request.
typedef enum {
	RANGE_MODE_UNKNOWN = 0, // not decided yet
	RANGE_MODE_WINDOWS,		// 206 Partial Content, bounded windows work
	RANGE_MODE_IGNORED,		// 200, the whole file from byte 0
} range_mode_t;

// How a buffered Range GET (the fallback when http_stream_open refuses a
// partial response) ended.
typedef enum {
	RANGE_GET_OK = 0, // body is in download_t.mem
	RANGE_GET_EOF,	  // 416: past the end
	RANGE_GET_IGNORED,// 200: the server ignored Range
	RANGE_GET_EMPTY,  // 206 with no bytes
	RANGE_GET_REFUSED,// another HTTP status (in status_out)
	RANGE_GET_NETERR, // no HTTP answer at all
} range_get_t;

static char cache_dir[400];	 // the one in use, "" while the card is gone
static char addon_cache[400]; // "<addon>/cache", the path init() gave: the card coming back re-arms it
static __thread char last_error[256];

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static unsigned sidecar_generation; // card changes and cancellation invalidate HTTP results
static pthread_mutex_t cover_lock = PTHREAD_MUTEX_INITIALIZER; // one cover request at a time

typedef struct {
	char track_id[YANDEX_ID_MAX];
	char path[512];
	char part[520];
	yandex_file_t file;
	bool unwrap; // flac-mp4
	bool whole;	 // m4a: hand over only when complete
	FILE *f;
	long written;  // bytes in the output file
	bool finished; // the thread is done, `ok` says how
	bool ok;
	volatile bool abandon;
	char error[256];

	// the source: ranged windows of 4 MB (yandexcache.h)
	http_stream_t st;
	bool st_open;
	long src_pos;	  // next source byte
	long src_total;	  // total source bytes when known, 0 otherwise
	long win_want;	  // bytes asked for in the current window
	long win_end;	  // last source byte of the current window, -1 to EOF
	long win_expected; // Content-Length of the response, 0 when unknown
	long win_got;	  // bytes received from the current response
	bool win_whole;	  // current response is the whole file from byte 0
	uint8_t *mem;	  // buffered window body when streaming is refused
	size_t mem_len;
	size_t mem_off;
	range_mode_t range_mode;
	bool range_verified; // a probe confirmed 206 for this address
	bool range_buffered; // http_stream_open refuses partial 206: use Range GETs
	bool range_fatal;	 // an unsafe Range answer: do not retry or refresh
	bool eof;
	bool refreshed;
	uint8_t key[CRYPTO_AES256_KEY_SIZE];
	size_t key_len; // 16 or 32
	bool encrypted;

	// A download for somebody else (yandexcache_fetch): written to their file,
	// not the cache's, with no growfile, and giving way to playback.
	bool detached;
	void (*progress)(long written, long total, void *user);
	void *progress_user;
	uint64_t samples; // flac-mp4: the length counted while unwrapping

	// Card pacing: the clock cardpace_note() holds this download to -- see
	// common/cardpace.h.
	cardpace_t pace;
} download_t;

static download_t *current;	 // the one download in flight, or NULL
static download_t *detached; // the one yandexcache_fetch() in flight, or NULL

static void set_error(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(last_error, sizeof(last_error), fmt, ap);
	va_end(ap);
}

const char *yandexcache_last_error(void) { return last_error; }

void yandexcache_set_addon_dir(const char *cache) {
	pthread_mutex_lock(&lock);
	sidecar_generation++;
	snprintf(addon_cache, sizeof(addon_cache), "%s", cache && cache[0] ? cache : "");
	snprintf(cache_dir, sizeof(cache_dir), "%s", addon_cache);
	pthread_mutex_unlock(&lock);
	if (!addon_cache[0]) {
		fprintf(stderr, "yandexcache: no cache directory on the card; tracks play but are not kept\n");
	}
}

void yandexcache_set_root(const char *sd_root) {
	pthread_mutex_lock(&lock);
	sidecar_generation++;
	snprintf(cache_dir, sizeof(cache_dir), "%s", sd_root && sd_root[0] ? addon_cache : "");
	pthread_mutex_unlock(&lock);
}

bool yandexcache_ready(void) { return cache_dir[0] != '\0'; }

const char *yandexcache_dir(void) { return cache_dir[0] ? cache_dir : NULL; }

const char *yandexcache_extension(const char *codec) {
	if (strncmp(codec, "flac", 4) == 0) {
		return "flac"; // flac-mp4 too: it is unwrapped on the way in
	}
	if (strstr(codec, "mp4")) {
		return "m4a";
	}
	if (strstr(codec, "aac")) {
		return "aac";
	}
	return "mp3";
}

void yandexcache_path(const char *track_id, const char *ext, char *out, size_t size) { snprintf(out, size, "%s/%s.%s", cache_dir, track_id, ext); }

bool yandexcache_find(const char *track_id, char *out, size_t size) {
	static const char *const EXTS[] = {"flac", "mp3", "m4a", "aac"};
	for (size_t i = 0; i < sizeof(EXTS) / sizeof(EXTS[0]); i++) {
		char path[512];
		yandexcache_path(track_id, EXTS[i], path, sizeof(path));
		struct stat st;
		if (stat(path, &st) == 0 && st.st_size > 0 && !growfile_is_growing(path)) {
			if (out) {
				snprintf(out, size, "%s", path);
			}
			return true;
		}
	}
	return false;
}

bool yandexcache_owns(const char *path) {
	size_t n = strlen(cache_dir);
	return n && path && strncmp(path, cache_dir, n) == 0 && path[n] == '/';
}

void yandexcache_track_id(const char *path, char *out, size_t size) {
	out[0] = '\0';
	if (!yandexcache_owns(path)) {
		return;
	}
	const char *name = path + strlen(cache_dir) + 1;
	size_t len = strcspn(name, ".");
	snprintf(out, size, "%.*s", (int)len, name);
}

void yandexcache_downloading_id(char *out, size_t size) {
	pthread_mutex_lock(&lock);
	snprintf(out, size, "%s", current && !current->finished ? current->track_id : "");
	pthread_mutex_unlock(&lock);
}

bool yandexcache_busy(void) {
	pthread_mutex_lock(&lock);
	bool busy = current && !current->finished;
	pthread_mutex_unlock(&lock);
	return busy;
}

static volatile bool network_wanted;

void yandexcache_set_network_wanted(bool wanted) { network_wanted = wanted; }
bool yandexcache_network_wanted(void) { return network_wanted; }

// The audio files of the cache; everything else in it (".tags", ".jpg",
// ".part") is a track's companion, not a track.
static bool is_audio_name(const char *name) {
	const char *dot = strrchr(name, '.');
	if (!dot || dot == name) {
		return false;
	}
	static const char *const EXTS[] = {".flac", ".mp3", ".m4a", ".aac"};
	for (size_t i = 0; i < sizeof(EXTS) / sizeof(EXTS[0]); i++) {
		if (strcmp(dot, EXTS[i]) == 0) {
			return true;
		}
	}
	return false;
}

bool yandexcache_is_track(const char *path) {
	if (!yandexcache_owns(path)) {
		return false;
	}
	const char *name = path + strlen(cache_dir) + 1;
	return !strchr(name, '/') && strcspn(name, ".") > 0 && is_audio_name(name);
}

bool yandexcache_album_id(const char *path, char *out, size_t size) {
	if (!out || size == 0) {
		return false;
	}
	out[0] = '\0';
	if (!yandexcache_is_track(path)) {
		return false;
	}
	char tags[600];
	snprintf(tags, sizeof(tags), "%.560s.tags", path);
	FILE *f = fopen(tags, "r");
	if (!f) {
		return false;
	}
	char line[256];
	while (fgets(line, sizeof(line), f)) {
		if (strncmp(line, "album_id=", 9) == 0) {
			line[strcspn(line, "\r\n")] = '\0';
			snprintf(out, size, "%s", line + 9);
			break;
		}
	}
	fclose(f);
	return out[0] != '\0';
}

void yandexcache_abandon_all(void) {
	pthread_mutex_lock(&lock);
	sidecar_generation++;
	if (current) {
		current->abandon = true;
		if (current->st_open) {
			http_stream_wake(&current->st);
		}
	}
	pthread_mutex_unlock(&lock);
}

// ---------------------------------------------------------------------------
// the source
// ---------------------------------------------------------------------------

// The encraw key: 32 hex digits for AES-128 (older answers, the mock's), 64
// for AES-256 (what the service sends since 2025). Anything else is refused.
static bool hex_key(const char *hex, uint8_t out[CRYPTO_AES256_KEY_SIZE], size_t *len) {
	size_t digits = strlen(hex);
	if (digits != 2 * CRYPTO_AES128_KEY_SIZE && digits != 2 * CRYPTO_AES256_KEY_SIZE) {
		return false;
	}
	for (size_t i = 0; i < digits / 2; i++) {
		unsigned v;
		if (sscanf(hex + 2 * i, "%2x", &v) != 1) {
			return false;
		}
		out[i] = (uint8_t)v;
	}
	*len = digits / 2;
	return true;
}

// ---------------------------------------------------------------------------
// the source: ranged windows of 4 MB, its address renewed when it stops
// answering
//
// The fork opened a Range request per 4 MB window because Yandex's storage
// hosts drop long connections: a drop then costs a window, not the track.
// http_stream_open() takes extra headers, so the closed Range header goes on
// the first request (and is dropped on a redirect). Each response is streamed
// straight into the decrypt/unwrap pipeline. A server that ignores Range
// (answers 200 with the whole file) is accepted only from byte 0; at any other
// offset the download fails rather than splicing bytes 0.. onto the middle.
//
// This player's http_stream_open() still refuses a 206 whose Content-Range
// does not start at byte 0 (it protects callers that expected a whole file).
// For such a window the request falls back to http_request() with the same
// closed Range; that buffers one 4 MB window, the one place streaming cannot
// be used as long as that check is in the player. addons/zvuk/.../zvukcache.c
// is the same module for the other service.
// ---------------------------------------------------------------------------

static void window_close(download_t *d) {
	if (d->st_open) {
		http_stream_close(&d->st);
		d->st_open = false;
	}
	free(d->mem);
	d->mem = NULL;
	d->mem_len = 0;
	d->mem_off = 0;
	d->win_want = 0;
	d->win_end = -1;
	d->win_expected = 0;
	d->win_got = 0;
	d->win_whole = false;
}

static bool refresh_file(download_t *d) {
	if (d->refreshed) {
		return false;
	}
	d->refreshed = true;
	yandex_file_t fresh;
	// Only the same file under a new address will do: a different codec, or
	// plain bytes where encrypted ones were coming (or the other way round),
	// would splice two files into one.
	if (!yandex_file_info(d->track_id, &fresh) || strcmp(fresh.codec, d->file.codec) != 0 ||
		!fresh.key[0] != !d->file.key[0]) {
		return false;
	}
	snprintf(d->file.url, sizeof(d->file.url), "%s", fresh.url);
	if (fresh.key[0] && strcmp(fresh.key, d->file.key) != 0) {
		size_t len = 0;
		if (!hex_key(fresh.key, d->key, &len) || len != d->key_len) {
			snprintf(d->error, sizeof(d->error), "%s", tr("yandex_cannot_decrypt"));
			d->range_fatal = true;
			return false;
		}
		snprintf(d->file.key, sizeof(d->file.key), "%s", fresh.key);
	}
	// A new address may be a different storage host: ask its Range behaviour
	// again. The http_stream_open limitation is the player's, not the host's.
	d->range_verified = false;
	if (d->range_mode == RANGE_MODE_IGNORED) {
		d->range_mode = RANGE_MODE_UNKNOWN;
	}
	return true;
}

// http_request() keeps the Range header across redirects while
// http_stream_open() drops extra headers on a redirect; remembering the final
// URL lets the stream ask the host that answered directly.
static void adopt_final_url(download_t *d) {
	const char *final = http_last_final_url();
	if (final && final[0] && strcmp(final, d->file.url) != 0 && strlen(final) < sizeof(d->file.url)) {
		snprintf(d->file.url, sizeof(d->file.url), "%s", final);
	}
}

// A tiny Range GET used only to learn the status (206 or 200) when a stream
// that opened at a non-zero offset could not be told apart from a full 200.
static int probe_range(download_t *d, long pos) {
	char headers[96];
	snprintf(headers, sizeof(headers), "Range: bytes=%ld-%ld\r\n", pos, pos);
	http_req_t req = {0};
	req.method = "GET";
	req.extra_headers = headers;
	req.want_error_body = true;
	req.allow_empty_body = true;
	char *body = NULL;
	size_t len = 0;
	int status = 0;
	bool ok = http_request(d->file.url, &req, &body, &len, 1, RANGE_TIMEOUT_SECS, &status);
	if (ok) {
		adopt_final_url(d);
	}
	free(body);
	return status;
}

// One closed Range request through http_request(), used when a stream cannot
// carry a partial range. The body is capped at `want`; a shorter body is a
// short window and the next one continues from where it ended.
static range_get_t fetch_buffered(download_t *d, long start, long want, int *status_out) {
	long end = start + want - 1;
	char headers[96];
	snprintf(headers, sizeof(headers), "Range: bytes=%ld-%ld\r\n", start, end);
	http_req_t req = {0};
	req.method = "GET";
	req.extra_headers = headers;
	req.want_error_body = true;
	req.allow_empty_body = true;
	char *body = NULL;
	size_t len = 0;
	int status = 0;
	bool ok = http_request(d->file.url, &req, &body, &len, (size_t)want, RANGE_TIMEOUT_SECS, &status);
	if (ok) {
		adopt_final_url(d);
	}
	*status_out = status;
	if (status == 0) {
		free(body);
		return RANGE_GET_NETERR;
	}
	if (status >= 400 && status != 416) {
		free(body);
		return RANGE_GET_REFUSED;
	}
	if (!ok) {
		// Body read failed or the response was cut short. Nothing is kept:
		// the next attempt asks for the same range again.
		free(body);
		return RANGE_GET_NETERR;
	}
	if (status == 416) {
		free(body);
		return RANGE_GET_EOF;
	}
	if (status == 200) {
		free(body);
		return RANGE_GET_IGNORED;
	}
	if (status != 206) {
		free(body);
		return RANGE_GET_REFUSED;
	}
	if (!body || len == 0) {
		free(body);
		return RANGE_GET_EMPTY;
	}
	d->mem = (uint8_t *)body;
	d->mem_len = len;
	d->mem_off = 0;
	d->win_want = want;
	d->win_expected = (long)len;
	d->win_got = 0;
	d->win_whole = false;
	d->win_end = start + (long)len - 1;
	if (d->src_total > 0 && d->win_end >= d->src_total) {
		d->win_end = d->src_total - 1;
	}
	return RANGE_GET_OK;
}

// Opens the whole file from byte 0, without a Range header: the safe way to
// serve a server that ignores Range.
static bool open_whole(download_t *d) {
	if (!http_stream_open(&d->st, d->file.url, &(http_stream_opts_t){ .timeout_secs = RANGE_TIMEOUT_SECS })) {
		return false;
	}
	d->st_open = true;
	d->win_want = 0;
	d->win_expected = d->st.content_length;
	d->win_got = 0;
	d->win_whole = true;
	if (d->st.content_length > 0) {
		d->src_total = d->st.content_length;
		d->win_end = d->src_total - 1;
	} else {
		d->win_end = -1;
	}
	return true;
}

// Opens the next window at src_pos. True when a stream, a buffered window or
// EOF is ready; false on a fatal/refused failure (d->error set).
static bool open_window(download_t *d) {
	for (int attempt = 0; attempt < 3 && !d->abandon; attempt++) {
		if (d->range_fatal) {
			return false;
		}
		if (d->range_mode == RANGE_MODE_IGNORED) {
			if (d->src_pos != 0) {
				printf("yandex: %s: server ignored Range at %ld, cannot resume\n", d->track_id, d->src_pos);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				d->range_fatal = true;
				return false;
			}
			if (open_whole(d)) {
				printf("yandex: %s: server ignored Range, streaming the whole file\n", d->track_id);
				return true;
			}
		} else {
			if (d->src_total > 0 && d->src_pos >= d->src_total) {
				d->eof = true;
				return true;
			}
			long start = d->src_pos;
			long want = RANGE_WINDOW;
			if (d->src_total > 0 && want > d->src_total - start) {
				want = d->src_total - start;
			}
			if (want <= 0) {
				d->eof = true;
				return true;
			}
			long end = start + want - 1;
			int status = 0;

			if (!d->range_buffered) {
				char headers[96];
				snprintf(headers, sizeof(headers), "Range: bytes=%ld-%ld\r\n", start, end);
				http_stream_opts_t opts = {.timeout_secs = RANGE_TIMEOUT_SECS, .extra_headers = headers};
				if (http_stream_open(&d->st, d->file.url, &opts)) {
					d->st_open = true;
					d->win_got = 0;
					d->win_want = want;
					long len = d->st.content_length;
					if (start == 0 && len > want) {
						// 200 with the whole file from the first byte: safe.
						d->win_whole = true;
						d->win_expected = len;
						d->src_total = len;
						d->win_end = len - 1;
						d->range_mode = RANGE_MODE_IGNORED;
						printf("yandex: %s: server ignored Range, streaming the whole file\n", d->track_id);
						return true;
					}
					if (start > 0) {
						bool looks_whole = len > want || (d->src_total > 0 && len > d->src_total - start) ||
										   (d->src_total > 0 && len == d->src_total);
						if (looks_whole) {
							window_close(d);
							printf("yandex: %s: server ignored Range at %ld (HTTP 200)\n", d->track_id, start);
							snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
							d->range_fatal = true;
							return false;
						}
						if (!d->range_verified) {
							long total_len = len;
							window_close(d);
							int probe = probe_range(d, start);
							if (d->abandon) {
								return false;
							}
							if (probe == 206) {
								d->range_verified = true;
								d->range_mode = RANGE_MODE_WINDOWS;
								attempt--; // not a failed attempt: open the stream again
								continue;
							}
							if (probe == 200) {
								// The full body started at byte 0. If its length is
								// exactly what has already been read from byte 0,
								// the track is already complete.
								if (total_len > 0 && start == total_len) {
									d->src_total = total_len;
									d->range_mode = RANGE_MODE_IGNORED;
									d->eof = true;
									return true;
								}
								printf("yandex: %s: server ignored Range at %ld (HTTP 200)\n", d->track_id, start);
								snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
								d->range_fatal = true;
								return false;
							}
							if (probe == 416) {
								d->eof = true;
								return true;
							}
							if (probe > 0) {
								printf("yandex: %s: range %ld-%ld refused (HTTP %d)\n", d->track_id, start, end, probe);
								snprintf(d->error, sizeof(d->error), "%s: HTTP %d", tr("download_failed"), probe);
							} else {
								const char *why = http_last_error();
								printf("yandex: %s: range %ld-%ld failed%s%s\n", d->track_id, start, end,
									   why && why[0] ? ": " : "", why && why[0] ? why : "");
								snprintf(d->error, sizeof(d->error), "%s", why && why[0] ? why : tr("download_failed"));
							}
							// fall through to retry/refresh
						} else {
							d->win_whole = false;
							d->win_expected = len;
							d->win_end = len > 0 ? start + len - 1 : end;
							if (d->src_total > 0 && d->win_end >= d->src_total) {
								d->win_end = d->src_total - 1;
							}
							return true;
						}
					} else {
						d->win_whole = false;
						d->win_expected = len;
						d->win_end = len > 0 ? start + len - 1 : end;
						if (d->src_total > 0 && d->win_end >= d->src_total) {
							d->win_end = d->src_total - 1;
						}
						return true;
					}
				}
			}

			// No streaming (or stream_open refused the partial response):
			// one bounded Range GET, whose status is explicit. The body is
			// held in RAM for this path, so cap what it asks for.
			if (want > RANGE_BUFFERED_MAX) {
				want = RANGE_BUFFERED_MAX;
				end = start + want - 1;
			}
			bool was_buffered = d->range_buffered;
			range_get_t got = fetch_buffered(d, start, want, &status);
			if (d->abandon) {
				window_close(d);
				return false;
			}
			if (got == RANGE_GET_OK) {
				if (!was_buffered && start > 0) {
					d->range_buffered = true;
					d->range_verified = true;
					printf("yandex: %s: stream open refused a partial range, fetching windows with Range GETs\n",
						   d->track_id);
				}
				return true;
			}
			if (got == RANGE_GET_EOF) {
				if (start > 0) {
					d->eof = true;
					return true;
				}
				printf("yandex: %s: empty file (range at 0 refused)\n", d->track_id);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				d->range_fatal = true;
				return false;
			}
			if (got == RANGE_GET_IGNORED) {
				if (start == 0) {
					d->range_mode = RANGE_MODE_IGNORED;
					attempt--; // not a failed attempt: next pass opens the whole file
					continue;
				}
				printf("yandex: %s: server ignored Range at %ld (HTTP 200)\n", d->track_id, start);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				d->range_fatal = true;
				return false;
			}
			if (got == RANGE_GET_EMPTY) {
				printf("yandex: %s: empty Range response at %ld\n", d->track_id, start);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				d->range_fatal = true;
				return false;
			}
			if (status > 0) {
				printf("yandex: %s: range %ld-%ld refused (HTTP %d)\n", d->track_id, start, end, status);
				snprintf(d->error, sizeof(d->error), "%s: HTTP %d", tr("download_failed"), status);
			} else {
				const char *why = http_last_error();
				printf("yandex: %s: range %ld-%ld failed%s%s\n", d->track_id, start, end, why && why[0] ? ": " : "",
					   why && why[0] ? why : "");
				snprintf(d->error, sizeof(d->error), "%s", why && why[0] ? why : tr("download_failed"));
			}
		}

		// The signed address lives a limited time: a refused range or open is
		// retried once with a fresh one, which costs one get-file-info.
		if (refresh_file(d)) {
			continue;
		}
		if (d->range_fatal) {
			return false;
		}
		if (d->abandon) {
			return false;
		}
		sleep(1);
	}
	if (!d->abandon && !d->error[0]) {
		const char *why = http_last_error();
		snprintf(d->error, sizeof(d->error), "%s", why && why[0] ? why : tr("download_failed"));
	}
	return false;
}

// A detached download (yandexcache_fetch: a track saved to the library) never
// competes with what is being listened to: while the cache or any other
// service is downloading, it lets go of its connection and waits, then picks
// up where it was with a ranged request. The playing track gets the whole of
// the Wi-Fi and the card, and the saved file loses nothing but time.
static bool others_downloading(void) {
	if (yandexcache_busy()) {
		return true;
	}
	// Another service's download on the card: this player's registry
	// (service.h) answers for every service that is open. The fork also asked
	// whether it was playback rather than a save; this player's table has one
	// answer for both, so a save by another service is waited for as well --
	// slower, never wrong.
	for (int i = 0; i < service_count(); i++) {
		const sonix_addon_service_t *p = service_at(i);
		if (p && p->id && strcmp(p->id, "yandex") != 0 && p->downloading && p->downloading()) {
			return true;
		}
	}
	return false;
}

// A save to the library (detached) lets go of its connection while anything
// playback needs is coming down, and resumes from the same byte with the next
// ranged window.
static void give_way(download_t *d) {
	if (!d->detached || !others_downloading()) {
		return;
	}
	if (d->mem && d->mem_off < d->mem_len) {
		return; // already fetched into memory; no connection is held
	}
	if (d->st_open) {
		window_close(d);
	}
	printf("yandex: saving %s waits for playback's download (at %ld bytes)\n", d->track_id, d->src_pos);
	while (!d->abandon && others_downloading()) {
		usleep(500 * 1000);
	}
	if (!d->abandon) {
		printf("yandex: saving %s goes on\n", d->track_id);
	}
}

// Reads up to `n` bytes at the source position, decrypted. 0 at the end of
// the file, -1 on failure.
static long src_read(download_t *d, uint8_t *buf, long n) {
	if (n <= 0) {
		return 0;
	}
	for (int stalls = 0;;) {
		if (d->abandon) {
			return -1;
		}
		if (d->eof || (d->src_total > 0 && d->src_pos >= d->src_total)) {
			return 0;
		}
		if (d->mem && d->mem_off < d->mem_len) {
			long got = (long)(d->mem_len - d->mem_off);
			if (got > n) {
				got = n;
			}
			memcpy(buf, d->mem + d->mem_off, (size_t)got);
			d->mem_off += (size_t)got;
			d->win_got += got;
			if (d->mem_off >= d->mem_len) {
				free(d->mem);
				d->mem = NULL;
				d->mem_len = 0;
				d->mem_off = 0;
				d->win_end = -1;
			}
			if (d->encrypted) {
				static const uint8_t ZERO_IV[16] = {0};
				if (!crypto_aes_ctr(d->key, d->key_len, ZERO_IV, buf, buf, (size_t)got, (uint64_t)d->src_pos)) {
					snprintf(d->error, sizeof(d->error), "%s", tr("yandex_cannot_decrypt"));
					return -1;
				}
			}
			d->src_pos += got;
			return got;
		}
		if (d->mem) {
			free(d->mem);
			d->mem = NULL;
			d->mem_len = 0;
			d->mem_off = 0;
		}
		give_way(d);
		if (d->abandon) {
			return -1;
		}
		if (!d->st_open) {
			if (!open_window(d)) {
				return -1;
			}
			if (d->eof) {
				return 0;
			}
			if (d->mem) {
				continue;
			}
		}
		if (!d->st_open) {
			continue;
		}
		long want = n;
		if (d->win_end >= 0) {
			long left = d->win_end - d->src_pos + 1;
			if (left <= 0) {
				window_close(d);
				continue;
			}
			if (want > left) {
				want = left;
			}
		}
		int got = http_stream_read(&d->st, buf, (int)want);
		if (got > 0) {
			d->win_got += got;
			if (d->encrypted) {
				static const uint8_t ZERO_IV[16] = {0};
				if (!crypto_aes_ctr(d->key, d->key_len, ZERO_IV, buf, buf, (size_t)got, (uint64_t)d->src_pos)) {
					snprintf(d->error, sizeof(d->error), "%s", tr("yandex_cannot_decrypt"));
					return -1;
				}
			}
			d->src_pos += got;
			return got;
		}
		if (d->abandon) {
			window_close(d);
			return -1;
		}
		// End of this response or a drop. A whole-file response is the end
		// only when its Content-Length is reached; a bounded window is closed
		// and the next one continues from src_pos, so a short window or a
		// dropped connection resumes seamlessly.
		bool premature = false;
		if (d->win_whole) {
			if (d->src_total > 0 && d->src_pos < d->src_total) {
				premature = true;
			} else {
				window_close(d);
				d->eof = true;
				return 0;
			}
		} else if (got == 0 && d->win_expected > 0 && d->win_got >= d->win_expected) {
			window_close(d);
			continue;
		} else if (got < 0) {
			premature = true;
		} else if (d->win_end >= 0 && d->src_pos <= d->win_end) {
			// The response ended before the requested window did: either a
			// short window or a drop; the next Range at src_pos tells (416
			// means the end of the file).
			premature = true;
		} else {
			window_close(d);
			continue;
		}
		if (premature) {
			bool had = d->win_got > 0;
			window_close(d);
			if (!had && ++stalls >= 4) {
				printf("yandex: %s: connection lost at %ld bytes\n", d->track_id, d->src_pos);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				return -1;
			}
		}
	}
}

static bool src_read_full(download_t *d, uint8_t *buf, long n) {
	long done = 0;
	while (done < n) {
		long got = src_read(d, buf + done, n - done);
		if (got <= 0) {
			return false;
		}
		done += got;
	}
	return true;
}

// ---------------------------------------------------------------------------
// the download thread
// ---------------------------------------------------------------------------

// The card this device writes through times out (jzmmc, 3 s) when the page
// cache is pushed at it faster than it retires the pages: the download thread
// then sits in balance_dirty_pages_ratelimited, every fsync in the player (the
// log, the library journal) waits behind it, and the playback thread waits on a
// page that is being written back -- the whole process in D state, which reads
// as a freeze. A 25-45 MB lossless track arriving at network speed is 2-4 MB/s
// of dirty pages; common/cardpace.h holds every download in the tree to what
// the card has been seen to take.
static void note_written(download_t *d, long written) {
	if (d->detached) {
		d->written = written;
		if (d->progress) {
			d->progress(written, d->src_total, d->progress_user);
		}
		cardpace_note(&d->pace, written);
		return;
	}
	pthread_mutex_lock(&lock);
	d->written = written;
	pthread_cond_broadcast(&changed);
	pthread_mutex_unlock(&lock);
	growfile_progress(d->part[0] && d->whole ? d->part : d->path, written);
	cardpace_note(&d->pace, written);
}

static void write_error(download_t *d) {
	int saved_errno = errno ? errno : EIO;
	snprintf(d->error, sizeof(d->error), "%s: %s", tr("download_failed"), strerror(saved_errno));
}

static bool flush_output(download_t *d) {
	if (fflush(d->f) != 0) {
		write_error(d);
		return false;
	}
	return true;
}

static bool copy_raw(download_t *d) {
	uint8_t *buf = malloc(64 * 1024);
	if (!buf) {
		return false;
	}
	long written = 0;
	bool ok = true;
	for (;;) {
		long got = src_read(d, buf, 64 * 1024);
		if (got == 0) {
			break;
		}
		if (got < 0) {
			ok = false;
			break;
		}
		if (fwrite(buf, 1, (size_t)got, d->f) != (size_t)got) {
			write_error(d);
			ok = false;
			break;
		}
		if (!flush_output(d)) {
			ok = false;
			break;
		}
		written += got;
		note_written(d, written);
	}
	free(buf);
	return ok;
}

// Copies `n` bytes of the source through the unwrapper (`u` set) or drops
// them (`u` NULL), a buffer at a time; -1 for "to the end of the file".
static bool pass_through(download_t *d, mp4flac_t *u, long n) {
	uint8_t *buf = malloc(64 * 1024);
	if (!buf) {
		return false;
	}
	bool ok = true;
	while (ok && n != 0) {
		long want = n < 0 || n > 64 * 1024 ? 64 * 1024 : n;
		long got = src_read(d, buf, want);
		if (got == 0 && n < 0) {
			break;
		}
		if (got <= 0) {
			ok = false;
			break;
		}
		if (u) {
			ok = yandex_mp4flac_payload(u, buf, (size_t)got);
			if (!ok && ferror(d->f)) {
				write_error(d);
			}
			ok = ok && flush_output(d);
			if (ok) {
				note_written(d, u->written);
			}
		}
		if (n > 0) {
			n -= got;
		}
	}
	free(buf);
	return ok;
}

// flac-mp4: everything before the first moof is the init segment; after that
// the file is moof+mdat pairs, each handed to mp4flac whole. One fragment in
// RAM at a time.
//
// A file that is not fragmented -- moov, then a single mdat holding every
// frame -- is unwrapped too: its mdat is FLAC frames back to back, streamed
// through as it arrives rather than held. Yandex's own files are fragmented
// (its web player feeds them to Media Source Extensions, which wants that),
// but nothing on the service's side promises it.
static bool unwrap_mp4(download_t *d) {
	mp4flac_t u;
	memset(&u, 0, sizeof(u));
	uint8_t *init = NULL, *seg = NULL;
	long init_len = 0, seg_len = 0;
	bool begun = false, whole = false, ok = false;

	for (;;) {
		uint8_t head[16];
		long got = src_read(d, head, 1);
		if (got == 0) {
			ok = begun && u.written > u.header_bytes;
			break;
		}
		if (got < 0 || !src_read_full(d, head + 1, 7)) {
			break;
		}
		uint64_t size = (uint64_t)head[0] << 24 | (uint64_t)head[1] << 16 | (uint64_t)head[2] << 8 | head[3];
		long hlen = 8;
		if (size == 1) {
			if (!src_read_full(d, head + 8, 8)) {
				break;
			}
			size = 0;
			for (int i = 8; i < 16; i++) {
				size = size << 8 | head[i];
			}
			hlen = 16;
		}
		bool is_moof = memcmp(head + 4, "moof", 4) == 0;
		bool is_mdat = memcmp(head + 4, "mdat", 4) == 0;
		bool to_end = size == 0; // "the rest of the file"
		if (is_mdat && !begun && init_len > 0) {
			// Not fragmented: the header is all there is before the audio.
			if (!mp4flac_begin(&u, d->f, "flac", init, (size_t)init_len)) {
				if (ferror(d->f)) {
					write_error(d);
				} else {
					snprintf(d->error, sizeof(d->error), "%s", tr("yandex_unsupported_file"));
				}
				break;
			}
			begun = whole = true;
			printf("yandex: %s is a whole MP4, its mdat streamed through\n", d->track_id);
		}
		if (whole) {
			// The mdat goes through; whatever follows it (an index, padding)
			// is read past.
			if ((!to_end && size < (uint64_t)hlen) || !pass_through(d, is_mdat ? &u : NULL, to_end ? -1 : (long)(size - (uint64_t)hlen))) {
				break;
			}
			if (to_end) {
				ok = u.written > u.header_bytes;
				break;
			}
			continue;
		}
		if (size < (uint64_t)hlen || size > (uint64_t)MAX_BOX) {
			snprintf(d->error, sizeof(d->error), "%s", tr("yandex_unsupported_file"));
			break;
		}
		if (!begun && !is_moof) {
			if (init_len + (long)size > MAX_INIT) {
				snprintf(d->error, sizeof(d->error), "%s", tr("yandex_unsupported_file"));
				break;
			}
			uint8_t *grown = realloc(init, (size_t)(init_len + (long)size));
			if (!grown) {
				break;
			}
			init = grown;
			memcpy(init + init_len, head, (size_t)hlen);
			if (!src_read_full(d, init + init_len + hlen, (long)size - hlen)) {
				break;
			}
			init_len += (long)size;
			continue;
		}
		if (!begun) {
			if (!mp4flac_begin(&u, d->f, "flac", init, (size_t)init_len)) {
				if (ferror(d->f)) {
					write_error(d);
				} else {
					snprintf(d->error, sizeof(d->error), "%s", tr("yandex_unsupported_file"));
				}
				break;
			}
			begun = true;
		}
		// Collect moof, then hand it over with the mdat that follows.
		uint8_t *grown = realloc(seg, (size_t)(seg_len + (long)size));
		if (!grown) {
			break;
		}
		seg = grown;
		memcpy(seg + seg_len, head, (size_t)hlen);
		if (!src_read_full(d, seg + seg_len + hlen, (long)size - hlen)) {
			break;
		}
		seg_len += (long)size;
		if (is_mdat) {
			if (!mp4flac_segment(&u, seg, (size_t)seg_len)) {
				if (ferror(d->f)) {
					write_error(d);
				}
				break;
			}
			if (!flush_output(d)) {
				break;
			}
			note_written(d, u.written);
			seg_len = 0;
		}
	}
	free(init);
	free(seg);
	d->samples = yandex_mp4flac_total_samples(&u);
	return ok;
}

static void *download_main(void *arg) {
	download_t *d = arg;
	// Counted in yandexlive for the whole of it: stop() waits for this count
	// before it forgets the card and closes libcrypto, and this thread is the
	// one that reads both.
	yandexlive_enter(YANDEXLIVE_CACHE);
	// Below the interface and the audio threads, so the TLS and the card
	// writes of a download give way to them on this single core; but not idle
	// class like a sync thread, because playback is reading this file as it
	// grows and an idle thread gets almost nothing while music plays.
	thread_be_low_priority("yandex download");
	cardpace_reset(&d->pace);
	streamturn_acquire();
	bool ok = !d->abandon && (d->unwrap ? unwrap_mp4(d) : copy_raw(d));
	streamturn_release();
	window_close(d);
	if (fclose(d->f) != 0) {
		if (!d->error[0]) {
			write_error(d);
		}
		ok = false;
	}
	ok = ok && !d->abandon;
	const char *growing = d->whole ? d->part : d->path;
	if (ok && d->whole && rename(d->part, d->path) != 0) {
		write_error(d);
		ok = false;
	}
	if (!ok) {
		remove(growing);
		fprintf(stderr, "yandex: download of %s failed: %s\n", d->track_id, d->abandon ? "abandoned" : d->error);
	} else {
		// The STREAMINFO a fragmented file leaves at "unknown length": known
		// now, written in, so seeking and the progress bar work next time.
		if (d->unwrap && d->samples && yandex_mp4flac_patch_total_samples(d->path, d->samples)) {
			printf("yandex: %s is %llu samples long\n", d->track_id, (unsigned long long)d->samples);
		}
		printf("yandex: %s complete (%ld bytes)\n", d->track_id, d->written);
		long took_ms = cardpace_elapsed_ms(&d->pace);
		if (took_ms > 0 && d->written > 0) {
			printf("yandex: %s took %ld s, %ld KB/s (the card is paced to %ld KB/s)\n", d->track_id, took_ms / 1000,
				   d->written / 1024 * 1000 / took_ms, CARDPACE_BYTES_PER_SEC / 1024);
		}
	}
	growfile_finish(growing, ok);

	pthread_mutex_lock(&lock);
	d->finished = true;
	d->ok = ok;
	pthread_cond_broadcast(&changed);
	if (current == d) {
		current = NULL;
	}
	pthread_mutex_unlock(&lock);
	free(d);
	yandexlive_leave(YANDEXLIVE_CACHE);
	return NULL;
}

bool yandexcache_fetch(const char *track_id, const yandex_file_t *file, FILE *out, void (*progress)(long written, long total, void *user), void *user, uint64_t *samples, char *err, size_t err_size) {
	if (samples) {
		*samples = 0;
	}
	if (err && err_size) {
		err[0] = '\0';
	}
	download_t *d = calloc(1, sizeof(*d));
	if (!d) {
		return false;
	}
	snprintf(d->track_id, sizeof(d->track_id), "%s", track_id);
	d->file = *file;
	d->unwrap = strcmp(file->codec, "flac-mp4") == 0;
	d->f = out;
	d->detached = true;
	d->progress = progress;
	d->progress_user = user;
	if (file->key[0]) {
		if (!hex_key(file->key, d->key, &d->key_len) || !crypto_aes_ctr_available(d->key_len)) {
			if (err && err_size) {
				snprintf(err, err_size, "%s", tr("yandex_cannot_decrypt"));
			}
			free(d);
			return false;
		}
		d->encrypted = true;
	}
	pthread_mutex_lock(&lock);
	detached = d;
	pthread_mutex_unlock(&lock);

	bool ok = d->unwrap ? unwrap_mp4(d) : copy_raw(d);
	ok = ok && !d->abandon && flush_output(d);

	pthread_mutex_lock(&lock);
	detached = NULL;
	window_close(d);
	pthread_mutex_unlock(&lock);
	if (!ok && err && err_size) {
		snprintf(err, err_size, "%s", d->abandon ? tr("download_cancelled") : d->error[0] ? d->error : tr("download_failed"));
	}
	if (ok && samples) {
		*samples = d->samples;
	}
	free(d);
	return ok;
}

void yandexcache_fetch_cancel(void) {
	pthread_mutex_lock(&lock);
	if (detached) {
		detached->abandon = true;
		if (detached->st_open) {
			http_stream_wake(&detached->st);
		}
	}
	pthread_mutex_unlock(&lock);
}

// The turn's abandon table: an entry in it is a function pointer into this
// library, so it is registered when the first download needs it and taken back
// by yandexcache_stop() -- the player unmaps the library, and the next abandon
// from another service would otherwise be a call into unmapped code.
static void streamturn_hook(void) { yandexcache_abandon_all(); }
static bool abandon_registered;

static void prune(long room); // below, with the rest of the cache's bounds

bool yandexcache_start(const yandex_track_t *track, const yandex_file_t *file, char *out, size_t size) {
	last_error[0] = '\0';
	if (out && size) {
		out[0] = '\0';
	}
	if (!abandon_registered) {
		// Two callers can reach this at once (the play worker and the save
		// worker); streamturn_register_abandon() ignores a second copy of the
		// same function, so the worst a race costs is a redundant call.
		abandon_registered = true;
		streamturn_register_abandon(streamturn_hook);
	}
	if (!yandexcache_ready()) {
		set_error("%s", tr("download_failed"));
		return false;
	}
	if (yandexcache_find(track->id, out, size)) {
		return true;
	}
	// Already downloading (prefetch got there first): wait for that one
	// rather than abandon it and start again.
	pthread_mutex_lock(&lock);
	if (current && !current->finished && strcmp(current->track_id, track->id) == 0) {
		download_t *d = current;
		snprintf(out, size, "%s", d->path);
		while (current == d && (d->whole || d->written < PREBUFFER_BYTES)) {
			pthread_cond_wait(&changed, &lock);
		}
		bool ok = current == d || yandexcache_find(track->id, NULL, 0);
		pthread_mutex_unlock(&lock);
		if (!ok) {
			set_error("%s", tr("download_failed"));
			if (out && size) {
				out[0] = '\0';
			}
		}
		return ok;
	}
	pthread_mutex_unlock(&lock);

	download_t *d = calloc(1, sizeof(*d));
	if (!d) {
		return false;
	}
	snprintf(d->track_id, sizeof(d->track_id), "%s", track->id);
	d->file = *file;
	d->unwrap = strcmp(file->codec, "flac-mp4") == 0;
	d->whole = strcmp(yandexcache_extension(file->codec), "m4a") == 0;
	yandexcache_path(track->id, yandexcache_extension(file->codec), d->path, sizeof(d->path));
	snprintf(d->part, sizeof(d->part), "%s.part", d->path);
	if (file->key[0]) {
		if (!hex_key(file->key, d->key, &d->key_len) || !crypto_aes_ctr_available(d->key_len)) {
			set_error("%s", tr("yandex_cannot_decrypt"));
			free(d);
			return false;
		}
		d->encrypted = true;
	}
	// Another track still coming down is NOT abandoned from here, tempting as
	// it is: prefetch calls this too, for the track after the one playing, and
	// the download in flight is then usually the very file being played.
	// Abandoning belongs to whoever received a user command -- the page, see
	// streamturn_abandon_all() -- exactly as in qobuzcache.c.
	//
	// What is done instead is wait for it to end. The download thread would
	// wait for the turn anyway (streamturn_acquire), so this costs no time,
	// and it keeps `current` the one download in flight: replacing it while
	// the other still runs would put that one out of reach of every abandon.
	pthread_mutex_lock(&lock);
	while (current && !current->finished) {
		pthread_cond_wait(&changed, &lock);
	}
	pthread_mutex_unlock(&lock);

	// Room for this one before it starts. Its size is only known once the
	// first window answers, so the headroom is a generous hi-res track.
	prune(YANDEXCACHE_PRUNE_HEADROOM);
	const char *target = d->whole ? d->part : d->path;
	d->f = fopen(target, "wb");
	if (!d->f) {
		int saved_errno = errno;
		set_error("%s: %s", tr("download_failed"), strerror(saved_errno));
		free(d);
		return false;
	}

	pthread_mutex_lock(&lock);
	current = d;
	pthread_mutex_unlock(&lock);
	growfile_announce(target, 0);

	pthread_t th;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&attr, 128 * 1024);
	snprintf(out, size, "%s", d->path);
	int thread_error = pthread_create(&th, &attr, download_main, d);
	if (thread_error != 0) {
		set_error("%s: %s", tr("download_failed"), strerror(thread_error));
		if (out && size) {
			out[0] = '\0';
		}
		pthread_attr_destroy(&attr);
		growfile_finish(target, false);
		fclose(d->f);
		remove(target);
		pthread_mutex_lock(&lock);
		current = NULL;
		pthread_cond_broadcast(&changed);
		pthread_mutex_unlock(&lock);
		free(d);
		return false;
	}
	pthread_attr_destroy(&attr);

	// The prebuffer: enough to start (a FLAC or MP3 plays while the rest
	// arrives), or all of it for an MP4 container, whose index may sit at the
	// end of the file.
	pthread_mutex_lock(&lock);
	bool ok;
	for (;;) {
		if (current != d) { // finished (and freed) or replaced
			ok = yandexcache_find(track->id, NULL, 0);
			break;
		}
		if (!d->whole && d->written >= PREBUFFER_BYTES) {
			ok = true;
			break;
		}
		pthread_cond_wait(&changed, &lock);
	}
	pthread_mutex_unlock(&lock);
	if (!ok) {
		set_error("%s", tr("download_failed"));
		if (out && size) {
			out[0] = '\0';
		}
	}
	return ok;
}

// ---------------------------------------------------------------------------
// keeping the cache in bounds
//
// The Qobuz policy (qobuzcache.c), for the same reasons: the cache is a
// waypoint on the user's card, in a directory they never see, so it is held
// under YANDEXCACHE_MAX_BYTES and emptied on the way out. What the queue still
// expects (the track playing and those after it), what was fetched a moment
// ago and is about to be queued, and what is coming down right now are never
// touched by the automatic passes.
//
// There used to be a sweep here as well -- the whole cache cleared every
// YANDEXCACHE_CLEAR_EVERY tracks -- and it is off (0) now, on purpose. This
// device has about a megabyte of free RAM and a card whose writes can take
// seconds: deleting tens of megabytes in one burst, from the thread that is
// also feeding playback, puts the writeback of the whole system behind a card
// that is bad at it. The ceiling already bounds the directory, one track's
// worth at a time, and clear_on_exit() and the Downloads page still empty it
// when that is what is wanted.
// ---------------------------------------------------------------------------

static pthread_mutex_t keep_lock = PTHREAD_MUTEX_INITIALIZER;
static char protected_paths[YANDEXCACHE_PROTECTED_MAX][512];
static int protected_count;

// Ring of the most recently fetched tracks: the safety net for the moment
// between "the file exists" and "the queue knows about it".
#define RECENT_MAX 8
static char recent_paths[RECENT_MAX][512];
static int recent_next;

void yandexcache_set_protected(const char *const *paths, int count) {
	pthread_mutex_lock(&keep_lock);
	protected_count = 0;
	for (int i = 0; i < count && protected_count < YANDEXCACHE_PROTECTED_MAX; i++) {
		if (paths[i] && paths[i][0]) {
			snprintf(protected_paths[protected_count++], sizeof(protected_paths[0]), "%s", paths[i]);
		}
	}
	pthread_mutex_unlock(&keep_lock);
}

// True when `stem` (a path with its last extension cut) is the start of `path`
// up to one of its dots: "…/101" and "…/101.flac" both belong to "…/101.flac",
// "…/10" does not.
static bool stem_of(const char *stem, const char *path) {
	size_t len = strlen(stem);
	return path[0] && strncmp(path, stem, len) == 0 && (path[len] == '.' || path[len] == '\0');
}

static bool is_kept_stem(const char *stem) {
	if (growfile_prefix_is_growing(stem)) {
		return true;
	}
	bool keep = false;
	pthread_mutex_lock(&keep_lock);
	for (int i = 0; i < protected_count && !keep; i++) {
		keep = stem_of(stem, protected_paths[i]);
	}
	for (int i = 0; i < RECENT_MAX && !keep; i++) {
		keep = stem_of(stem, recent_paths[i]);
	}
	pthread_mutex_unlock(&keep_lock);
	return keep;
}

typedef struct {
	char name[64];
	long size;
	long atime; // last access: what is actually being listened to
} entry_t;

#define PRUNE_MAX_ENTRIES 512

// Visits every file of the cache. `keep` (may be NULL) spares those whose
// stem it accepts. Fills `out` (up to `max`) with what may go and returns how
// many; `total` gets the size of everything.
static int scan(entry_t *out, int max, long *total, bool (*keep)(const char *stem)) {
	*total = 0;
	int count = 0;
	DIR *d = opendir(cache_dir);
	if (!d) {
		return 0;
	}
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.') {
			continue;
		}
		char path[640];
		if ((size_t)snprintf(path, sizeof(path), "%s/%s", cache_dir, e->d_name) >= sizeof(path)) {
			continue;
		}
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
			continue;
		}
		*total += (long)st.st_size;
		char *dot = strrchr(path + strlen(cache_dir) + 1, '.');
		if (dot) {
			*dot = '\0';
		}
		if (keep && keep(path)) {
			continue;
		}
		if (out && count < max && strlen(e->d_name) < sizeof(out[0].name)) {
			snprintf(out[count].name, sizeof(out[count].name), "%.*s", (int)sizeof(out[count].name) - 1, e->d_name); // fits: checked above
			out[count].size = (long)st.st_size;
			out[count].atime = (long)st.st_atime;
			count++;
		}
	}
	closedir(d);
	return count;
}

// Drops the least recently listened to until `room` more bytes fit under the
// ceiling. Borrowed memory, given straight back: this runs once per download.
static void prune(long room) {
	entry_t *entries = malloc(sizeof(*entries) * PRUNE_MAX_ENTRIES);
	if (!entries) {
		return;
	}
	long total;
	int count = scan(entries, PRUNE_MAX_ENTRIES, &total, is_kept_stem);
	bool announced = false;
	for (int i = 0; i < count && total + room > YANDEXCACHE_MAX_BYTES; i++) {
		int oldest = i;
		for (int k = i + 1; k < count; k++) {
			if (entries[k].atime < entries[oldest].atime) {
				oldest = k;
			}
		}
		entry_t tmp = entries[i];
		entries[i] = entries[oldest];
		entries[oldest] = tmp;
		char path[640];
		snprintf(path, sizeof(path), "%s/%s", cache_dir, entries[i].name);
		if (remove(path) == 0) {
			if (!announced) {
				announced = true;
				printf("yandexcache: %ld MB over the %ld MB ceiling, the oldest tracks go\n",
					   (total + room - YANDEXCACHE_MAX_BYTES) / (1024 * 1024), YANDEXCACHE_MAX_BYTES / (1024 * 1024));
			}
			total -= entries[i].size;
			printf("yandexcache: removed %s (%ld KB)\n", entries[i].name, entries[i].size / 1024);
		}
	}
	free(entries);
}

static void clear_files(bool (*keep)(const char *stem)) {
	if (!yandexcache_ready()) {
		return;
	}
	entry_t *entries = malloc(sizeof(*entries) * PRUNE_MAX_ENTRIES);
	if (!entries) {
		return;
	}
	long total;
	int count = scan(entries, PRUNE_MAX_ENTRIES, &total, keep);
	int removed = 0;
	for (int i = 0; i < count; i++) {
		char path[640];
		snprintf(path, sizeof(path), "%s/%s", cache_dir, entries[i].name);
		removed += remove(path) == 0;
	}
	free(entries);
	printf("yandexcache: cleared (%d files)\n", removed);
}

void yandexcache_note_played(const char *path) {
	if (!yandexcache_ready() || !path || !path[0]) {
		return;
	}
	pthread_mutex_lock(&keep_lock);
	snprintf(recent_paths[recent_next], sizeof(recent_paths[0]), "%s", path);
	recent_next = (recent_next + 1) % RECENT_MAX;
	pthread_mutex_unlock(&keep_lock);
}

// What a clear the user asks for spares: only the file coming down right now.
// Unlike the other services' caches, a Yandex AAC file grows under ".part" and
// is renamed when whole, so removing it mid-download fails the rename and
// with it the track being listened to; everything else goes.
static bool is_growing_stem(const char *stem) { return growfile_prefix_is_growing(stem); }

void yandexcache_clear(void) {
	if (!yandexcache_ready()) {
		return;
	}
	printf("yandexcache: clearing the cache on request\n");
	clear_files(is_growing_stem);
}

void yandexcache_clear_on_exit(void) {
	if (!yandexcache_ready()) {
		return;
	}
	printf("yandexcache: shutting down, clearing the cache\n");
	yandexcache_abandon_all();
	clear_files(NULL);
}

// The addon being unloaded: every download gives up, the thread of
// download_main is waited for, the streamturn hook is taken back, and the module
// forgets the card.
//
// The files stay -- what is on the card is the user's, and a cache is re-read
// by the next run -- but the state that names them goes, so that a reload does
// not believe a directory it has not opened yet. A fetch running on somebody
// else's thread (yandexdl's worker, given a FILE of its own) is stopped with
// that module: nothing here owns it.
bool yandexcache_stop(void) {
	yandexcache_abandon_all();
	bool safe = yandexlive_wait(YANDEXLIVE_CACHE, "the cache", YANDEXLIVE_WAIT_MS);

	// After the wait, and never before: abandon_all is reached from other
	// services' workers, and the pointer must stay valid for as long as any of
	// this addon's downloads can still be abandoned by it.
	if (abandon_registered) {
		streamturn_unregister_abandon(streamturn_hook);
		abandon_registered = false;
	}

	pthread_mutex_lock(&lock);
	cache_dir[0] = '\0';
	addon_cache[0] = '\0'; // the directory was the old card's: init() sets it again
	current = NULL;		   // its thread has returned and freed it
	detached = NULL;
	sidecar_generation++; // answers already on their way belong to the old card
	pthread_mutex_unlock(&lock);

	network_wanted = false;
	pthread_mutex_lock(&keep_lock);
	protected_count = 0;
	memset(protected_paths, 0, sizeof(protected_paths));
	memset(recent_paths, 0, sizeof(recent_paths));
	recent_next = 0;
	pthread_mutex_unlock(&keep_lock);
	return safe;
}

// ---------------------------------------------------------------------------
// sidecars
// ---------------------------------------------------------------------------

// No card descriptor is held during HTTP. Re-admission also rejects a
// result from before a USB handoff, a card change or playback cancellation.
static int sidecar_pin(const char *path, unsigned generation) {
	char root[400], dir[400];
	int pin = yandex_storage_pin_card(root, sizeof(root));
	if (pin < 0) {
		return -1;
	}
	pthread_mutex_lock(&lock);
	bool current_generation = generation == sidecar_generation;
	snprintf(dir, sizeof(dir), "%s", cache_dir);
	pthread_mutex_unlock(&lock);
	// The cache is in the addon's folder now, so "is this still the same card's
	// cache" is two questions: the pinned root is what the cache's path starts
	// with, and the file is inside that cache.
	size_t root_len = strlen(root), dir_len = strlen(dir);
	bool same = current_generation && dir_len > root_len && strncmp(dir, root, root_len) == 0 &&
				strncmp(path, dir, dir_len) == 0 && path[dir_len] == '/';
	if (!same) {
		close(pin);
		return -1;
	}
	return pin;
}

void yandexcache_write_tags(const yandex_track_t *track, const char *path) {
	if (!track || !path || !path[0] || !track->title[0]) {
		return;
	}
	pthread_mutex_lock(&lock);
	unsigned generation = sidecar_generation;
	pthread_mutex_unlock(&lock);
	int pin = sidecar_pin(path, generation);
	if (pin < 0) {
		return;
	}
	char tags[600], tmp[620];
	snprintf(tags, sizeof(tags), "%.560s.tags", path);
	snprintf(tmp, sizeof(tmp), "%s.tmp", tags);
	FILE *f = fopen(tmp, "w");
	if (f) {
		bool ok = fprintf(f, "title=%s\nartist=%s\nalbum=%s\nalbum_id=%s\ntrack=%d\n", track->title, track->artist, track->album, track->album_id, track->track_number) > 0;
		if (fclose(f) != 0) {
			ok = false;
		}
		if (!ok || rename(tmp, tags) != 0) {
			remove(tmp);
		}
	}
	close(pin);
}

void yandexcache_write_cover(const yandex_track_t *track, const char *path) {
	if (!track || !path || !path[0] || !track->cover[0]) {
		return;
	}
	pthread_mutex_lock(&lock);
	unsigned generation = sidecar_generation;
	pthread_mutex_unlock(&lock);
	int pin = sidecar_pin(path, generation);
	if (pin < 0) {
		return;
	}
	char jpg[600];
	const char *dot = strrchr(path, '.');
	snprintf(jpg, sizeof(jpg), "%.*s.jpg", (int)(dot ? dot - path : (long)strlen(path)), path);
	bool have_cover = streamcover_file_valid(jpg);
	close(pin);
	if (have_cover) {
		return;
	}
	// Serialize cover requests: a queue never opens several at once. The lock
	// covers the HTTP wait only, and re-checks the file in case another caller
	// stored it meanwhile.
	pthread_mutex_lock(&cover_lock);
	have_cover = streamcover_file_valid(jpg);
	if (!have_cover) {
		char *body = NULL;
		size_t len = 0;
		if (http_get(track->cover, &body, &len, STREAMCOVER_MAX_BYTES, 15) && streamcover_valid(body, len)) {
			pin = sidecar_pin(path, generation);
			if (pin >= 0) {
				streamcover_store(jpg, body, len);
				close(pin);
			}
		} else {
			const char *why = http_last_error();
			fprintf(stderr, "yandexcache: cover '%s' not downloaded: %s\n", track->cover,
					why && why[0] ? why : "no reason given");
		}
		free(body);
	}
	pthread_mutex_unlock(&cover_lock);
}

void yandexcache_write_sidecars(const yandex_track_t *track, const char *path) {
	yandexcache_write_tags(track, path);
	yandexcache_write_cover(track, path);
}
