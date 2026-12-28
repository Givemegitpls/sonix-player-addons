// Source: siesta5787/sonix-player, branch main, commit c79aeec65f; adapted for subsonic addon: subsonic_track_t / current API, cardpace.h pacing, addon sd_root, no tr()/config, stoppable counted worker and streamturn yield hook.
#include "subsonicdl.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "common/cardpace.h"

#include "src/system/core/utils.h"
#include "src/system/device/system.h"
#include "src/system/net/http.h"
#include "src/system/streaming/podcastdl.h"
#include "src/system/streaming/streamturn.h"

#include "subsonicstop.h"

#define DL_TIMEOUT_SECS 20
#define DL_CHUNK 32768
#define DL_NAME_MAX 150
#define DL_PATH_MAX 1024

// Bounds. A collection is resolved in pages of this many songs; the queue holds
// at most this many tracks per run, which is a few hundred albums.
#define RESOLVE_PAGE 500
#define QUEUE_MAX 4000
#define COLLECTIONS_MAX 32

// A track that fails is tried again straight away, up to this many times in
// all, then given up on.
#define TRIES_MAX 3

// After giving the network to playback, how long to leave it before asking for
// it again -- long enough for playback's own request to take the turn.
#define YIELD_PAUSE_SECS 3

typedef struct {
	subsonicdl_kind_t kind;
	char id[SUBSONIC_ID_MAX];
	char title[SUBSONIC_TITLE_MAX];
} collection_t;

typedef struct {
	subsonic_track_t track;
	int tries;
} item_t;

static pthread_mutex_t root_lock = PTHREAD_MUTEX_INITIALIZER;
static char root_base[512];

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static bool thread_started;
static subsonic_stop_t threads = SUBSONIC_STOP_INIT;
static volatile bool stopping;
static bool abandon_hook_installed;

// Guarded by `lock`.
static collection_t collections[COLLECTIONS_MAX];
static int collection_count;
static item_t *items;
static int items_cap;   // allocated slots, grown from a small start
static int item_count; // queued in this run
static int item_next;  // the one downloading now, or the next to
static int count_done, count_skipped, count_failed;
static int resolving;
static bool run_active;		// something was asked for since the last finish
static bool run_cancelled;	// and it ended in a cancel
static unsigned cancel_gen; // bumped by every cancel: a resolve that straddles one is dropped
static bool downloading;
static long long bytes_done, bytes_total;
static char current_title[SUBSONIC_TITLE_MAX];
static http_stream_t *active_stream; // NULL outside the body loop
static subsonicdl_finished_cb finished_cb;

// Set from other threads, read by the download thread.
static volatile bool cancel_current;
static volatile bool yield_current;

// ---------------------------------------------------------------------------
// paths
// ---------------------------------------------------------------------------

void subsonicdl_set_root(const char *sd_root) {
	pthread_mutex_lock(&root_lock);
	snprintf(root_base, sizeof(root_base), "%s", sd_root ? sd_root : "");
	pthread_mutex_unlock(&root_lock);
}

// Into the caller's buffer: the download thread and the interface both ask.
static bool root_path(char *out, size_t size) {
	char base[512];
	pthread_mutex_lock(&root_lock);
	snprintf(base, sizeof(base), "%s", root_base);
	pthread_mutex_unlock(&root_lock);
	if (!base[0]) {
		const char *sd = storage_sd_root();
		if (sd && sd[0]) {
			snprintf(base, sizeof(base), "%s", sd);
		}
	}
	if (!base[0]) {
		out[0] = '\0';
		return false;
	}
	snprintf(out, size, "%.480s/%s", base, SUBSONICDL_FOLDER);
	return true;
}

// For the interface thread only.
const char *subsonicdl_root(void) {
	static char root[512];
	root_path(root, sizeof(root));
	return root;
}

static const char *extension_of(const subsonic_track_t *track) {
	if (track->suffix[0]) {
		return track->suffix;
	}
	const char *mime = track->content_type;
	if (strstr(mime, "flac")) {
		return "flac";
	}
	if (strstr(mime, "mp4") || strstr(mime, "m4a") || strstr(mime, "aac")) {
		return "m4a";
	}
	if (strstr(mime, "ogg") || strstr(mime, "opus")) {
		return "opus";
	}
	if (strstr(mime, "wav")) {
		return "wav";
	}
	return "mp3";
}

static bool folder_of(const subsonic_track_t *track, char *out, size_t size) {
	char base[512];
	if (!root_path(base, sizeof(base))) {
		return false;
	}
	char artist[DL_NAME_MAX + 1], album[DL_NAME_MAX + 1];
	const char *who = track->album_artist[0] ? track->album_artist : track->artist;
	podcastdl_safe_name(who, "Unknown artist", artist, sizeof(artist));
	podcastdl_safe_name(track->album, "Unknown album", album, sizeof(album));
	int n = snprintf(out, size, "%s/%s/%s", base, artist, album);
	return n > 0 && (size_t)n < size;
}

bool subsonicdl_path(const subsonic_track_t *track, char *out, size_t size) {
	if (!track || !out || size == 0) {
		return false;
	}
	char folder[DL_PATH_MAX];
	if (!folder_of(track, folder, sizeof(folder))) {
		return false;
	}
	char title[DL_NAME_MAX + 1];
	podcastdl_safe_name(track->title, track->id, title, sizeof(title));

	// "01 Title", or "2-01 Title" from the second disc on, so a two-disc
	// album sorts in playing order and its two track 1s do not collide.
	char number[32] = "";
	if (track->disc > 1 && track->track_number > 0) {
		snprintf(number, sizeof(number), "%d-%02d ", track->disc, track->track_number);
	} else if (track->track_number > 0) {
		snprintf(number, sizeof(number), "%02d ", track->track_number);
	}
	int n = snprintf(out, size, "%s/%s%s.%s", folder, number, title, extension_of(track));
	return n > 0 && (size_t)n < size;
}

bool subsonicdl_find(const subsonic_track_t *track, char *out, size_t size) {
	char path[DL_PATH_MAX];
	struct stat st;
	if (!subsonicdl_path(track, path, sizeof(path)) || stat(path, &st) != 0 || st.st_size <= 0) {
		return false;
	}
	if (out && size) {
		snprintf(out, size, "%s", path);
	}
	return true;
}

bool subsonicdl_owns(const char *path) {
	char base[512];
	if (!root_path(base, sizeof(base))) {
		return false;
	}
	size_t n = strlen(base);
	return path && n > 0 && strncasecmp(path, base, n) == 0 && path[n] == '/';
}

// mkdir -p, for the two levels under the root.
static bool make_folders(const char *folder) {
	char buf[DL_PATH_MAX];
	snprintf(buf, sizeof(buf), "%s", folder);
	for (char *p = buf + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(buf, 0755);
			*p = '/';
		}
	}
	mkdir(buf, 0755);
	struct stat st;
	return stat(buf, &st) == 0 && S_ISDIR(st.st_mode);
}

// ---------------------------------------------------------------------------
// the queue
// ---------------------------------------------------------------------------

// Under `lock`. Appends a track unless it is already queued in this run.
static bool queue_song(const subsonic_track_t *track) {
	for (int i = 0; i < item_count; i++) {
		if (strcmp(items[i].track.id, track->id) == 0) {
			return false;
		}
	}
	if (item_count >= QUEUE_MAX) {
		return false;
	}
	if (item_count >= items_cap) {
		int next = items_cap ? items_cap * 2 : 32;
		if (next > QUEUE_MAX) {
			next = QUEUE_MAX;
		}
		item_t *grown = realloc(items, (size_t)next * sizeof(*items));
		if (!grown) {
			return false;
		}
		items = grown;
		items_cap = next;
	}
	items[item_count].track = *track;
	items[item_count].tries = 0;
	item_count++;
	return true;
}

// Asks the server for a collection's songs and queues those not already on the
// card. On the download thread, without the lock held across the network.
static void resolve(const collection_t *c, unsigned gen) {
	subsonic_track_t *page = calloc(RESOLVE_PAGE, sizeof(*page));
	if (!page) {
		return;
	}
	int offset = 0;
	bool ok = true;
	for (;;) {
		if (stopping) {
			ok = false;
			break;
		}
		int n;
		switch (c->kind) {
		case SUBSONICDL_ALBUM:
			// getAlbum has no paging: one call is the whole album.
			n = offset == 0 ? subsonic_album_tracks(c->id, 0, page, RESOLVE_PAGE) : 0;
			break;
		case SUBSONICDL_PLAYLIST:
			n = subsonic_playlist_tracks(c->id, offset, page, RESOLVE_PAGE);
			break;
		case SUBSONICDL_STARRED:
		default:
			n = subsonic_starred_tracks(offset, page, RESOLVE_PAGE);
			break;
		}
		if (n < 0) {
			fprintf(stderr, "subsonicdl: the songs of '%s' did not come: %s\n", c->title, subsonic_last_error());
			ok = false;
			break;
		}

		int added = 0, skipped = 0;
		for (int i = 0; i < n; i++) {
			// Asked outside the lock: it touches the card.
			bool there = subsonicdl_find(&page[i], NULL, 0);
			pthread_mutex_lock(&lock);
			if (gen == cancel_gen && !stopping) {
				if (there) {
					skipped++;
				} else if (queue_song(&page[i])) {
					added++;
				}
			}
			pthread_mutex_unlock(&lock);
		}
		pthread_mutex_lock(&lock);
		if (gen == cancel_gen) {
			count_skipped += skipped;
		}
		pthread_mutex_unlock(&lock);
		printf("subsonicdl: '%s': %d queued, %d already on the card\n", c->title, added, skipped);

		if (n < RESOLVE_PAGE || c->kind == SUBSONICDL_ALBUM) {
			break;
		}
		offset += n;
	}
	free(page);

	if (!ok) {
		pthread_mutex_lock(&lock);
		if (gen == cancel_gen) {
			count_failed++;
		}
		pthread_mutex_unlock(&lock);
	}
}

// ---------------------------------------------------------------------------
// one file
// ---------------------------------------------------------------------------

// The album's cover, once per folder: cover.jpg or cover.png by what the bytes
// are, which is what the player and the thumbnails look for.
static void fetch_cover(const char *folder, const subsonic_track_t *track) {
	char jpg[DL_PATH_MAX + 16], png[DL_PATH_MAX + 16];
	snprintf(jpg, sizeof(jpg), "%s/cover.jpg", folder);
	snprintf(png, sizeof(png), "%s/cover.png", folder);
	struct stat st;
	if (stat(jpg, &st) == 0 || stat(png, &st) == 0) {
		return;
	}
	char url[SUBSONIC_URL_MAX + 64];
	subsonic_cover_url(track->cover_id, 600, url, sizeof(url));
	if (!url[0]) {
		return;
	}
	char *body = NULL;
	size_t len = 0;
	if (!http_get_ex(url, NULL, false, &body, &len, 8 * 1024 * 1024, DL_TIMEOUT_SECS, NULL) || !body || len < 8) {
		free(body);
		return;
	}
	const unsigned char *b = (const unsigned char *)body;
	const char *dest = NULL;
	if (b[0] == 0xFF && b[1] == 0xD8) {
		dest = jpg;
	} else if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') {
		dest = png;
	}
	if (dest) {
		char tmp[DL_PATH_MAX + 32];
		snprintf(tmp, sizeof(tmp), "%s.tmp", dest);
		FILE *f = fopen(tmp, "wb");
		if (f) {
			cardpace_t pace;
			cardpace_reset(&pace);
			size_t done = 0;
			bool ok = true;
			while (done < len) {
				size_t n = len - done;
				if (n > DL_CHUNK) {
					n = DL_CHUNK;
				}
				if (fwrite(body + done, 1, n, f) != n) {
					ok = false;
					break;
				}
				done += n;
				cardpace_note(&pace, (long)done);
			}
			if (fclose(f) != 0 || !ok) {
				ok = false;
			}
			if (!ok || rename(tmp, dest) != 0) {
				remove(tmp);
			}
		}
	}
	free(body);
}

typedef enum {
	FILE_OK,
	FILE_FAILED,
	FILE_STOPPED, // cancelled, or given up to playback
} file_result_t;

// The body of one track into `part`. Holds the download turn throughout.
static file_result_t download_body(const subsonic_track_t *track, const char *part) {
	char url[SUBSONIC_URL_MAX + 64];
	if (!subsonic_original_url(track->id, url, sizeof(url)) || !url[0]) {
		return FILE_FAILED;
	}
	http_stream_t *st = calloc(1, sizeof(*st));
	if (!st) {
		return FILE_FAILED;
	}
	if (!http_stream_open(st, url, &(http_stream_opts_t){ .timeout_secs = DL_TIMEOUT_SECS })) {
		fprintf(stderr, "subsonicdl: '%s' does not open\n", track->title);
		free(st);
		return FILE_FAILED;
	}
	// A Subsonic server answers a refused request with status 200 and an
	// error document. Written to the card under an audio name, that would be
	// a "track" that never plays.
	if (strstr(st->content_type, "json") || strstr(st->content_type, "xml") ||
		strncasecmp(st->content_type, "text/", 5) == 0) {
		fprintf(stderr, "subsonicdl: '%s': the server sent %s, not audio\n", track->title, st->content_type);
		http_stream_close(st);
		free(st);
		return FILE_FAILED;
	}

	pthread_mutex_lock(&lock);
	bytes_total = st->content_length > 0 ? st->content_length : track->size;
	bytes_done = 0;
	active_stream = st;
	pthread_mutex_unlock(&lock);

	bool ok = false;
	long long done = 0;
	FILE *f = (cancel_current || yield_current || stopping) ? NULL : fopen(part, "wb");
	if (f) {
		uint8_t *buf = malloc(DL_CHUNK);
		ok = buf != NULL;
		cardpace_t pace;
		cardpace_reset(&pace);
		while (ok && !cancel_current && !yield_current && !stopping) {
			int n = http_stream_read(st, buf, DL_CHUNK);
			if (n < 0) {
				ok = false;
				break;
			}
			if (n == 0) {
				break;
			}
			if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) {
				fprintf(stderr, "subsonicdl: write failed: %s\n", strerror(errno));
				ok = false;
				break;
			}
			done += n;
			// Every write of track audio is held to the card's rate; covers
			// are paced in fetch_cover(). No fsync loop.
			cardpace_note(&pace, (long)done);
			pthread_mutex_lock(&lock);
			bytes_done = done;
			pthread_mutex_unlock(&lock);
		}
		free(buf);
		if (fclose(f) != 0) {
			ok = false;
		}
		if (done == 0 || (st->content_length > 0 && done != st->content_length)) {
			ok = false;
		}
	}

	pthread_mutex_lock(&lock);
	active_stream = NULL;
	pthread_mutex_unlock(&lock);
	http_stream_close(st);
	free(st);

	if (cancel_current || yield_current || stopping) {
		return FILE_STOPPED;
	}
	return ok ? FILE_OK : FILE_FAILED;
}

static file_result_t download_song(const subsonic_track_t *track) {
	char path[DL_PATH_MAX], folder[DL_PATH_MAX], part[DL_PATH_MAX + 16];
	if (!subsonicdl_path(track, path, sizeof(path)) || !folder_of(track, folder, sizeof(folder))) {
		return FILE_FAILED;
	}
	if (subsonicdl_find(track, NULL, 0)) {
		return FILE_OK; // arrived some other way since it was queued
	}
	if (!make_folders(folder)) {
		fprintf(stderr, "subsonicdl: cannot make %s\n", folder);
		return FILE_FAILED;
	}
	const char *slash = strrchr(path, '/');
	int n = snprintf(part, sizeof(part), "%s/.%s.part", folder, slash ? slash + 1 : path);
	if (n < 0 || (size_t)n >= sizeof(part)) {
		return FILE_FAILED;
	}

	// Raised before waiting, so a yield asked while this waits for the turn
	// is not lost: download_body() then gives the turn straight back.
	pthread_mutex_lock(&lock);
	downloading = true;
	pthread_mutex_unlock(&lock);

	// Playback first: wait for whatever it is fetching, then take the turn.
	streamturn_wait_idle();
	if (stopping || cancel_current) {
		pthread_mutex_lock(&lock);
		downloading = false;
		pthread_mutex_unlock(&lock);
		return FILE_STOPPED;
	}
	if (yield_current) {
		pthread_mutex_lock(&lock);
		downloading = false;
		pthread_mutex_unlock(&lock);
		return FILE_STOPPED;
	}
	streamturn_acquire();
	if (stopping || cancel_current || yield_current) {
		streamturn_release();
		pthread_mutex_lock(&lock);
		downloading = false;
		pthread_mutex_unlock(&lock);
		return FILE_STOPPED;
	}

	file_result_t r = download_body(track, part);

	pthread_mutex_lock(&lock);
	downloading = false;
	pthread_mutex_unlock(&lock);
	streamturn_release();

	if (r == FILE_OK && rename(part, path) != 0) {
		fprintf(stderr, "subsonicdl: rename to %s failed: %s\n", path, strerror(errno));
		r = FILE_FAILED;
	}
	if (r != FILE_OK) {
		remove(part);
		return r;
	}
	fetch_cover(folder, track);
	return FILE_OK;
}

// ---------------------------------------------------------------------------
// the thread
// ---------------------------------------------------------------------------

// Waits up to `ms` unless the run is cancelled or the addon stops: a stop()
// must not sit out a three-second yield pause on the GUI thread.
static void pause_ms(int ms) {
	struct timespec deadline;
	clock_gettime(CLOCK_REALTIME, &deadline);
	deadline.tv_sec += ms / 1000;
	deadline.tv_nsec += (long)(ms % 1000) * 1000000L;
	if (deadline.tv_nsec >= 1000000000L) {
		deadline.tv_sec++;
		deadline.tv_nsec -= 1000000000L;
	}
	pthread_mutex_lock(&lock);
	while (!stopping && !cancel_current) {
		struct timespec now;
		clock_gettime(CLOCK_REALTIME, &now);
		if (now.tv_sec > deadline.tv_sec || (now.tv_sec == deadline.tv_sec && now.tv_nsec >= deadline.tv_nsec)) {
			break;
		}
		if (pthread_cond_timedwait(&wake, &lock, &deadline) != 0) {
			break;
		}
	}
	pthread_mutex_unlock(&lock);
}

static void finish_run(void) {
	// Under `lock`.
	int done = count_done, skipped = count_skipped, failed = count_failed;
	bool cancelled = run_cancelled;
	bool stop_now = stopping;
	subsonicdl_finished_cb cb = finished_cb;

	item_count = item_next = 0;
	count_done = count_skipped = count_failed = 0;
	run_active = run_cancelled = false;
	current_title[0] = '\0';
	bytes_done = bytes_total = 0;
	free(items);
	items = NULL;
	items_cap = 0;

	pthread_mutex_unlock(&lock);
	printf("subsonicdl: run %s: %d downloaded, %d already there, %d failed\n", cancelled ? "cancelled" : "finished",
		   done, skipped, failed);
	if (cb && !stop_now) {
		cb(done, skipped, failed, cancelled);
	}
	pthread_mutex_lock(&lock);
}

static void *download_main(void *arg) {
	(void)arg;
	thread_be_background("subsonic save");

	pthread_mutex_lock(&lock);
	for (;;) {
		if (stopping) {
			break;
		}
		if (collection_count > 0) {
			collection_t c = collections[0];
			memmove(collections, collections + 1, (size_t)(collection_count - 1) * sizeof(collections[0]));
			collection_count--;
			unsigned gen = cancel_gen;
			pthread_mutex_unlock(&lock);
			resolve(&c, gen);
			pthread_mutex_lock(&lock);
			resolving--;
			if (resolving < 0) {
				resolving = 0;
			}
			continue;
		}

		if (item_next < item_count) {
			item_t *it = &items[item_next];
			subsonic_track_t track = it->track;
			snprintf(current_title, sizeof(current_title), "%s", track.title);
			cancel_current = false;
			yield_current = false;
			pthread_mutex_unlock(&lock);

			file_result_t r = download_song(&track);
			bool yielded = r == FILE_STOPPED && yield_current && !cancel_current && !stopping;

			pthread_mutex_lock(&lock);
			if (stopping) {
				break;
			}
			if (yielded) {
				// The same item again, once playback has had the network.
				pthread_mutex_unlock(&lock);
				printf("subsonicdl: '%s' gives way to playback\n", track.title);
				pause_ms(YIELD_PAUSE_SECS * 1000);
				pthread_mutex_lock(&lock);
				continue;
			}
			if (r == FILE_STOPPED) {
				run_cancelled = true; // cancel already dropped the rest
				item_next++;
			} else if (r == FILE_OK) {
				count_done++;
				item_next++;
			} else if (item_next < item_count && ++items[item_next].tries >= TRIES_MAX) {
				count_failed++;
				item_next++;
			} else {
				// A moment before trying again: a network that has just
				// dropped would otherwise use up every try at once.
				pthread_mutex_unlock(&lock);
				pause_ms(2000);
				pthread_mutex_lock(&lock);
			}
			continue;
		}

		if (run_active && resolving == 0) {
			finish_run();
			continue;
		}
		pthread_cond_wait(&wake, &lock);
	}
	pthread_mutex_unlock(&lock);
	subsonic_stop_leave(&threads);
	return NULL;
}

static bool start_thread_locked(void) {
	if (thread_started) {
		return true;
	}
	if (stopping) {
		return false;
	}
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	pthread_attr_setstacksize(&attr, 256 * 1024);
	subsonic_stop_enter(&threads);
	if (pthread_create(&thread, &attr, download_main, NULL) != 0) {
		subsonic_stop_leave(&threads);
		pthread_attr_destroy(&attr);
		return false;
	}
	pthread_attr_destroy(&attr);
	thread_started = true;
	if (!abandon_hook_installed) {
		streamturn_register_abandon(subsonicdl_yield);
		abandon_hook_installed = true;
	}
	return true;
}

// ---------------------------------------------------------------------------
// public
// ---------------------------------------------------------------------------

bool subsonicdl_add(subsonicdl_kind_t kind, const char *id, const char *title) {
	char base[512];
	if (!root_path(base, sizeof(base)) || !subsonic_logged_in()) {
		return false;
	}
	if (kind != SUBSONICDL_STARRED && (!id || !id[0])) {
		return false;
	}
	pthread_mutex_lock(&lock);
	bool ok = collection_count < COLLECTIONS_MAX && !(run_active && run_cancelled) && start_thread_locked();
	if (ok) {
		collection_t *c = &collections[collection_count++];
		c->kind = kind;
		snprintf(c->id, sizeof(c->id), "%s", id ? id : "");
		snprintf(c->title, sizeof(c->title), "%s", title ? title : "");
		resolving++;
		run_active = true;
		pthread_cond_signal(&wake);
	}
	pthread_mutex_unlock(&lock);
	return ok;
}

void subsonicdl_cancel(void) {
	pthread_mutex_lock(&lock);
	if (!run_active) {
		pthread_mutex_unlock(&lock);
		return;
	}
	cancel_gen++;
	resolving -= collection_count;
	if (resolving < 0) {
		resolving = 0;
	}
	collection_count = 0;
	// Keep the one downloading now in place: the thread advances past it.
	if (item_next < item_count) {
		item_count = downloading ? item_next + 1 : item_next;
	}
	run_cancelled = true;
	cancel_current = true;
	if (active_stream) {
		http_stream_wake(active_stream);
	}
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
}

void subsonicdl_yield(void) {
	pthread_mutex_lock(&lock);
	if (downloading && !stopping && !cancel_current) {
		yield_current = true;
		if (active_stream) {
			http_stream_wake(active_stream);
		}
	}
	pthread_mutex_unlock(&lock);
}

void subsonicdl_status(subsonicdl_status_t *out) {
	if (!out) {
		return;
	}
	pthread_mutex_lock(&lock);
	out->running = run_active;
	out->total = item_count + count_skipped;
	out->done = count_done;
	out->skipped = count_skipped;
	out->failed = count_failed;
	out->resolving = resolving;
	out->bytes_done = bytes_done;
	out->bytes_total = bytes_total;
	snprintf(out->current, sizeof(out->current), "%s", downloading ? current_title : "");
	pthread_mutex_unlock(&lock);
}

bool subsonicdl_busy(void) {
	pthread_mutex_lock(&lock);
	bool busy = run_active;
	pthread_mutex_unlock(&lock);
	return busy;
}

void subsonicdl_set_finished_cb(subsonicdl_finished_cb cb) {
	pthread_mutex_lock(&lock);
	finished_cb = cb;
	pthread_mutex_unlock(&lock);
}

bool subsonicdl_stop(void) {
	// The hook goes first: streamturn walks its table from other threads, and
	// the function is code in this library.
	if (abandon_hook_installed) {
		streamturn_unregister_abandon(subsonicdl_yield);
		abandon_hook_installed = false;
	}

	pthread_mutex_lock(&lock);
	bool was_started = thread_started;
	stopping = true;
	finished_cb = NULL;
	cancel_gen++;
	resolving -= collection_count;
	if (resolving < 0) {
		resolving = 0;
	}
	collection_count = 0;
	if (item_next < item_count) {
		item_count = downloading ? item_next + 1 : item_next;
	}
	run_cancelled = true;
	cancel_current = true;
	yield_current = false;
	if (active_stream) {
		http_stream_wake(active_stream);
	}
	pthread_cond_broadcast(&wake);
	pthread_mutex_unlock(&lock);

	if (was_started && !subsonic_stop_wait(&threads, "subsonic download")) {
		// A thread is still inside the library; stop() reports false so the
		// shell keeps the mapping instead of unmapping under it.
		return false;
	}

	pthread_mutex_lock(&lock);
	thread_started = false;
	stopping = false;
	item_count = item_next = 0;
	count_done = count_skipped = count_failed = 0;
	resolving = 0;
	run_active = false;
	run_cancelled = false;
	current_title[0] = '\0';
	bytes_done = bytes_total = 0;
	free(items);
	items = NULL;
	items_cap = 0;
	downloading = false;
	active_stream = NULL;
	cancel_current = false;
	yield_current = false;
	pthread_mutex_unlock(&lock);
	return true;
}
