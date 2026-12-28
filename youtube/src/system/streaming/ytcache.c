// Source: adapted for the youtube addon from
// addons/youtubemusic/src/system/streaming/ytmcache.c (trianayulianto/sonix-ap80
// main be54bfd15e356512c387aefed83d00f074f52f0a, GPL-3.0), with the same
// common/cardpace pacing, growfile announce/progress finishing, streamturn
// serialisation and http_stream_wake cancellation. DASH/FLAC reassembly is
// removed: regular YouTube audio is one fragmented MP4 (itag 140) or WebM
// (itag 251) stream, remuxed by mp4adts/webmogg as it arrives.
#include "ytcache.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common/cardpace.h"
#include "src/system/core/utils.h"
#include "src/system/decode/growfile.h"
#include "src/system/library/mp4adts.h"
#include "src/system/library/webmogg.h"
#include "src/system/net/http.h"
#include "src/system/streaming/streamturn.h"
#include "src/system/streaming/ytthreads.h"

// How much output the cache writes before handing a growing Opus file to the
// player. 128 KB is about 16 s of 70 kbps audio (2-3 s on a ~48 KB/s tunnel),
// enough for the audio thread's rebuffer window; the download continues on its
// own thread and the player's Opus decoder follows the growing file.
#define YTCACHE_PREBUFFER_BYTES (128L * 1024L)

#define FETCH_TIMEOUT_SECS 20
#define FETCH_CHUNK 32768
// YouTube audio is fetched as bounded Range GET chunks. googlevideo may
// throttle or cut a long full-range response (measured 2-3 KB/s on a
// 2.7 MB track) while the same URL serves 512 KB ranges at 76 KB/s; starting
// with 256 KB chunks also lets the first chunk satisfy the Opus prebuffer
// without waiting for a long stream. The old full-range path remains behind
// YT_RANGE_FIRST=0 if ever needed.
#define YT_RANGE_FIRST 1
#define YT_RANGE_CHUNK (256L * 1024L)
#define YT_RANGE_TIMEOUT_SECS 30
#define YT_STREAM_GUARD_BYTES (16L * 1024L * 1024L)

static char cache_dir[512];

// ---------------------------------------------------------------------------
// id hashing
// ---------------------------------------------------------------------------

static long fnv31(const char *s) {
	uint32_t h = 2166136261u;
	for (; s && *s; s++) {
		h ^= (uint8_t)*s;
		h *= 16777619u;
	}
	h &= 0x7FFFFFFF;
	return h ? (long)h : 1;
}

long ytcache_id_for(const char *video_id) {
	if (!video_id || !video_id[0]) {
		return 0;
	}
	return fnv31(video_id);
}

// ---------------------------------------------------------------------------
// remembered duration (for the now-playing bar of a growing file)
// ---------------------------------------------------------------------------

#define YTCACHE_DURATIONS 8
static struct {
	long id;
	int secs;
} durations[YTCACHE_DURATIONS];
static int durations_next;
static pthread_mutex_t durations_lock = PTHREAD_MUTEX_INITIALIZER;

static void durations_set(long id, int secs) {
	if (id <= 0 || secs <= 0) {
		return;
	}
	pthread_mutex_lock(&durations_lock);
	for (int i = 0; i < YTCACHE_DURATIONS; i++) {
		if (durations[i].id == id) {
			durations[i].secs = secs;
			pthread_mutex_unlock(&durations_lock);
			return;
		}
	}
	durations[durations_next].id = id;
	durations[durations_next].secs = secs;
	durations_next = (durations_next + 1) % YTCACHE_DURATIONS;
	pthread_mutex_unlock(&durations_lock);
}

int ytcache_duration_secs(const char *path) {
	long id = ytcache_track_id(path);
	if (id <= 0) {
		return 0;
	}
	int secs = 0;
	pthread_mutex_lock(&durations_lock);
	for (int i = 0; i < YTCACHE_DURATIONS; i++) {
		if (durations[i].id == id) {
			secs = durations[i].secs;
			break;
		}
	}
	pthread_mutex_unlock(&durations_lock);
	return secs;
}

static __thread char last_error[192];
static __thread int last_http_status;

const char *ytcache_last_error(void) { return last_error; }
int ytcache_last_http_status(void) { return last_http_status; }

static void set_error(const char *what) { snprintf(last_error, sizeof(last_error), "%s", what ? what : ""); }

// ---------------------------------------------------------------------------
// root and paths
// ---------------------------------------------------------------------------

void ytcache_abandon_all(void);

static bool abandon_registered;

static void register_abandon_once(void) {
	if (!abandon_registered) {
		abandon_registered = true;
		streamturn_register_abandon(ytcache_abandon_all);
	}
}

void ytcache_set_root(const char *addon_dir) {
	register_abandon_once();
	if (!addon_dir || !*addon_dir) {
		cache_dir[0] = '\0';
		return;
	}
	snprintf(cache_dir, sizeof(cache_dir), "%s/%s", addon_dir, YTCACHE_DIR);
}

bool ytcache_ready(void) { return cache_dir[0] != '\0'; }

static const char *extension_for(const char *mime) {
	if (!mime || !*mime) {
		return "aac";
	}
	if (strstr(mime, "opus") || strstr(mime, "webm")) {
		return "opus";
	}
	if (strstr(mime, "mpeg") || strstr(mime, "mp3")) {
		return "mp3";
	}
	if (strstr(mime, "aac") || strstr(mime, "mp4") || strstr(mime, "m4a")) {
		return "aac"; // fragmented MP4 rewritten as ADTS
	}
	return "aac";
}

const char *ytcache_extension(const yt_stream_t *stream) {
	if (!stream) {
		return "aac";
	}
	return extension_for(stream->mime);
}

void ytcache_path(long track_id, const char *mime, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	if (!ytcache_ready()) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "%.400s/%ld.%s", cache_dir, track_id, extension_for(mime));
}

static void path_with_ext(long track_id, const char *ext, char *out, size_t size) {
	snprintf(out, size, "%.400s/%ld.%s", cache_dir, track_id, ext);
}

static void marker_path(const char *path, char *out, size_t size) {
	snprintf(out, size, "%.500s.incompleto", path);
}

static bool have_file(const char *path, char *out, size_t size) {
	char marker[544];
	marker_path(path, marker, sizeof(marker));
	struct stat unused;
	if (stat(marker, &unused) == 0) {
		return false; // interrupted: download it again
	}
	struct stat st;
	if (stat(path, &st) != 0 || st.st_size == 0) {
		return false;
	}
	if (out && size) {
		snprintf(out, size, "%s", path);
	}
	return true;
}

bool ytcache_has(long track_id, const char *mime, char *out, size_t size) {
	char path[512];
	ytcache_path(track_id, mime, path, sizeof(path));
	if (!path[0]) {
		return false;
	}
	return have_file(path, out, size);
}

bool ytcache_find(long track_id, char *out, size_t size) {
	if (!ytcache_ready()) {
		if (out && size) {
			out[0] = '\0';
		}
		return false;
	}
	static const char *const EXTS[] = {"opus", "aac", "m4a"};
	for (size_t i = 0; i < sizeof(EXTS) / sizeof(EXTS[0]); i++) {
		char path[512];
		path_with_ext(track_id, EXTS[i], path, sizeof(path));
		if (have_file(path, out, size)) {
			return true;
		}
	}
	if (out && size) {
		out[0] = '\0';
	}
	return false;
}

static bool ensure_dir(void) {
	if (!ytcache_ready()) {
		return false;
	}
	char path[512];
	snprintf(path, sizeof(path), "%s", cache_dir);
	for (char *p = path + 1; *p; p++) {
		if (*p != '/') {
			continue;
		}
		*p = '\0';
		mkdir(path, 0777);
		*p = '/';
	}
	if (mkdir(path, 0777) != 0 && errno != EEXIST) {
		fprintf(stderr, "ytcache: cannot create %s: %s\n", path, strerror(errno));
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// measuring and pruning
// ---------------------------------------------------------------------------

typedef struct {
	char name[64];
	long size;
	long atime;
} entry_t;

static int scan(entry_t *out, int max, long *total_out) {
	long total = 0;
	int count = 0;
	DIR *d = opendir(cache_dir);
	if (!d) {
		if (total_out) {
			*total_out = 0;
		}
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
		total += st.st_size;

		// The track being written and all its sidecars are protected while its
		// stem is growing in growfile.
		char stem[640];
		snprintf(stem, sizeof(stem), "%.500s/%.63s", cache_dir, e->d_name);
		char *dot = strrchr(stem + strlen(cache_dir) + 1, '.');
		if (dot) {
			*dot = '\0';
		}
		if (growfile_prefix_is_growing(stem)) {
			continue;
		}
		if (out && count < max && strlen(e->d_name) < sizeof(out[0].name)) {
			snprintf(out[count].name, sizeof(out[count].name), "%.63s", e->d_name);
			out[count].size = (long)st.st_size;
			out[count].atime = (long)st.st_atime;
			count++;
		}
	}
	closedir(d);
	if (total_out) {
		*total_out = total;
	}
	return count;
}

long ytcache_bytes(void) {
	if (!ytcache_ready()) {
		return 0;
	}
	long total = 0;
	scan(NULL, 0, &total);
	return total;
}

#define PRUNE_MAX_ENTRIES 512

static void prune(long keep_room_for) {
	entry_t *entries = malloc(sizeof(*entries) * PRUNE_MAX_ENTRIES);
	if (!entries) {
		return;
	}
	long total = 0;
	int count = scan(entries, PRUNE_MAX_ENTRIES, &total);
	if (total + keep_room_for <= YTCACHE_MAX_BYTES) {
		free(entries);
		return;
	}
	for (int i = 0; i < count; i++) {
		int oldest = i;
		for (int k = i + 1; k < count; k++) {
			if (entries[k].atime < entries[oldest].atime) {
				oldest = k;
			}
		}
		entry_t tmp = entries[i];
		entries[i] = entries[oldest];
		entries[oldest] = tmp;
	}
	for (int i = 0; i < count && total + keep_room_for > YTCACHE_MAX_BYTES; i++) {
		char path[640];
		snprintf(path, sizeof(path), "%.500s/%.63s", cache_dir, entries[i].name);
		if (remove(path) == 0) {
			total -= entries[i].size;
			printf("ytcache: removed %s (%ld KB)\n", entries[i].name, entries[i].size / 1024);
		}
	}
	free(entries);
}

static bool is_recent_stem(const char *stem);

static pthread_mutex_t protected_lock = PTHREAD_MUTEX_INITIALIZER;
static char protected_paths[YTCACHE_PROTECTED_MAX][512];
static int protected_count;

void ytcache_set_protected(const char *const *paths, int count) {
	pthread_mutex_lock(&protected_lock);
	protected_count = 0;
	for (int i = 0; i < count && protected_count < YTCACHE_PROTECTED_MAX; i++) {
		if (paths[i] && paths[i][0]) {
			snprintf(protected_paths[protected_count++], sizeof(protected_paths[0]), "%s", paths[i]);
		}
	}
	pthread_mutex_unlock(&protected_lock);
}

static bool is_protected_stem(const char *stem) {
	size_t len = strlen(stem);
	pthread_mutex_lock(&protected_lock);
	bool match = false;
	for (int i = 0; i < protected_count && !match; i++) {
		match = strncmp(protected_paths[i], stem, len) == 0;
	}
	pthread_mutex_unlock(&protected_lock);
	return match;
}

static void clear_files(bool keep_playing) {
	if (!ytcache_ready()) {
		return;
	}
	DIR *d = opendir(cache_dir);
	if (!d) {
		return;
	}
	int removed = 0;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.') {
			continue;
		}
		char path[640];
		if ((size_t)snprintf(path, sizeof(path), "%s/%s", cache_dir, e->d_name) >= sizeof(path)) {
			continue;
		}
		if (keep_playing) {
			char stem[640];
			snprintf(stem, sizeof(stem), "%.500s/%.63s", cache_dir, e->d_name);
			char *dot = strrchr(stem + strlen(cache_dir) + 1, '.');
			if (dot) {
				*dot = '\0';
			}
			if (growfile_prefix_is_growing(stem) || is_protected_stem(stem) || is_recent_stem(stem)) {
				continue;
			}
		}
		if (remove(path) == 0) {
			removed++;
		}
	}
	closedir(d);
	printf("ytcache: cleared (%d files)\n", removed);
}

void ytcache_clear(void) { clear_files(false); }

#define RECENT_MAX 8
static pthread_mutex_t recent_lock = PTHREAD_MUTEX_INITIALIZER;
static char recent_paths[RECENT_MAX][512];
static int recent_next;

static bool is_recent_stem(const char *stem) {
	size_t len = strlen(stem);
	pthread_mutex_lock(&recent_lock);
	bool match = false;
	for (int i = 0; i < RECENT_MAX && !match; i++) {
		match = recent_paths[i][0] && strncmp(recent_paths[i], stem, len) == 0;
	}
	pthread_mutex_unlock(&recent_lock);
	return match;
}

void ytcache_note_played(const char *path) {
	if (!ytcache_ready()) {
		return;
	}
	if (path && path[0]) {
		pthread_mutex_lock(&recent_lock);
		snprintf(recent_paths[recent_next], sizeof(recent_paths[0]), "%s", path);
		recent_next = (recent_next + 1) % RECENT_MAX;
		pthread_mutex_unlock(&recent_lock);
	}
}

void ytcache_clear_on_exit(void) {
	if (!ytcache_ready()) {
		return;
	}
	printf("ytcache: shutting down, clearing the cache\n");
	clear_files(false);
}

// ---------------------------------------------------------------------------
// sidecars
// ---------------------------------------------------------------------------

const char *ytcache_dir(void) { return cache_dir[0] ? cache_dir : NULL; }

bool ytcache_owns(const char *path) {
	return path && cache_dir[0] && strncmp(path, cache_dir, strlen(cache_dir)) == 0;
}

long ytcache_track_id(const char *path) {
	if (!ytcache_owns(path)) {
		return 0;
	}
	const char *name = strrchr(path, '/');
	name = name ? name + 1 : path;
	if (*name < '0' || *name > '9') {
		return 0;
	}
	char *end = NULL;
	long id = strtol(name, &end, 10);
	if (!end || *end != '.' || id <= 0) {
		return 0;
	}
	const char *ext = end + 1;
	if (strchr(ext, '.') != NULL) {
		return 0;
	}
	if (strcmp(ext, "aac") != 0 && strcmp(ext, "opus") != 0 && strcmp(ext, "m4a") != 0 &&
		strcmp(ext, "mp3") != 0) {
		return 0;
	}
	return id;
}

void ytcache_drop_page_cache(void) {
#ifdef HOST_BUILD
	return; // never touch the host's page cache from the simulator build
#else
	FILE *f = fopen("/proc/sys/vm/drop_caches", "w");
	if (!f) {
		fprintf(stderr, "ytcache: drop_caches unavailable\n");
		return;
	}
	bool ok = fputs("1\n", f) >= 0;
	if (fclose(f) != 0) {
		ok = false;
	}
	if (ok) {
		fprintf(stderr, "ytcache: page cache dropped\n");
	} else {
		fprintf(stderr, "ytcache: drop_caches failed\n");
	}
#endif
}

void ytcache_write_sidecars(long track_id, const char *mime, const char *title, const char *artist,
							const char *album, int track_number, const char *cover_url, int duration_secs) {
	if (!ytcache_ready()) {
		return;
	}
	char path[512];
	if (!ytcache_find(track_id, path, sizeof(path))) {
		ytcache_path(track_id, mime, path, sizeof(path));
	}
	if (!path[0]) {
		return;
	}

	char tags[544];
	snprintf(tags, sizeof(tags), "%.500s.tags", path);
	char tags_tmp[560];
	snprintf(tags_tmp, sizeof(tags_tmp), "%s.tmp", tags);
	FILE *f = fopen(tags_tmp, "w");
	if (f) {
		fprintf(f, "title=%s\n", title ? title : "");
		fprintf(f, "artist=%s\n", artist ? artist : "");
		fprintf(f, "album=%s\n", album ? album : "");
		fprintf(f, "track=%d\n", track_number);
		if (duration_secs > 0) {
			fprintf(f, "duration=%d\n", duration_secs);
		}
		fclose(f);
		if (rename(tags_tmp, tags) != 0) {
			remove(tags_tmp);
		}
	}
	if (!cover_url || !*cover_url) {
		return;
	}
	char cover[544];
	const char *dot = strrchr(path, '.');
	snprintf(cover, sizeof(cover), "%.*s.jpg", dot ? (int)(dot - path) : (int)strlen(path), path);
	struct stat st;
	if (stat(cover, &st) == 0 && st.st_size > 0) {
		return;
	}
	char *body = NULL;
	size_t len = 0;
	if (!http_get(cover_url, &body, &len, 2 * 1024 * 1024, FETCH_TIMEOUT_SECS) || !body || len < 4) {
		const char *why = http_last_error();
		fprintf(stderr, "ytcache: cover '%s' not downloaded: %s\n", cover_url,
				why && why[0] ? why : "no reason given");
		free(body);
		return;
	}
	char tmp[560];
	snprintf(tmp, sizeof(tmp), "%s.tmp", cover);
	FILE *img = fopen(tmp, "wb");
	bool ok = img && fwrite(body, 1, len, img) == len;
	if (img && fclose(img) != 0) {
		ok = false;
	}
	if (!ok || rename(tmp, cover) != 0) {
		remove(tmp);
	}
	free(body);
}

// ---------------------------------------------------------------------------
// downloading
// ---------------------------------------------------------------------------

typedef struct {
	long track_id;
	char path[512];
	char marker[544];
	FILE *f;
	long done;	// output bytes on the card
	long total; // expected input bytes (Content-Length), 0 when unknown
	unsigned generation;

	yt_stream_t stream;

	// 0 = fMP4 -> ADTS AAC, 1 = WebM -> Ogg Opus, 2 = raw .m4a fallback
	int file_mode;
	mp4adts_stream_t *adts;
	webmogg_stream_t *webm;
	long input_done;
	long input_total;
	http_stream_t http;
	bool http_open;
	bool chunked; // full-range stream GET was refused; using bounded Range GETs
	cardpace_t pace;
} download_t;

static unsigned generation = 1;
static pthread_mutex_t gen_lock = PTHREAD_MUTEX_INITIALIZER;
static void (*slow_start_cb)(int seconds);

void ytcache_set_slow_start_cb(void (*cb)(int seconds)) { slow_start_cb = cb; }
void ytcache_wait_idle(void) { streamturn_wait_idle(); }

static pthread_mutex_t active_lock = PTHREAD_MUTEX_INITIALIZER;
static http_stream_t *active_stream;
static long active_track_id;
static char active_path[512];
static bool stopping;
static yt_threads_t downloaders = YT_THREADS_INIT;

long ytcache_downloading_id(void) {
	pthread_mutex_lock(&active_lock);
	long id = active_track_id;
	pthread_mutex_unlock(&active_lock);
	return id;
}

bool ytcache_downloading_path(char *out, size_t size) {
	if (!out || size == 0) {
		return false;
	}
	pthread_mutex_lock(&active_lock);
	bool have = active_path[0] != '\0';
	if (have) {
		snprintf(out, size, "%s", active_path);
	}
	pthread_mutex_unlock(&active_lock);
	return have;
}

static volatile bool network_wanted;

void ytcache_set_network_wanted(bool wanted) { network_wanted = wanted; }
bool ytcache_network_wanted(void) { return network_wanted; }

void ytcache_abandon_all(void) {
	pthread_mutex_lock(&gen_lock);
	generation++;
	pthread_mutex_unlock(&gen_lock);
	pthread_mutex_lock(&active_lock);
	if (active_stream) {
		http_stream_wake(active_stream);
	}
	pthread_mutex_unlock(&active_lock);
}

static unsigned current_generation(void) {
	pthread_mutex_lock(&gen_lock);
	unsigned value = generation;
	pthread_mutex_unlock(&gen_lock);
	return value;
}

static void download_end(download_t *d, bool ok) {
	pthread_mutex_lock(&active_lock);
	if (active_stream == &d->http) {
		active_stream = NULL;
	}
	if (active_track_id == d->track_id) {
		active_track_id = 0;
		active_path[0] = '\0';
	}
	pthread_mutex_unlock(&active_lock);

	if (d->webm) {
		webmogg_result_t wr = webmogg_stream_end(d->webm);
		d->webm = NULL;
		if (ok && wr != WEBMOGG_OK) {
			ok = false;
		}
	}
	if (d->adts) {
		mp4adts_stream_end(d->adts);
		d->adts = NULL;
	}
	if (d->f) {
		if (fclose(d->f) != 0) {
			ok = false;
		}
		d->f = NULL;
	}
	if (d->http_open) {
		http_stream_close(&d->http);
		d->http_open = false;
	}
	if (ok && d->input_total > 0 && d->input_done != d->input_total) {
		fprintf(stderr, "ytcache: %ld cut short at %ld of %ld input bytes\n", d->track_id, d->input_done,
				d->input_total);
		ok = false;
	}
	if (ok && d->done == 0) {
		ok = false;
	}
	if (d->path[0]) {
		growfile_finish(d->path, ok);
	}
	if (ok) {
		remove(d->marker);
		long took_ms = cardpace_elapsed_ms(&d->pace);
		if (took_ms > 0 && d->done > 0) {
			printf("ytcache: %ld took %ld s, %ld KB/s (the card is paced to %ld KB/s)\n", d->track_id,
				   took_ms / 1000, d->done / 1024 * 1000 / took_ms, CARDPACE_BYTES_PER_SEC / 1024);
		}
		printf("ytcache: %ld complete (%ld KB)\n", d->track_id, d->done / 1024);
	} else {
		printf("ytcache: %ld not completed\n", d->track_id);
	}
	streamturn_release();
	free(d);
}


static bool open_stream(download_t *d) {
	// Regular YouTube's googlevideo endpoint answers an un-ranged GET with 403
	// (measured December 2026); an explicit closed Range covering the whole
	// announced content length returns 206 with the full file. Open-ended
	// "bytes=0-" is refused too, so the end offset is required.
	long total = d->stream.content_length;
	if (total <= 0) {
		set_error("YouTube did not return a stream length");
		return false;
	}
	char headers[384];
	snprintf(headers, sizeof(headers), "%s%s%sRange: bytes=0-%ld\r\n", d->stream.user_agent[0] ? "User-Agent: " : "",
			 d->stream.user_agent, d->stream.user_agent[0] ? "\r\n" : "", total - 1);
	http_stream_opts_t opts = {.timeout_secs = FETCH_TIMEOUT_SECS * 2, .extra_headers = headers};
	if (!http_stream_open(&d->http, d->stream.url, &opts)) {
		const char *why = http_last_error();
		fprintf(stderr, "ytcache: %ld stream open failed%s%s\n", d->track_id, why && why[0] ? ": " : "",
				why && why[0] ? why : " (HTTP refusal; no status from stream_open)");
		// http_stream_open() reports no status for a 403 refusal: an empty
		// http_last_error() after a connect/TLS success is a refusal from
		// googlevideo, typically YouTube's bot check, an expired URL or a
		// range-length refusal. start_file() falls back to bounded Range GETs
		// which expose the actual HTTP status.
		set_error(why && why[0] ? why : "YouTube refused playback (bot check)");
		return false;
	}
	d->http_open = true;
	if (d->http.content_length > 0) {
		d->input_total = d->http.content_length;
	}
	pthread_mutex_lock(&active_lock);
	active_stream = &d->http;
	pthread_mutex_unlock(&active_lock);
	return true;
}

static bool fallback_to_raw_file(download_t *d, const char *piece, size_t piece_len) {
	if (d->input_done != 0) {
		set_error("This audio format is not supported");
		return false;
	}
	if (d->adts) {
		mp4adts_stream_end(d->adts);
		d->adts = NULL;
	}
	char old_path[512], old_marker[544];
	snprintf(old_path, sizeof(old_path), "%s", d->path);
	snprintf(old_marker, sizeof(old_marker), "%s", d->marker);
	if (d->f) {
		fclose(d->f);
		d->f = NULL;
	}
	remove(old_path);
	remove(old_marker);
	growfile_finish(old_path, false);

	d->file_mode = 2;
	path_with_ext(d->track_id, "m4a", d->path, sizeof(d->path));
	marker_path(d->path, d->marker, sizeof(d->marker));
	FILE *marker = fopen(d->marker, "wb");
	if (marker) {
		fclose(marker);
	}
	d->f = fopen(d->path, "wb");
	if (!d->f) {
		set_error(errno == ENOSPC ? "The card is full" : "Cannot write to the card");
		return false;
	}
	pthread_mutex_lock(&active_lock);
	snprintf(active_path, sizeof(active_path), "%s", d->path);
	pthread_mutex_unlock(&active_lock);
	if (fwrite(piece, 1, piece_len, d->f) != piece_len) {
		set_error(errno == ENOSPC ? "The card is full" : "Cannot write to the card");
		return false;
	}
	return true;
}

// Feeds one received piece to the active remuxer or raw file and updates the
// growfile/pacing bookkeeping shared by the stream path and the ranged-GET
// fallback path.
static bool process_piece(download_t *d, const char *piece, size_t n) {
	if (d->file_mode == 0) {
		mp4adts_result_t r = mp4adts_stream_feed(d->adts, (const uint8_t *)piece, n);
		if (r == MP4ADTS_NOT_FRAGMENTED) {
			if (!fallback_to_raw_file(d, piece, n)) {
				return false;
			}
		} else if (r != MP4ADTS_OK) {
			set_error(r == MP4ADTS_WRITE_FAILED ? "Cannot write to the card" : "This audio format is not supported");
			return false;
		}
	} else if (d->file_mode == 1) {
		webmogg_result_t r = webmogg_stream_feed(d->webm, (const uint8_t *)piece, n);
		if (r != WEBMOGG_OK) {
			set_error(r == WEBMOGG_WRITE_FAILED ? "Cannot write to the card" : "This audio format is not supported");
			return false;
		}
	} else {
		if (fwrite(piece, 1, n, d->f) != n) {
			fprintf(stderr, "ytcache: write failed (card full?)\n");
			set_error(errno == ENOSPC ? "The card is full" : "Cannot write to the card");
			return false;
		}
	}
	d->input_done += (long)n;
	fflush(d->f);
	d->done = ftell(d->f);
	growfile_progress(d->path, d->done);
	cardpace_note(&d->pace, d->done);
	if (d->done == 0 && d->input_done > YT_STREAM_GUARD_BYTES) {
		fprintf(stderr, "ytcache: %ld took %ld KB with no audio produced\n", d->track_id, d->input_done / 1024);
		set_error("This audio format is not supported");
		return false;
	}
	return true;
}

static bool pump_chunked(download_t *d, long until, bool *finished);
static bool range_probe_tail(download_t *d);

static bool pump_file(download_t *d, long until, bool *finished) {
	*finished = false;
	if (d->input_total <= 0) {
		set_error("YouTube did not return a stream length");
		return false;
	}
	char piece[FETCH_CHUNK];
	for (;;) {
		if (until != 0 && d->done >= until) {
			return true;
		}
		if (d->input_done >= d->input_total) {
			*finished = true;
			return true;
		}
		if (current_generation() != d->generation) {
			set_error("Download cancelled");
			return false;
		}
		long left = d->input_total - d->input_done;
		int want = left < (long)sizeof(piece) ? (int)left : (int)sizeof(piece);
		int n = http_stream_read(&d->http, piece, want);
		if (n < 0) {
			set_error(current_generation() != d->generation ? "Download cancelled" : "Download interrupted");
			return false;
		}
		if (n == 0) {
			if (d->input_done >= d->input_total) {
				*finished = true;
				return true;
			}
			fprintf(stderr, "ytcache: %ld stream cut short at %ld of %ld bytes; trying ranged GETs\n", d->track_id,
					d->input_done, d->input_total);
			// googlevideo may close a long full-range GET early. Close the
			// stream and continue from the same offset in bounded Range GETs
			// (the tail probe says whether this URL accepts ranges at all).
			if (current_generation() == d->generation && d->input_total - d->input_done > 0) {
				pthread_mutex_lock(&active_lock);
				if (active_stream == &d->http) {
					active_stream = NULL;
				}
				pthread_mutex_unlock(&active_lock);
				if (d->http_open) {
					http_stream_close(&d->http);
					d->http_open = false;
				}
				if (range_probe_tail(d)) {
					d->chunked = true;
					set_error("");
					return pump_chunked(d, until, finished);
				}
				return false;
			}
			set_error(current_generation() != d->generation ? "Download cancelled" : "Download interrupted");
			return false;
		}
		if (!process_piece(d, piece, (size_t)n)) {
			return false;
		}
	}
}

// One-byte tail probe used when the single full-range stream GET was refused:
// it tells whether this URL allows ranged GETs at all (some googlevideo URLs
// accept only small ranges / the first bytes, others serve every range). The
// real HTTP status is logged and propagated for the page's next-client retry.
static bool range_probe_tail(download_t *d) {
	long last = d->input_total - 1;
	if (last < 0) {
		return false;
	}
	char headers[400];
	snprintf(headers, sizeof(headers), "Range: bytes=%ld-%ld\r\n%s%s%s", last, last,
			 d->stream.user_agent[0] ? "User-Agent: " : "", d->stream.user_agent,
			 d->stream.user_agent[0] ? "\r\n" : "");
	http_req_t req = {0};
	req.method = "GET";
	req.extra_headers = headers;
	req.want_error_body = true;
	req.allow_empty_body = true;
	char *body = NULL;
	size_t len = 0;
	int status = 0;
	bool ok = http_request(d->stream.url, &req, &body, &len, 1024, YT_RANGE_TIMEOUT_SECS, &status);
	if (!ok && status == 0) {
		const char *why = http_last_error();
		fprintf(stderr, "ytcache: %ld tail-range probe failed: %s\n", d->track_id,
				why && why[0] ? why : "network error");
		set_error(why && why[0] ? why : "Download interrupted");
		free(body);
		return false;
	}
	if (status == 403 || status == 429) {
		fprintf(stderr, "ytcache: %ld tail-range probe -> HTTP %d (range refused for this URL)\n", d->track_id,
				status);
		last_http_status = status;
		set_error("YouTube refused playback (bot check)");
		free(body);
		return false;
	}
	if (status != 206) {
		fprintf(stderr, "ytcache: %ld tail-range probe -> HTTP %d\n", d->track_id, status);
		last_http_status = status;
		char msg[160];
		snprintf(msg, sizeof(msg), "YouTube answered with HTTP %d", status);
		set_error(msg);
		free(body);
		return false;
	}
	if (!body || len == 0) {
		fprintf(stderr, "ytcache: %ld tail-range probe -> HTTP %d with empty body\n", d->track_id, status);
		last_http_status = status;
		set_error("YouTube returned an empty audio range");
		free(body);
		return false;
	}
	free(body);
	fprintf(stderr, "ytcache: %ld tail-range probe -> HTTP 206; using %ld KB Range GETs\n", d->track_id,
			YT_RANGE_CHUNK / 1024);
	return true;
}

// Bounded Range GET: asks for YT_RANGE_CHUNK bytes at a time with an explicit
// closed Range, using http_request() so the real HTTP status and any short
// error body are visible. This is the normal download path now (googlevideo
// throttles long full-range responses); each chunk is freed before the next.
static bool pump_chunked(download_t *d, long until, bool *finished) {
	*finished = false;
	if (d->input_total <= 0) {
		set_error("YouTube did not return a stream length");
		return false;
	}
	while (d->input_done < d->input_total) {
		if (until != 0 && d->done >= until) {
			return true;
		}
		if (current_generation() != d->generation) {
			set_error("Download cancelled");
			return false;
		}
		long start = d->input_done;
		long end = start + YT_RANGE_CHUNK - 1;
		if (end >= d->input_total) {
			end = d->input_total - 1;
		}
		long want = end - start + 1;
		char headers[400];
		snprintf(headers, sizeof(headers), "Range: bytes=%ld-%ld\r\n%s%s%s", start, end,
				 d->stream.user_agent[0] ? "User-Agent: " : "", d->stream.user_agent,
				 d->stream.user_agent[0] ? "\r\n" : "");
		http_req_t req = {0};
		req.method = "GET";
		req.extra_headers = headers;
		req.want_error_body = true;
		req.allow_empty_body = true;
		char *body = NULL;
		size_t len = 0;
		int status = 0;
		bool ok = http_request(d->stream.url, &req, &body, &len, (size_t)(want + 1024), YT_RANGE_TIMEOUT_SECS, &status);
		if (!ok && status == 0) {
			const char *why = http_last_error();
			fprintf(stderr, "ytcache: %ld ranged GET %ld-%ld failed: %s\n", d->track_id, start, end,
					why && why[0] ? why : "network error");
			set_error(why && why[0] ? why : "Download interrupted");
			free(body);
			return false;
		}
		if (status == 403 || status == 429) {
			char snippet[121] = "";
			if (body && len > 0) {
				size_t cp = len < sizeof(snippet) - 1 ? len : sizeof(snippet) - 1;
				for (size_t i = 0; i < cp; i++) {
					unsigned char ch = (unsigned char)body[i];
					snippet[i] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : ' ';
				}
				snippet[cp] = '\0';
			}
			fprintf(stderr, "ytcache: %ld ranged GET %ld-%ld -> HTTP %d, body=%s%s%s\n", d->track_id, start, end,
					status, snippet[0] ? "\"" : "", snippet[0] ? snippet : "(empty)", snippet[0] ? "\"" : "");
			last_http_status = status;
			set_error("YouTube refused playback (bot check)");
			free(body);
			return false;
		}
		if (status != 206) {
			char snippet[121] = "";
			if (body && len > 0) {
				size_t cp = len < sizeof(snippet) - 1 ? len : sizeof(snippet) - 1;
				for (size_t i = 0; i < cp; i++) {
					unsigned char ch = (unsigned char)body[i];
					snippet[i] = (ch >= 0x20 && ch < 0x7f) ? (char)ch : ' ';
				}
				snippet[cp] = '\0';
			}
			fprintf(stderr, "ytcache: %ld ranged GET %ld-%ld -> HTTP %d, body=%.120s\n", d->track_id, start, end,
					status, snippet[0] ? snippet : "(empty)");
			last_http_status = status;
			char msg[160];
			snprintf(msg, sizeof(msg), "YouTube answered with HTTP %d", status);
			set_error(msg);
			free(body);
			return false;
		}
		if (!body || len == 0) {
			fprintf(stderr, "ytcache: %ld ranged GET %ld-%ld -> HTTP %d with empty body\n", d->track_id, start, end,
					status);
			last_http_status = status;
			set_error("YouTube returned an empty audio range");
			free(body);
			return false;
		}
		if ((long)len > want) {
			len = (size_t)want;
		}
		if (!process_piece(d, body, len)) {
			free(body);
			return false;
		}
		free(body);
	}
	*finished = true;
	return true;
}

static bool pump_any(download_t *d, long until, bool *finished) {
	if (d->chunked) {
		return pump_chunked(d, until, finished);
	}
	return pump_file(d, until, finished);
}

static void *download_thread(void *arg) {
	thread_be_background("yt download");
	download_t *d = arg;
	bool finished = false;
	bool ok = pump_any(d, 0, &finished);
	download_end(d, ok && finished);
	yt_threads_done(&downloaders);
	return NULL;
}

static bool open_output(download_t *d) {
	FILE *marker = fopen(d->marker, "wb");
	if (marker) {
		fclose(marker);
	}
	d->f = fopen(d->path, "wb");
	if (!d->f) {
		fprintf(stderr, "ytcache: %s does not open for writing: %s\n", d->path, strerror(errno));
		set_error(errno == ENOSPC ? "The card is full" : "Cannot write to the card");
		return false;
	}
	pthread_mutex_lock(&active_lock);
	snprintf(active_path, sizeof(active_path), "%s", d->path);
	pthread_mutex_unlock(&active_lock);
	return true;
}

static void write_sidecar_duration(const char *path, int duration_secs) {
	if (!path || !path[0] || duration_secs <= 0) {
		return;
	}
	char tags[544];
	if ((size_t)snprintf(tags, sizeof(tags), "%.500s.tags", path) >= sizeof(tags)) {
		return;
	}
	char tags_tmp[560];
	snprintf(tags_tmp, sizeof(tags_tmp), "%s.tmp", tags);
	FILE *f = fopen(tags_tmp, "w");
	if (!f) {
		return;
	}
	bool ok = fprintf(f, "duration=%d\n", duration_secs) > 0;
	if (fclose(f) != 0) {
		ok = false;
	}
	if (ok) {
		if (rename(tags_tmp, tags) != 0) {
			remove(tags_tmp);
		}
	} else {
		remove(tags_tmp);
	}
}

static bool start_file(download_t *d, bool *consumed, char *out, size_t size) {
	long total = d->stream.content_length;
	if (total <= 0 || total > YTCACHE_FILE_LIMIT) {
		set_error(total > YTCACHE_FILE_LIMIT ? "This video is too long for the audio cache" : "YouTube did not return a stream length");
		return false;
	}
	d->input_total = total;
	d->input_done = 0;
	d->done = 0;
	d->file_mode = strstr(d->stream.mime, "opus") != NULL ? 1 : 0;

	prune(total + total / 8);
	if (!open_output(d)) {
		return false;
	}
	cardpace_reset(&d->pace);
	growfile_announce(d->path, total);

	if (d->file_mode == 1) {
		d->webm = webmogg_stream_begin(d->f);
		if (!d->webm) {
			set_error("Out of memory");
			download_end(d, false);
			*consumed = true;
			out[0] = '\0';
			return false;
		}
	} else {
		d->adts = mp4adts_stream_begin(d->f);
		if (!d->adts) {
			set_error("Out of memory");
			download_end(d, false);
			*consumed = true;
			out[0] = '\0';
			return false;
		}
	}
	if (YT_RANGE_FIRST) {
		d->chunked = true;
	} else if (!open_stream(d)) {
		if (http_last_error() == NULL) {
			// The stream GET was refused at the HTTP layer without a detail
			// (typically 403 for a single full-range request). Probe the tail
			// byte to see whether bounded ranged GETs can fetch this URL; if
			// not, report the real status so the page tries another player
			// client. If yes, continue in bounded Range GET mode.
			fprintf(stderr, "ytcache: %ld full-range stream refused; probing ranged GETs\n", d->track_id);
			set_error("");
			if (range_probe_tail(d)) {
				d->chunked = true;
			}
		}
		if (!d->chunked) {
			download_end(d, false);
			*consumed = true;
			out[0] = '\0';
			return false;
		}
	}
	// Ogg Opus plays while the file grows (the player's Opus decoder reads
	// through growfile, like FLAC/MP3): hand the path back once a small
	// prebuffer is written and let the download thread continue. AAC has no
	// growfile reader in the player, so it still waits for the whole file.
	if (d->file_mode == 1) {
		bool finished = false;
		if (!pump_any(d, YTCACHE_PREBUFFER_BYTES, &finished)) {
			if (current_generation() != d->generation) {
				set_error("Download cancelled");
			}
			download_end(d, false);
			*consumed = true;
			out[0] = '\0';
			return false;
		}
		snprintf(out, size, "%.500s", d->path);
		if (finished) {
			download_end(d, true);
			*consumed = true;
			return true;
		}
		*consumed = false;
		return true;
	}
	bool finished = false;
	if (!pump_any(d, 0, &finished) || !finished) {
		if (current_generation() != d->generation) {
			set_error("Download cancelled");
		}
		download_end(d, false);
		*consumed = true;
		out[0] = '\0';
		return false;
	}
	snprintf(out, size, "%.500s", d->path);
	download_end(d, true);
	*consumed = true;
	return true;
}

bool ytcache_start(long track_id, const yt_stream_t *stream, int duration_secs, char *out, size_t size) {
	if (!out || size == 0) {
		return false;
	}
	out[0] = '\0';
	set_error("");
	last_http_status = 0;
	if (stopping) {
		set_error("Download cancelled");
		return false;
	}
	if (!ytcache_ready()) {
		fprintf(stderr, "ytcache: no card to write to\n");
		set_error("No card to download onto");
		return false;
	}
	if (!stream || !stream->url[0]) {
		set_error("YouTube did not return a playable stream");
		return false;
	}
	durations_set(track_id, duration_secs);

	const char *ext = ytcache_extension(stream);
	char path[512];
	path_with_ext(track_id, ext, path, sizeof(path));
	if (have_file(path, out, size)) {
		return true;
	}
	if (!ensure_dir()) {
		set_error("Cannot create the cache folder");
		return false;
	}
	if (strcmp(ext, "opus") == 0 && growfile_is_growing(path)) {
		snprintf(out, size, "%.500s", path);
		return true;
	}
	write_sidecar_duration(path, duration_secs);

	download_t *d = calloc(1, sizeof(*d));
	if (!d) {
		set_error("Out of memory");
		return false;
	}
	d->track_id = track_id;
	d->stream = *stream;
	snprintf(d->path, sizeof(d->path), "%s", path);
	marker_path(d->path, d->marker, sizeof(d->marker));

	streamturn_acquire();
	d->generation = current_generation();
	pthread_mutex_lock(&active_lock);
	active_track_id = track_id;
	pthread_mutex_unlock(&active_lock);

	bool consumed = false;
	bool started = start_file(d, &consumed, out, size);
	if (consumed) {
		return started;
	}
	if (!started) {
		if (d->http_open) {
			http_stream_close(&d->http);
		}
		pthread_mutex_lock(&active_lock);
		if (active_stream == &d->http) {
			active_stream = NULL;
		}
		if (active_track_id == track_id) {
			active_track_id = 0;
		}
		pthread_mutex_unlock(&active_lock);
		streamturn_release();
		free(d);
		return false;
	}
	long started_done = d->done;
	pthread_t thread;
	yt_threads_add(&downloaders);
	if (pthread_create(&thread, NULL, download_thread, d) != 0) {
		yt_threads_done(&downloaders);
		set_error("Cannot start the download");
		download_end(d, false);
		out[0] = '\0';
		return false;
	}
	pthread_detach(thread);
	printf("ytcache: %ld starts at %ld KB\n", track_id, started_done / 1024);
	return true;
}

bool ytcache_stop(void) {
	stopping = true;
	ytcache_abandon_all();
	int left = yt_threads_wait(&downloaders, YT_STOP_WAIT_MS);
	if (left > 0) {
		fprintf(stderr, "ytcache: %d download thread%s still running at stop\n", left, left == 1 ? "" : "s");
	}
	streamturn_unregister_abandon(ytcache_abandon_all);
	abandon_registered = false;
	slow_start_cb = NULL;
	pthread_mutex_lock(&active_lock);
	active_stream = NULL;
	active_track_id = 0;
	active_path[0] = '\0';
	pthread_mutex_unlock(&active_lock);
	pthread_mutex_lock(&protected_lock);
	protected_count = 0;
	pthread_mutex_unlock(&protected_lock);
	pthread_mutex_lock(&recent_lock);
	memset(recent_paths, 0, sizeof(recent_paths));
	recent_next = 0;
	pthread_mutex_unlock(&recent_lock);
	if (left == 0) {
		stopping = false;
	}
	return left == 0;
}
