// Source: Rekkod-Tree/sonix-player-rekkod-mod, branch main, commit 1db1fa8cc3; adapted for subsonic addon: provider registry removed, addon service callbacks live in subsonicservice.c, workers counted with subsonicstop.h, literals instead of tr(), error messages for the page.
#include "subsonicsync.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "src/system/core/utils.h"
#include "subsonicstop.h"

// How many starred songs the mirror holds. Past this the rest show an empty
// star until touched -- the Qobuz trade-off. Allocated on first load, so a
// player never signed in to a Subsonic server spends nothing on it.
#define FAVORITES_MAX 1000

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char (*favorites)[SUBSONIC_ID_MAX];
static int favorites_count;
static bool favorites_loaded;

static subsonic_playlist_t *playlists;
static int playlists_count;
static bool playlists_loaded;

// When a failed load of the starred songs may be retried (see
// subsonicsync_favorites_refresh). Under `lock`.
static long load_retry_after;

// ---------------------------------------------------------------------------
// the mirror
// ---------------------------------------------------------------------------

bool subsonicsync_is_favorite(const char *song_id) {
	if (!song_id || !song_id[0]) {
		return false;
	}
	pthread_mutex_lock(&lock);
	bool found = false;
	for (int i = 0; i < favorites_count && !found; i++) {
		found = strcmp(favorites[i], song_id) == 0;
	}
	pthread_mutex_unlock(&lock);
	return found;
}

// Call with the lock held.
static void mirror_set_locked(const char *song_id, bool on) {
	for (int i = 0; i < favorites_count; i++) {
		if (strcmp(favorites[i], song_id) != 0) {
			continue;
		}
		if (!on) {
			memcpy(favorites[i], favorites[--favorites_count], SUBSONIC_ID_MAX);
			favorites[favorites_count][0] = '\0';
		}
		return;
	}
	if (!on) {
		return;
	}
	if (!favorites) {
		favorites = calloc(FAVORITES_MAX, SUBSONIC_ID_MAX);
		if (!favorites) {
			return;
		}
	}
	if (favorites_count < FAVORITES_MAX) {
		snprintf(favorites[favorites_count++], SUBSONIC_ID_MAX, "%s", song_id);
	}
}

// ---------------------------------------------------------------------------
// the worker and its queue
// ---------------------------------------------------------------------------

typedef enum {
	JOB_FAV_LOAD,
	JOB_STAR,
	JOB_STAR_ALBUM,
	JOB_SCROBBLE,
	JOB_PLAYLISTS_LOAD,
	JOB_PLAYLIST_ADD,
	JOB_PLAYLIST_CREATE,
} job_kind_t;

typedef struct {
	job_kind_t kind;
	char id[SUBSONIC_ID_MAX];
	char id2[SUBSONIC_TITLE_MAX]; // playlist id, or a new playlist's name
	bool flag;					  // star: want; scrobble: submission
	subsonicsync_done_cb done;
	void *user;
} job_t;

#define QUEUE_MAX 8

static pthread_cond_t ready = PTHREAD_COND_INITIALIZER;
static job_t queue[QUEUE_MAX];
static int queue_head;
static int queue_len;
static bool worker_started;

static subsonic_stop_t threads = SUBSONIC_STOP_INIT;
static bool stopping;

// The star asks for the mirror on every redraw until it is there: one load,
// waiting or running, is enough. Without this a server that does not answer filled the
// queue with loads, and a full queue drops its oldest job -- which could be
// the star the user had just tapped.
static bool load_queued;
static bool playlists_queued;

// Callbacks waiting for a load to land: the player's now-playing star and the
// addon page's list can both ask while one request is in flight, and both have
// to be told when it arrives.
#define WAITERS_MAX 4
typedef void (*waiter_fn)(void);
static waiter_fn fav_waiters[WAITERS_MAX];
static int fav_waiters_count;
static waiter_fn playlist_waiters[WAITERS_MAX];
static int playlist_waiters_count;

static void waiter_add_locked(waiter_fn *list, int *count, waiter_fn done) {
	if (!done) {
		return;
	}
	for (int i = 0; i < *count; i++) {
		if (list[i] == done) {
			return;
		}
	}
	if (*count < WAITERS_MAX) {
		list[(*count)++] = done;
	}
}

static int waiters_take_locked(waiter_fn *list, int *count, waiter_fn *out) {
	int n = *count;
	for (int i = 0; i < n; i++) {
		out[i] = list[i];
	}
	*count = 0;
	return n;
}

static void waiters_notify(waiter_fn *list, int n) {
	for (int i = 0; i < n; i++) {
		if (list[i]) {
			list[i]();
		}
	}
}

void subsonicsync_forget(void) {
	pthread_mutex_lock(&lock);
	free(favorites);
	favorites = NULL;
	favorites_count = 0;
	favorites_loaded = false;
	load_retry_after = 0; // another account, another server: ask at once
	fav_waiters_count = 0;
	free(playlists);
	playlists = NULL;
	playlists_count = 0;
	playlists_loaded = false;
	playlist_waiters_count = 0;
	// Any writes still queued belong to the account that was left.
	queue_head = 0;
	queue_len = 0;
	load_queued = false;
	playlists_queued = false;
	pthread_cond_broadcast(&ready);
	pthread_mutex_unlock(&lock);
}

// A load that failed is not asked for again before this (monotonic seconds),
// for the same reason: every redraw would otherwise ask again at once.
#define LOAD_RETRY_SECS 60

static long monotonic_secs(void) {
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (long)now.tv_sec;
}

static void *worker_main(void *arg);

// Call with `lock` held. Returns false when the job could not be queued.
static bool submit_locked(const job_t *job) {
	if (stopping) {
		return false;
	}
	if (!worker_started) {
		pthread_t thread;
		pthread_attr_t attr;
		pthread_attr_init(&attr);
		pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
		pthread_attr_setstacksize(&attr, 160 * 1024);
		subsonic_stop_enter(&threads);
		if (pthread_create(&thread, NULL, worker_main, NULL) == 0) {
			worker_started = true;
		} else {
			subsonic_stop_leave(&threads);
		}
		pthread_attr_destroy(&attr);
	}
	if (!worker_started) {
		return false;
	}
	if (queue_len == QUEUE_MAX) {
		// Full: the oldest job goes. Eight pending writes means the server has
		// stopped answering, and the newest tap is the one that matters.
		if (queue[queue_head].kind == JOB_FAV_LOAD) {
			load_queued = false;
		}
		if (queue[queue_head].kind == JOB_PLAYLISTS_LOAD) {
			playlists_queued = false;
		}
		queue_head = (queue_head + 1) % QUEUE_MAX;
		queue_len--;
	}
	if (job->kind == JOB_FAV_LOAD) {
		load_queued = true;
	}
	if (job->kind == JOB_PLAYLISTS_LOAD) {
		playlists_queued = true;
	}
	queue[(queue_head + queue_len) % QUEUE_MAX] = *job;
	queue_len++;
	pthread_cond_signal(&ready);
	return true;
}

static void submit(const job_t *job) {
	pthread_mutex_lock(&lock);
	bool ok = submit_locked(job);
	pthread_mutex_unlock(&lock);
	if (!ok && job->done) {
		job->done(false, "could not start the request", job->user);
	}
}

static void finish(const job_t *job, bool ok) {
	if (job->done) {
		job->done(ok, ok ? "" : subsonic_last_error(), job->user);
	}
}

static void run_job(const job_t *job) {
	switch (job->kind) {
	case JOB_FAV_LOAD: {
		char(*got)[SUBSONIC_ID_MAX] = malloc((size_t)FAVORITES_MAX * SUBSONIC_ID_MAX);
		int n = got ? subsonic_starred_ids(got, FAVORITES_MAX) : -1;
		if (n >= 0) {
			waiter_fn waiters[WAITERS_MAX];
			pthread_mutex_lock(&lock);
			free(favorites);
			favorites = got;
			favorites_count = n;
			favorites_loaded = true;
			// A star tapped while the list was on its way is still in the
			// queue, not on the server: the list just installed does not
			// have it, and showing that would flip the star back under the
			// user's finger until the write goes out. Their taps win until
			// they are sent -- as in yandexsync.c.
			for (int i = 0; i < queue_len; i++) {
				const job_t *q = &queue[(queue_head + i) % QUEUE_MAX];
				if (q->kind == JOB_STAR) {
					mirror_set_locked(q->id, q->flag);
				}
			}
			int wn = waiters_take_locked(fav_waiters, &fav_waiters_count, waiters);
			pthread_mutex_unlock(&lock);
			got = NULL;
			waiters_notify(waiters, wn);
		} else {
			fprintf(stderr, "subsonic: the starred songs did not load (%s); next try in %d s\n",
					subsonic_last_error(), LOAD_RETRY_SECS);
			pthread_mutex_lock(&lock);
			load_retry_after = monotonic_secs() + LOAD_RETRY_SECS;
			pthread_mutex_unlock(&lock);
		}
		free(got);
		break;
	}
	case JOB_STAR: {
		bool ok = subsonic_star(job->id, false, job->flag);
		if (!ok) {
			pthread_mutex_lock(&lock);
			mirror_set_locked(job->id, !job->flag); // the server said no: put it back
			pthread_mutex_unlock(&lock);
		}
		finish(job, ok);
		break;
	}
	case JOB_STAR_ALBUM:
		finish(job, subsonic_star(job->id, true, job->flag));
		break;
	case JOB_SCROBBLE:
		// No callback and no retry: a missed play count is not worth a popup.
		if (!subsonic_scrobble(job->id, job->flag)) {
			fprintf(stderr, "subsonic: scrobble of %s failed: %s\n", job->id, subsonic_last_error());
		}
		break;
	case JOB_PLAYLISTS_LOAD: {
		subsonic_playlist_t *got = malloc(sizeof(*got) * SUBSONICSYNC_PLAYLISTS_MAX);
		int n = got ? subsonic_playlists(0, got, SUBSONICSYNC_PLAYLISTS_MAX) : -1;
		if (n >= 0) {
			waiter_fn waiters[WAITERS_MAX];
			pthread_mutex_lock(&lock);
			free(playlists);
			playlists = got;
			playlists_count = n;
			playlists_loaded = true;
			int wn = waiters_take_locked(playlist_waiters, &playlist_waiters_count, waiters);
			pthread_mutex_unlock(&lock);
			got = NULL;
			waiters_notify(waiters, wn);
		} else {
			fprintf(stderr, "subsonic: the playlists did not load: %s\n", subsonic_last_error());
		}
		free(got);
		break;
	}
	case JOB_PLAYLIST_ADD: {
		bool ok = subsonic_playlist_add(job->id2, job->id);
		if (ok) {
			pthread_mutex_lock(&lock);
			playlists_loaded = false; // a count changed: re-read next time
			pthread_mutex_unlock(&lock);
		}
		finish(job, ok);
		break;
	}
	case JOB_PLAYLIST_CREATE: {
		bool ok = subsonic_playlist_create(job->id2, job->id);
		if (ok) {
			pthread_mutex_lock(&lock);
			playlists_loaded = false;
			pthread_mutex_unlock(&lock);
		}
		finish(job, ok);
		break;
	}
	}
}

static void *worker_main(void *arg) {
	(void)arg;
	// Nice ten, not SCHED_IDLE. A star is a tap waiting for its answer, and
	// with Bluetooth encoding and a track decoding the core is 0 to 20 % idle:
	// an idle-class thread then gets well under one percent of it, and the
	// request -- or the starred list a star may queue behind -- took minutes.
	thread_be_low_priority("subsonic sync");
	for (;;) {
		pthread_mutex_lock(&lock);
		while (queue_len == 0 && !stopping) {
			pthread_cond_wait(&ready, &lock);
		}
		if (stopping) {
			// Queued jobs are dropped: their callbacks point into the library
			// that is being unloaded.
			queue_len = 0;
			queue_head = 0;
			load_queued = false;
			playlists_queued = false;
			pthread_mutex_unlock(&lock);
			break;
		}
		job_t job = queue[queue_head];
		queue_head = (queue_head + 1) % QUEUE_MAX;
		queue_len--;
		pthread_mutex_unlock(&lock);
		run_job(&job);
		// Only now: while a load runs, the redraws that ask for the mirror
		// must not queue a second one behind it.
		pthread_mutex_lock(&lock);
		if (job.kind == JOB_FAV_LOAD) {
			load_queued = false;
		}
		if (job.kind == JOB_PLAYLISTS_LOAD) {
			playlists_queued = false;
		}
		pthread_mutex_unlock(&lock);
	}
	subsonic_stop_leave(&threads);
	return NULL;
}

// ---------------------------------------------------------------------------
// the calls
// ---------------------------------------------------------------------------

void subsonicsync_favorites_refresh(void (*done)(void)) {
	pthread_mutex_lock(&lock);
	waiter_add_locked(fav_waiters, &fav_waiters_count, done);
	bool known = favorites_loaded || load_queued || monotonic_secs() < load_retry_after;
	bool logged = subsonic_logged_in();
	if (!known && logged) {
		job_t job = {.kind = JOB_FAV_LOAD};
		if (!submit_locked(&job)) {
			fav_waiters_count = 0;
		}
	}
	pthread_mutex_unlock(&lock);
}

void subsonicsync_favorite_toggle(const char *song_id, bool want, subsonicsync_done_cb done, void *user) {
	if (!song_id || !song_id[0]) {
		if (done) {
			done(false, "not one of this service's tracks", user);
		}
		return;
	}
	pthread_mutex_lock(&lock);
	mirror_set_locked(song_id, want);
	job_t job = {.kind = JOB_STAR, .flag = want, .done = done, .user = user};
	snprintf(job.id, sizeof(job.id), "%s", song_id);
	bool ok = submit_locked(&job);
	if (!ok) {
		mirror_set_locked(song_id, !want);
	}
	pthread_mutex_unlock(&lock);
	if (!ok && done) {
		done(false, "could not start the request", user);
	}
}

void subsonicsync_album_favorite(const char *album_id, bool want, subsonicsync_done_cb done, void *user) {
	if (!album_id || !album_id[0]) {
		if (done) {
			done(false, "not one of this service's albums", user);
		}
		return;
	}
	job_t job = {.kind = JOB_STAR_ALBUM, .flag = want, .done = done, .user = user};
	snprintf(job.id, sizeof(job.id), "%s", album_id);
	submit(&job);
}

void subsonicsync_scrobble(const char *song_id, bool submission) {
	if (!song_id || !song_id[0] || !subsonic_logged_in()) {
		return;
	}
	job_t job = {.kind = JOB_SCROBBLE, .flag = submission};
	snprintf(job.id, sizeof(job.id), "%s", song_id);
	submit(&job);
}

void subsonicsync_playlists_refresh(void (*done)(void)) {
	pthread_mutex_lock(&lock);
	waiter_add_locked(playlist_waiters, &playlist_waiters_count, done);
	bool queued = playlists_queued;
	bool logged = subsonic_logged_in();
	if (!queued && logged) {
		job_t job = {.kind = JOB_PLAYLISTS_LOAD};
		if (!submit_locked(&job)) {
			playlist_waiters_count = 0;
		}
	}
	pthread_mutex_unlock(&lock);
}

bool subsonicsync_playlists_known(void) {
	pthread_mutex_lock(&lock);
	bool known = playlists_loaded;
	pthread_mutex_unlock(&lock);
	return known;
}

int subsonicsync_playlists(subsonic_playlist_t *out, int max) {
	if (!out || max <= 0) {
		return 0;
	}
	pthread_mutex_lock(&lock);
	int count = playlists ? (playlists_count < max ? playlists_count : max) : 0;
	if (count > 0) {
		memcpy(out, playlists, sizeof(*out) * (size_t)count);
	}
	pthread_mutex_unlock(&lock);
	return count;
}

void subsonicsync_playlist_add(const char *playlist_id, const char *song_id, subsonicsync_done_cb done, void *user) {
	job_t job = {.kind = JOB_PLAYLIST_ADD, .done = done, .user = user};
	snprintf(job.id, sizeof(job.id), "%s", song_id ? song_id : "");
	snprintf(job.id2, sizeof(job.id2), "%s", playlist_id ? playlist_id : "");
	submit(&job);
}

void subsonicsync_playlist_create_with(const char *name, const char *song_id, subsonicsync_done_cb done, void *user) {
	job_t job = {.kind = JOB_PLAYLIST_CREATE, .done = done, .user = user};
	snprintf(job.id, sizeof(job.id), "%s", song_id ? song_id : "");
	snprintf(job.id2, sizeof(job.id2), "%s", name ? name : "");
	submit(&job);
}

// ---------------------------------------------------------------------------
// stopping
// ---------------------------------------------------------------------------

bool subsonicsync_stop(void) {
	pthread_mutex_lock(&lock);
	stopping = true;
	queue_len = 0;
	queue_head = 0;
	load_queued = false;
	playlists_queued = false;
	pthread_cond_broadcast(&ready);
	pthread_mutex_unlock(&lock);

	// Bounded: an account write already in flight is left to finish on its
	// own -- halfway through it would leave the account's state unknown.
	// False means a thread is still inside this library.
	bool gone = subsonic_stop_wait(&threads, "sync worker");

	subsonicsync_forget();

	pthread_mutex_lock(&lock);
	worker_started = false;
	if (gone) {
		stopping = false; // a second init() is a fresh start
	}
	pthread_mutex_unlock(&lock);
	return gone;
}
