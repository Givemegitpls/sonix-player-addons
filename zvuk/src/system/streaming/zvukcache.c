#ifdef SONIX_ZVUK

#include "zvukcache.h"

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
#include "src/system/net/http.h"
#include "src/system/streaming/service.h"
#include "src/system/streaming/streamcover.h"
#include "src/system/streaming/streamturn.h"
#include "src/system/streaming/zvukcompat.h"
#include "src/system/streaming/zvukstop.h"
#include "src/system/device/system.h"

// See zvukcache.h.

#define PREBUFFER_BYTES (384L * 1024)
#define MAX_HEAD (8L * 1024 * 1024) // the boxes before the audio, moov included
#define BUF_SIZE (64 * 1024)
#define MARKER ".incompleto"
#define RANGE_WINDOW (4L * 1024 * 1024) // the fork's window, in bytes
// A buffered Range GET holds its whole body in RAM (d->mem); keep the
// fallback window small on this 57 MB board.
#define RANGE_BUFFERED_MAX (256L * 1024)
#define RANGE_TIMEOUT_SECS 20

// What the CDN does with a closed Range request.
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
	char track_id[ZVUK_ID_MAX];
	char path[512];
	char marker[540];
	zvuk_stream_t stream;
	FILE *f;
	long written;
	bool finished, ok;
	volatile bool abandon;
	char error[256];

	// the source: ranged windows of 4 MB (zvukcache.h)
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
	int refreshes;

	bool detached; // zvukcache_fetch: the caller's file, no growfile, gives way
	void (*progress)(long written, long total, void *user);
	void *progress_user;
	uint64_t samples;

	// Card pacing: the clock cardpace_note() holds this download to -- see
	// common/cardpace.h.
	cardpace_t pace;
} download_t;

static download_t *current;
static download_t *detached;

// The cache's download thread, and the flag that tells it to stop. See
// zvukstop.h for what the count is for.
static zvuk_stop_t threads = ZVUK_STOP_INIT;
static bool stopping;

static void set_error(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(last_error, sizeof(last_error), fmt, ap);
	va_end(ap);
}

const char *zvukcache_last_error(void) { return last_error; }

void zvukcache_set_addon_dir(const char *cache) {
	pthread_mutex_lock(&lock);
	sidecar_generation++;
	snprintf(addon_cache, sizeof(addon_cache), "%s", cache && cache[0] ? cache : "");
	snprintf(cache_dir, sizeof(cache_dir), "%s", addon_cache);
	pthread_mutex_unlock(&lock);
	if (!addon_cache[0]) {
		fprintf(stderr, "zvukcache: no cache directory on the card; tracks play but are not kept\n");
	}
}

void zvukcache_set_root(const char *sd_root) {
	pthread_mutex_lock(&lock);
	sidecar_generation++;
	snprintf(cache_dir, sizeof(cache_dir), "%s", sd_root && sd_root[0] ? addon_cache : "");
	pthread_mutex_unlock(&lock);
}

bool zvukcache_ready(void) { return cache_dir[0] != '\0'; }

const char *zvukcache_dir(void) { return cache_dir[0] ? cache_dir : NULL; }

const char *zvukcache_extension(zvuk_quality_t got) { return got == ZVUK_QUALITY_FLAC ? "flac" : "mp3"; }

void zvukcache_path(const char *track_id, const char *ext, char *out, size_t size) {
	snprintf(out, size, "%s/%s.%s", cache_dir, track_id, ext);
}

static bool complete(const char *path) {
	struct stat st;
	char marker[560];
	snprintf(marker, sizeof(marker), "%s" MARKER, path);
	return stat(path, &st) == 0 && st.st_size > 0 && !growfile_is_growing(path) && access(marker, F_OK) != 0;
}

bool zvukcache_find(const char *track_id, char *out, size_t size) {
	static const char *const EXTS[] = {"flac", "mp3"};
	for (size_t i = 0; cache_dir[0] && i < sizeof(EXTS) / sizeof(EXTS[0]); i++) {
		char path[512];
		zvukcache_path(track_id, EXTS[i], path, sizeof(path));
		if (complete(path)) {
			if (out) {
				snprintf(out, size, "%s", path);
			}
			return true;
		}
	}
	return false;
}

bool zvukcache_owns(const char *path) {
	size_t n = strlen(cache_dir);
	return n && path && strncmp(path, cache_dir, n) == 0 && path[n] == '/';
}

bool zvukcache_is_track(const char *path) {
	if (!zvukcache_owns(path)) {
		return false;
	}
	const char *name = path + strlen(cache_dir) + 1;
	const char *dot = strrchr(name, '.');
	return !strchr(name, '/') && dot && dot > name && (strcmp(dot, ".flac") == 0 || strcmp(dot, ".mp3") == 0);
}

void zvukcache_track_id(const char *path, char *out, size_t size) {
	out[0] = '\0';
	if (!zvukcache_owns(path)) {
		return;
	}
	const char *name = path + strlen(cache_dir) + 1;
	snprintf(out, size, "%.*s", (int)strcspn(name, "."), name);
}

bool zvukcache_album_id(const char *path, char *out, size_t size) {
	out[0] = '\0';
	if (!zvukcache_is_track(path)) {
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

void zvukcache_downloading_id(char *out, size_t size) {
	pthread_mutex_lock(&lock);
	snprintf(out, size, "%s", current && !current->finished ? current->track_id : "");
	pthread_mutex_unlock(&lock);
}

bool zvukcache_busy(void) {
	pthread_mutex_lock(&lock);
	bool busy = current && !current->finished;
	pthread_mutex_unlock(&lock);
	return busy;
}

static volatile bool network_wanted;
void zvukcache_set_network_wanted(bool wanted) { network_wanted = wanted; }
bool zvukcache_network_wanted(void) { return network_wanted; }

void zvukcache_abandon_all(void) {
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
// the source: ranged windows of 4 MB, its address renewed when it stops
// answering
//
// The fork opened a Range request per 4 MB window because Zvuk's storage hosts
// drop long connections: a drop then costs a window, not the track.
// http_stream_open() takes extra headers, so the closed Range header and the
// browser headers go on the first request (and are dropped on a redirect). Each
// response streams straight into the unwrap pipeline. A server that ignores
// Range (answers 200 with the whole file) is accepted only from byte 0; at any
// other offset the download fails rather than splicing bytes 0.. onto the
// middle. src_seek() jumps with a new window when it has to.
//
// This player's http_stream_open() still refuses a 206 whose Content-Range
// does not start at byte 0 (it protects callers that expected a whole file).
// For such a window the request falls back to http_request() with the same
// closed Range; that buffers one 4 MB window, the one place streaming cannot
// be used as long as that check is in the player. addons/yandex/.../yandexcache.c
// is the same module for the other service.
// ---------------------------------------------------------------------------

static void range_headers(char *out, size_t size, long start, long end) {
	const char *browser = zvuk_stream_headers();
	snprintf(out, size, "Range: bytes=%ld-%ld\r\n%s", start, end, browser ? browser : "");
}

static void src_close(download_t *d) {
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

// The address is asked for again (getStream) when the CDN refuses it -- they
// expire -- but only the same quality will do.
static bool refresh_stream(download_t *d) {
	if (d->refreshes >= 2) {
		return false;
	}
	d->refreshes++;
	printf("zvuk: %s: the CDN refused the address, asking for a new one\n", d->track_id);
	zvuk_stream_t fresh;
	if (zvuk_stream(d->track_id, &fresh) && fresh.got == d->stream.got) {
		snprintf(d->stream.url, sizeof(d->stream.url), "%s", fresh.url);
		d->range_verified = false;
		if (d->range_mode == RANGE_MODE_IGNORED) {
			d->range_mode = RANGE_MODE_UNKNOWN;
		}
		return true;
	}
	snprintf(d->error, sizeof(d->error), "%s", tr("zvuk_link_expired"));
	d->range_fatal = true;
	return false;
}

// http_request() keeps the Range header across redirects while
// http_stream_open() drops extra headers on a redirect; remembering the final
// URL lets the stream ask the host that answered directly.
static void adopt_final_url(download_t *d) {
	const char *final = http_last_final_url();
	if (final && final[0] && strcmp(final, d->stream.url) != 0 && strlen(final) < sizeof(d->stream.url)) {
		snprintf(d->stream.url, sizeof(d->stream.url), "%s", final);
	}
}

// A tiny Range GET used only to learn the status (206 or 200) when a stream
// that opened at a non-zero offset could not be told apart from a full 200.
static int probe_range(download_t *d, long pos) {
	char headers[1024];
	range_headers(headers, sizeof(headers), pos, pos);
	http_req_t req = {0};
	req.method = "GET";
	req.extra_headers = headers;
	req.want_error_body = true;
	req.allow_empty_body = true;
	char *body = NULL;
	size_t len = 0;
	int status = 0;
	bool ok = http_request(d->stream.url, &req, &body, &len, 1, RANGE_TIMEOUT_SECS, &status);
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
	char headers[1024];
	range_headers(headers, sizeof(headers), start, end);
	http_req_t req = {0};
	req.method = "GET";
	req.extra_headers = headers;
	req.want_error_body = true;
	req.allow_empty_body = true;
	char *body = NULL;
	size_t len = 0;
	int status = 0;
	bool ok = http_request(d->stream.url, &req, &body, &len, (size_t)want, RANGE_TIMEOUT_SECS, &status);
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
// serve a CDN that ignores Range.
static bool open_whole(download_t *d) {
	const char *browser = zvuk_stream_headers();
	http_stream_opts_t opts = {.timeout_secs = RANGE_TIMEOUT_SECS, .extra_headers = browser ? browser : NULL};
	if (!http_stream_open(&d->st, d->stream.url, &opts)) {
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
	for (int attempt = 0; attempt < 4 && !d->abandon; attempt++) {
		if (d->range_fatal) {
			return false;
		}
		if (d->range_mode == RANGE_MODE_IGNORED) {
			if (d->src_pos != 0) {
				printf("zvuk: %s: server ignored Range at %ld, cannot resume\n", d->track_id, d->src_pos);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				d->range_fatal = true;
				return false;
			}
			if (open_whole(d)) {
				printf("zvuk: %s: server ignored Range, streaming the whole file\n", d->track_id);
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
				char headers[1024];
				range_headers(headers, sizeof(headers), start, end);
				http_stream_opts_t opts = {.timeout_secs = RANGE_TIMEOUT_SECS, .extra_headers = headers};
				if (http_stream_open(&d->st, d->stream.url, &opts)) {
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
						printf("zvuk: %s: server ignored Range, streaming the whole file\n", d->track_id);
						return true;
					}
					if (start > 0) {
						bool looks_whole = len > want || (d->src_total > 0 && len > d->src_total - start) ||
										   (d->src_total > 0 && len == d->src_total);
						if (looks_whole) {
							src_close(d);
							printf("zvuk: %s: server ignored Range at %ld (HTTP 200)\n", d->track_id, start);
							snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
							d->range_fatal = true;
							return false;
						}
						if (!d->range_verified) {
							long total_len = len;
							src_close(d);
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
								printf("zvuk: %s: server ignored Range at %ld (HTTP 200)\n", d->track_id, start);
								snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
								d->range_fatal = true;
								return false;
							}
							if (probe == 416) {
								d->eof = true;
								return true;
							}
							if (probe > 0) {
								printf("zvuk: %s: range %ld-%ld refused (HTTP %d)\n", d->track_id, start, end, probe);
								snprintf(d->error, sizeof(d->error), "%s: HTTP %d", tr("download_failed"), probe);
							} else {
								const char *why = http_last_error();
								printf("zvuk: %s: range %ld-%ld failed%s%s\n", d->track_id, start, end,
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
				src_close(d);
				return false;
			}
			if (got == RANGE_GET_OK) {
				if (!was_buffered && start > 0) {
					d->range_buffered = true;
					d->range_verified = true;
					printf("zvuk: %s: stream open refused a partial range, fetching windows with Range GETs\n",
						   d->track_id);
				}
				return true;
			}
			if (got == RANGE_GET_EOF) {
				if (start > 0) {
					d->eof = true;
					return true;
				}
				printf("zvuk: %s: empty file (range at 0 refused)\n", d->track_id);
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
				printf("zvuk: %s: server ignored Range at %ld (HTTP 200)\n", d->track_id, start);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				d->range_fatal = true;
				return false;
			}
			if (got == RANGE_GET_EMPTY) {
				printf("zvuk: %s: empty Range response at %ld\n", d->track_id, start);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				d->range_fatal = true;
				return false;
			}
			if (status > 0) {
				printf("zvuk: %s: range %ld-%ld refused (HTTP %d)\n", d->track_id, start, end, status);
				snprintf(d->error, sizeof(d->error), "%s: HTTP %d", tr("download_failed"), status);
			} else {
				const char *why = http_last_error();
				printf("zvuk: %s: range %ld-%ld failed%s%s\n", d->track_id, start, end, why && why[0] ? ": " : "",
					   why && why[0] ? why : "");
				snprintf(d->error, sizeof(d->error), "%s", why && why[0] ? why : tr("download_failed"));
			}
		}

		if (refresh_stream(d)) {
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

static bool others_downloading(void) {
	if (zvukcache_busy()) {
		return true;
	}
	// Another service's download on the card: this player's registry
	// (service.h) answers for every service that is open. The fork also asked
	// whether it was playback rather than a save; this player's table has one
	// answer for both, so a save by another service is waited for as well --
	// slower, never wrong.
	for (int i = 0; i < service_count(); i++) {
		const sonix_addon_service_t *p = service_at(i);
		if (p && p->id && strcmp(p->id, "zvuk") != 0 && p->downloading && p->downloading()) {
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
		src_close(d);
	}
	printf("zvuk: saving %s waits for playback's download (at %ld bytes)\n", d->track_id, d->src_pos);
	while (!d->abandon && others_downloading()) {
		usleep(500 * 1000);
	}
}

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
		if (want > BUF_SIZE) {
			want = BUF_SIZE;
		}
		if (d->win_end >= 0) {
			long left = d->win_end - d->src_pos + 1;
			if (left <= 0) {
				src_close(d);
				continue;
			}
			if (want > left) {
				want = left;
			}
		}
		int got = http_stream_read(&d->st, buf, (int)want);
		if (got > 0) {
			d->win_got += got;
			d->src_pos += got;
			return got;
		}
		if (d->abandon) {
			src_close(d);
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
				src_close(d);
				d->eof = true;
				return 0;
			}
		} else if (got == 0 && d->win_expected > 0 && d->win_got >= d->win_expected) {
			src_close(d);
			continue;
		} else if (got < 0) {
			premature = true;
		} else if (d->win_end >= 0 && d->src_pos <= d->win_end) {
			// The response ended before the requested window did: either a
			// short window or a drop; the next Range at src_pos tells (416
			// means the end of the file).
			premature = true;
		} else {
			src_close(d);
			continue;
		}
		if (premature) {
			bool had = d->win_got > 0;
			src_close(d);
			if (!had && ++stalls >= 4) {
				printf("zvuk: %s: connection lost at %ld bytes\n", d->track_id, d->src_pos);
				snprintf(d->error, sizeof(d->error), "%s", tr("download_failed"));
				return -1;
			}
		}
	}
}

static bool src_read_full(download_t *d, uint8_t *buf, long n) {
	for (long done = 0; done < n;) {
		long got = src_read(d, buf + done, n - done);
		if (got <= 0) {
			return false;
		}
		done += got;
	}
	return true;
}

// Moves the source to `pos`: a short way forward is read past. Anything else
// closes the current window and starts a new ranged one at `pos`, which is how
// the mp4 unwrapper reads a moov box that came after the audio.
static bool src_seek(download_t *d, long pos, uint8_t *buf) {
	if (pos >= d->src_pos && pos - d->src_pos <= BUF_SIZE) {
		return src_read_full(d, buf, pos - d->src_pos);
	}
	src_close(d);
	d->eof = false;
	d->src_pos = pos;
	return true;
}

// ---------------------------------------------------------------------------
// writing
// ---------------------------------------------------------------------------

// The card this device writes through times out (jzmmc, 3 s) when the page
// cache is pushed at it faster than it retires the pages: the download thread
// then sits in balance_dirty_pages_ratelimited, every fsync in the player (the
// log, the library journal) waits behind it, and the playback thread waits on a
// page that is being written back -- the whole process in D state, which reads
// as a freeze. A 25-45 MB lossless track arriving at network speed is 2-4 MB/s
// of dirty pages; common/cardpace.h holds every download in the tree to what
// the card has been seen to take. Every track write goes through here, the
// copy_raw() chunks and the FLAC frames the mp4 unwrapper hands to mp4flac;
// cover images are stored by streamcover and never pass through this clock.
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
	growfile_progress(d->path, written);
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

// Everything from the source as it is, after `lead` bytes already read.
static bool copy_raw(download_t *d, uint8_t *buf, const uint8_t *lead, long lead_len) {
	long written = 0;
	if (lead_len > 0) {
		if (fwrite(lead, 1, (size_t)lead_len, d->f) != (size_t)lead_len) {
			write_error(d);
			return false;
		}
		written = lead_len;
		// Directly, not through note_written(): the lead is part of the track,
		// but an 8-byte progress event to the caller is not.
		cardpace_note(&d->pace, written);
	}
	for (;;) {
		long got = src_read(d, buf, BUF_SIZE);
		if (got == 0) {
			return written > 0;
		}
		if (got < 0) {
			return false;
		}
		if (fwrite(buf, 1, (size_t)got, d->f) != (size_t)got) {
			write_error(d);
			return false;
		}
		if (!flush_output(d)) {
			return false;
		}
		written += got;
		note_written(d, written);
	}
}

// `n` bytes of FLAC frames through the unwrapper; -1 = to the end.
static bool frames_through(download_t *d, mp4flac_t *u, uint8_t *buf, long n) {
	while (n != 0) {
		long want = n < 0 || n > BUF_SIZE ? BUF_SIZE : n;
		long got = src_read(d, buf, want);
		if (got == 0 && n < 0) {
			return true;
		}
		if (got <= 0) {
			return false;
		}
		if (!zvuk_mp4flac_payload(u, buf, (size_t)got)) {
			if (ferror(d->f)) {
				write_error(d);
			}
			return false;
		}
		if (!flush_output(d)) {
			return false;
		}
		note_written(d, u->written);
		if (n > 0) {
			n -= got;
		}
	}
	return true;
}

static bool unsupported(download_t *d) {
	if (ferror(d->f)) {
		write_error(d);
		return false;
	}
	snprintf(d->error, sizeof(d->error), "%s", tr("zvuk_unsupported_file"));
	return false;
}

// FLAC in a plain MP4: the boxes before the audio are kept (ftyp, moov...),
// the mdat's payload -- FLAC frames back to back -- is the audio. With the
// moov after the mdat, the mdat is stepped over (one ranged request) to read
// the moov, and the source comes back to the frames (another).
static bool unwrap_mp4(download_t *d, uint8_t *buf, const uint8_t *lead) {
	uint8_t *head = NULL;
	long head_len = 0;
	long mdat_at = -1, mdat_len = -1; // the payload, once the mdat was passed
	bool ok = false;
	mp4flac_t u;
	memset(&u, 0, sizeof(u));
	uint8_t box[16];
	memcpy(box, lead, 8); // the first box's header was read to tell what this is
	bool have_box = true;
	for (;;) {
		if (!have_box) {
			long got = src_read(d, box, 1);
			if (got == 0) {
				ok = unsupported(d); // the end, and no audio met
				break;
			}
			if (got < 0 || !src_read_full(d, box + 1, 7)) {
				break;
			}
		}
		have_box = false;
		long box_at = d->src_pos - 8;
		uint64_t size = (uint64_t)box[0] << 24 | (uint64_t)box[1] << 16 | (uint64_t)box[2] << 8 | box[3];
		long hlen = 8;
		if (size == 1) {
			if (!src_read_full(d, box + 8, 8)) {
				break;
			}
			size = 0;
			for (int i = 8; i < 16; i++) {
				size = size << 8 | box[i];
			}
			hlen = 16;
		}
		bool to_end = size == 0;
		if (!to_end && size < (uint64_t)hlen) {
			ok = unsupported(d);
			break;
		}
		bool is_mdat = memcmp(box + 4, "mdat", 4) == 0;
		if (is_mdat && mdat_at < 0) {
			bool moov_known = false;
			for (long at = 0; at + 8 <= head_len && !moov_known;) {
				uint32_t s = (uint32_t)head[at] << 24 | (uint32_t)head[at + 1] << 16 | (uint32_t)head[at + 2] << 8 |
							 head[at + 3];
				moov_known = memcmp(head + at + 4, "moov", 4) == 0;
				at += s >= 8 ? (long)s : head_len;
			}
			if (moov_known) {
				// The usual order: the header is all here, the frames follow.
				if (!mp4flac_begin(&u, d->f, "flac", head, (size_t)head_len)) {
					ok = unsupported(d);
					break;
				}
				note_written(d, u.written);
				ok = frames_through(d, &u, buf, to_end ? -1 : (long)(size - (uint64_t)hlen));
				ok = ok && u.written > u.header_bytes;
				break;
			}
			if (to_end) {
				ok = unsupported(d); // audio to the end, and no moov before it
				break;
			}
			// The moov comes after: step over the audio to find it.
			mdat_at = box_at + hlen;
			mdat_len = (long)(size - (uint64_t)hlen);
			printf("zvuk: %s: the moov comes after the audio, reading it first\n", d->track_id);
			if (!src_seek(d, box_at + (long)size, buf)) {
				break;
			}
			continue;
		}
		if (to_end || head_len + (long)size > MAX_HEAD) {
			ok = unsupported(d);
			break;
		}
		bool is_moov = memcmp(box + 4, "moov", 4) == 0;
		if (mdat_at >= 0 && !is_moov) {
			// Past the audio, before the moov: nothing wanted.
			if (!src_seek(d, box_at + (long)size, buf)) {
				break;
			}
			continue;
		}
		uint8_t *grown = realloc(head, (size_t)(head_len + (long)size));
		if (!grown) {
			break;
		}
		head = grown;
		memcpy(head + head_len, box, (size_t)hlen);
		if (!src_read_full(d, head + head_len + hlen, (long)size - hlen)) {
			break;
		}
		head_len += (long)size;
		if (is_moov && mdat_at >= 0) {
			if (!mp4flac_begin(&u, d->f, "flac", head, (size_t)head_len)) {
				ok = unsupported(d);
				break;
			}
			note_written(d, u.written);
			// The frames come before the moov that was just read: src_seek()
			// opens a new ranged window back at the mdat and the frames stream
			// through in order.
			ok = src_seek(d, mdat_at, buf) && frames_through(d, &u, buf, mdat_len) && u.written > u.header_bytes;
			break;
		}
	}
	free(head);
	d->samples = zvuk_mp4flac_total_samples(&u);
	return ok;
}

// What the file is decides how it is written: native FLAC and MP3 as they
// come, FLAC in MP4 unwrapped.
static bool transfer(download_t *d) {
	// Before the first write: both entries (the cache's thread and
	// zvukcache_fetch) go through here.
	cardpace_reset(&d->pace);
	uint8_t *buf = malloc(BUF_SIZE);
	if (!buf) {
		return false;
	}
	uint8_t lead[8];
	bool ok = src_read_full(d, lead, sizeof(lead));
	if (ok && memcmp(lead + 4, "ftyp", 4) == 0) {
		ok = unwrap_mp4(d, buf, lead);
	} else if (ok) {
		if (d->stream.got == ZVUK_QUALITY_FLAC && memcmp(lead, "fLaC", 4) != 0) {
			printf("zvuk: %s: the FLAC address sent neither FLAC nor MP4, kept as it came\n", d->track_id);
		}
		ok = copy_raw(d, buf, lead, sizeof(lead));
	}
	free(buf);
	return ok;
}

static void *download_main(void *arg) {
	download_t *d = arg;
	// Counted by zvukcache_start() before this thread existed: see zvukstop.h.
	thread_be_low_priority("zvuk download");
	zvuk_http_set_thread_stream_headers(zvuk_stream_headers());
	streamturn_acquire();
	bool ok = !d->abandon && transfer(d);
	streamturn_release();
	src_close(d);
	if (fclose(d->f) != 0) {
		if (!d->error[0]) {
			write_error(d);
		}
		ok = false;
	}
	ok = ok && !d->abandon;
	if (!ok) {
		remove(d->path);
		fprintf(stderr, "zvuk: download of %s failed: %s\n", d->track_id, d->abandon ? "abandoned" : d->error);
	} else {
		if (d->samples && zvuk_mp4flac_patch_total_samples(d->path, d->samples)) {
			printf("zvuk: %s is %llu samples long\n", d->track_id, (unsigned long long)d->samples);
		}
		printf("zvuk: %s complete (%ld bytes from %ld)\n", d->track_id, d->written, d->src_pos);
		long took_ms = cardpace_elapsed_ms(&d->pace);
		if (took_ms > 0 && d->written > 0) {
			printf("zvuk: %s took %ld s, %ld KB/s (the card is paced to %ld KB/s)\n", d->track_id, took_ms / 1000,
				   d->written / 1024 * 1000 / took_ms, CARDPACE_BYTES_PER_SEC / 1024);
		}
	}
	remove(d->marker);
	growfile_finish(d->path, ok);
	pthread_mutex_lock(&lock);
	d->finished = true;
	d->ok = ok;
	pthread_cond_broadcast(&changed);
	if (current == d) {
		current = NULL;
	}
	pthread_mutex_unlock(&lock);
	free(d);
	zvuk_stop_leave(&threads);
	return NULL;
}

bool zvukcache_fetch(const char *track_id, const zvuk_stream_t *stream, FILE *out,
					 void (*progress)(long written, long total, void *user), void *user, uint64_t *samples, char *err,
					 size_t err_size) {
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
	d->stream = *stream;
	d->f = out;
	d->detached = true;
	d->progress = progress;
	d->progress_user = user;
	zvuk_http_set_thread_stream_headers(zvuk_stream_headers());
	pthread_mutex_lock(&lock);
	detached = d;
	pthread_mutex_unlock(&lock);
	bool ok = transfer(d) && !d->abandon && flush_output(d);
	pthread_mutex_lock(&lock);
	detached = NULL;
	src_close(d);
	pthread_mutex_unlock(&lock);
	if (ok && samples) {
		// The caller's file may be a sink that cannot seek: the length goes
		// in afterwards, by its path (zvukdl.c).
		*samples = d->samples;
	}
	if (!ok && err && err_size) {
		snprintf(err, err_size, "%s", d->abandon ? tr("download_cancelled") : d->error[0] ? d->error
																						  : tr("download_failed"));
	}
	free(d);
	return ok;
}

void zvukcache_fetch_cancel(void) {
	pthread_mutex_lock(&lock);
	if (detached) {
		detached->abandon = true;
		if (detached->st_open) {
			http_stream_wake(&detached->st);
		}
	}
	pthread_mutex_unlock(&lock);
}

static void streamturn_hook(void) { zvukcache_abandon_all(); }

// Whether this module's hook is in the player's abandon table (streamturn.h).
// Registered once, on the first download, and taken back in zvukcache_stop():
// the hook is code in this library and the table is walked by every service
// that is about to download.
static bool abandon_hook_installed;

static void prune(long room);

bool zvukcache_start(const zvuk_track_t *track, const zvuk_stream_t *stream, char *out, size_t size) {
	last_error[0] = '\0';
	if (out && size) {
		out[0] = '\0';
	}
	if (stopping) {
		return false;
	}
	if (!abandon_hook_installed) {
		streamturn_register_abandon(streamturn_hook);
		abandon_hook_installed = true;
	}
	if (!zvukcache_ready()) {
		set_error("%s", tr("download_failed"));
		return false;
	}
	if (zvukcache_find(track->id, out, size)) {
		return true;
	}
	// The same track coming down already (the prefetch got there first).
	pthread_mutex_lock(&lock);
	if (current && !current->finished && strcmp(current->track_id, track->id) == 0) {
		download_t *d = current;
		snprintf(out, size, "%s", d->path);
		while (current == d && d->written < PREBUFFER_BYTES) {
			pthread_cond_wait(&changed, &lock);
		}
		bool ok = current == d || zvukcache_find(track->id, NULL, 0);
		pthread_mutex_unlock(&lock);
		if (!ok) {
			set_error("%s", tr("download_failed"));
			if (out && size) {
				out[0] = '\0';
			}
		}
		return ok;
	}
	// Another one: waited for, never abandoned from here (see yandexcache.c).
	while (current && !current->finished) {
		pthread_cond_wait(&changed, &lock);
	}
	pthread_mutex_unlock(&lock);

	download_t *d = calloc(1, sizeof(*d));
	if (!d) {
		return false;
	}
	snprintf(d->track_id, sizeof(d->track_id), "%s", track->id);
	d->stream = *stream;
	zvukcache_path(track->id, zvukcache_extension(stream->got), d->path, sizeof(d->path));
	snprintf(d->marker, sizeof(d->marker), "%s" MARKER, d->path);
	prune(ZVUKCACHE_PRUNE_HEADROOM);
	FILE *marker = fopen(d->marker, "w");
	if (marker) {
		fclose(marker);
	}
	d->f = fopen(d->path, "wb");
	if (!d->f) {
		int saved_errno = errno;
		remove(d->marker);
		set_error("%s: %s", tr("download_failed"), strerror(saved_errno));
		free(d);
		return false;
	}
	pthread_mutex_lock(&lock);
	current = d;
	pthread_mutex_unlock(&lock);
	growfile_announce(d->path, 0);

	pthread_t th;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&attr, 192 * 1024); // TLS through the reconnects
	snprintf(out, size, "%s", d->path);
	// Counted before it exists and uncounted when it never started. The two
	// callers -- zvukplay's worker and zvukdl's -- are both stopped and waited
	// for before zvukcache_stop(), so nothing can be created after its wait
	// began.
	zvuk_stop_enter(&threads);
	int thread_error = pthread_create(&th, &attr, download_main, d);
	if (thread_error != 0) {
		zvuk_stop_leave(&threads);
		set_error("%s: %s", tr("download_failed"), strerror(thread_error));
		if (out && size) {
			out[0] = '\0';
		}
		pthread_attr_destroy(&attr);
		growfile_finish(d->path, false);
		fclose(d->f);
		remove(d->path);
		remove(d->marker);
		pthread_mutex_lock(&lock);
		current = NULL;
		pthread_cond_broadcast(&changed);
		pthread_mutex_unlock(&lock);
		free(d);
		return false;
	}
	pthread_attr_destroy(&attr);

	pthread_mutex_lock(&lock);
	bool ok;
	for (;;) {
		if (current != d) {
			ok = zvukcache_find(track->id, NULL, 0);
			break;
		}
		if (d->written >= PREBUFFER_BYTES) {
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
// keeping the cache in bounds (the Qobuz policy, as yandexcache.c)
// ---------------------------------------------------------------------------

static pthread_mutex_t keep_lock = PTHREAD_MUTEX_INITIALIZER;
static char protected_paths[ZVUKCACHE_PROTECTED_MAX][512];
static int protected_count;
#define RECENT_MAX 8
static char recent_paths[RECENT_MAX][512];
static int recent_next;

void zvukcache_set_protected(const char *const *paths, int count) {
	pthread_mutex_lock(&keep_lock);
	protected_count = 0;
	for (int i = 0; i < count && protected_count < ZVUKCACHE_PROTECTED_MAX; i++) {
		if (paths[i] && paths[i][0]) {
			snprintf(protected_paths[protected_count++], sizeof(protected_paths[0]), "%s", paths[i]);
		}
	}
	pthread_mutex_unlock(&keep_lock);
}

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
	long atime;
} entry_t;

#define PRUNE_MAX_ENTRIES 512

static int scan(entry_t *out, int max, long *total, bool (*keep)(const char *stem)) {
	*total = 0;
	int count = 0;
	DIR *dir = cache_dir[0] ? opendir(cache_dir) : NULL;
	if (!dir) {
		return 0;
	}
	struct dirent *e;
	while ((e = readdir(dir)) != NULL) {
		if (e->d_name[0] == '.' || strlen(e->d_name) >= sizeof(out[0].name)) {
			continue;
		}
		char path[640];
		// The name is short (checked above): the precision only tells the
		// compiler so.
		snprintf(path, sizeof(path), "%s/%.*s", cache_dir, (int)sizeof(out[0].name), e->d_name);
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
			continue;
		}
		*total += (long)st.st_size;
		// The stem: the name up to its first dot ("123.flac.tags" -> "123").
		char *dot = strchr(path + strlen(cache_dir) + 1, '.');
		if (dot) {
			*dot = '\0';
		}
		if (keep && keep(path)) {
			continue;
		}
		if (out && count < max) {
			snprintf(out[count].name, sizeof(out[count].name), "%.*s", (int)sizeof(out[count].name) - 1, e->d_name);
			out[count].size = (long)st.st_size;
			out[count].atime = (long)st.st_atime;
			count++;
		}
	}
	closedir(dir);
	return count;
}

static void prune(long room) {
	entry_t *entries = malloc(sizeof(*entries) * PRUNE_MAX_ENTRIES);
	if (!entries) {
		return;
	}
	long total;
	int count = scan(entries, PRUNE_MAX_ENTRIES, &total, is_kept_stem);
	for (int i = 0; i < count && total + room > ZVUKCACHE_MAX_BYTES; i++) {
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
			total -= entries[i].size;
			printf("zvukcache: removed %s (%ld KB)\n", entries[i].name, entries[i].size / 1024);
		}
	}
	free(entries);
}

static void clear_files(bool (*keep)(const char *stem)) {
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
	printf("zvukcache: cleared (%d files)\n", removed);
}

void zvukcache_note_played(const char *path) {
	if (!zvukcache_ready() || !path || !path[0]) {
		return;
	}
	pthread_mutex_lock(&keep_lock);
	snprintf(recent_paths[recent_next], sizeof(recent_paths[0]), "%s", path);
	recent_next = (recent_next + 1) % RECENT_MAX;
	pthread_mutex_unlock(&keep_lock);
}

static bool is_growing_stem(const char *stem) { return growfile_prefix_is_growing(stem); }

void zvukcache_clear(void) {
	if (zvukcache_ready()) {
		printf("zvukcache: clearing the cache on request\n");
		clear_files(is_growing_stem);
	}
}

void zvukcache_clear_on_exit(void) {
	if (zvukcache_ready()) {
		printf("zvukcache: shutting down, clearing the cache\n");
		zvukcache_abandon_all();
		clear_files(NULL);
	}
}

// ---------------------------------------------------------------------------
// sidecars
// ---------------------------------------------------------------------------

// No card descriptor is held during HTTP. Re-admission also rejects a
// result from before a USB handoff, a card change or playback cancellation.
static int sidecar_pin(const char *path, unsigned generation) {
	char root[400], dir[400];
	int pin = zvuk_storage_pin_card(root, sizeof(root));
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

void zvukcache_write_tags(const zvuk_track_t *track, const char *path) {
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
		bool ok = fprintf(f, "title=%s\nartist=%s\nalbum=%s\nalbum_id=%s\ntrack=%d\n", track->title, track->artist, track->album,
				track->album_id, track->track_number) > 0;
		if (track->year > 0) {
			ok = ok && fprintf(f, "year=%d\n", track->year) > 0;
		}
		if (fclose(f) != 0) {
			ok = false;
		}
		if (!ok || rename(tmp, tags) != 0) {
			remove(tmp);
		}
	}
	close(pin);
}

void zvukcache_write_cover(const zvuk_track_t *track, const char *path) {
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
		if (http_get_ex(track->cover, zvuk_stream_headers(), false, &body, &len, STREAMCOVER_MAX_BYTES, 15, NULL) &&
			streamcover_valid(body, len)) {
			pin = sidecar_pin(path, generation);
			if (pin >= 0) {
				streamcover_store(jpg, body, len);
				close(pin);
			}
		} else {
			const char *why = http_last_error();
			fprintf(stderr, "zvukcache: cover '%s' not downloaded: %s\n", track->cover,
					why && why[0] ? why : "no reason given");
		}
		free(body);
	}
	pthread_mutex_unlock(&cover_lock);
}

void zvukcache_write_sidecars(const zvuk_track_t *track, const char *path) {
	zvukcache_write_tags(track, path);
	zvukcache_write_cover(track, path);
}

// ---------------------------------------------------------------------------
// stopping
// ---------------------------------------------------------------------------

bool zvukcache_stop(void) {
	// The one hook this module leaves in the player goes first, before anything
	// is waited for: the table is walked by every service that is about to
	// download, and the function it holds is code in this library.
	if (abandon_hook_installed) {
		streamturn_unregister_abandon(streamturn_hook);
		abandon_hook_installed = false;
	}

	// The download next: it is the longest-lived thread here and the only one
	// holding a file open. The abandon flag and the socket wake are what end a
	// transfer -- a recv() on a stalled connection has no other interruption --
	// and they leave the part file and its marker cleaned up by the thread
	// itself.
	pthread_mutex_lock(&lock);
	stopping = true;
	if (current) {
		current->abandon = true;
		if (current->st_open) {
			http_stream_wake(&current->st);
		}
	}
	if (detached) {
		// The caller's own fetch, on zvukdl's worker: it should be gone by now,
		// and marking it costs nothing.
		detached->abandon = true;
		if (detached->st_open) {
			http_stream_wake(&detached->st);
		}
	}
	pthread_mutex_unlock(&lock);

	// A thread that did not come back still owns `current` and the file it has
	// open: the pointers are left for it rather than cleared under it, and
	// `stopping` stays up so no new download starts in what is left of this
	// library's life. The false is what stops the player from unmapping.
	if (!zvuk_stop_wait(&threads, "cache download")) {
		return false;
	}

	pthread_mutex_lock(&lock);
	current = detached = NULL;
	stopping = false;
	pthread_mutex_unlock(&lock);

	// The card, and the two lists of paths on it: init() puts the root back
	// from the host it is given, and a protected path from the previous card
	// would keep a file of that card from being swept.
	cache_dir[0] = '\0';
	addon_cache[0] = '\0'; // the directory was the old card's: init() sets it again
	network_wanted = false;
	pthread_mutex_lock(&keep_lock);
	protected_count = 0;
	recent_next = 0;
	pthread_mutex_unlock(&keep_lock);
	return true;
}

#endif /* SONIX_ZVUK */
