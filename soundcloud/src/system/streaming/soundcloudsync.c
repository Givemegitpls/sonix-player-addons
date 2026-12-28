// Source: CookieCaptainD/sonix-player, branch feat/soundcloud-17, commit 7010f05cc/30ad720185; adapted for soundcloud addon: bounded stop hook, playlist mirror for the
// service table, and strings are addon-local English.
#include "soundcloudsync.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/system/core/utils.h"
#include "soundcloudworkers.h"

// How many likes fit in the local mirror. Past this the oldest show an empty
// star until the list is refreshed: the price of not asking SoundCloud on
// every track change, which would be one extra request per song.
#define FAVORITES_MAX 500
#define FAVORITES_PAGE 16

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static char favorites[FAVORITES_MAX][SOUNDCLOUD_ID_MAX];
static int favorites_count;
static bool favorites_loaded;

static soundcloud_playlist_t playlists[SOUNDCLOUDSYNC_PLAYLISTS_MAX];
static int playlists_count;
static bool playlists_loaded;

// ---------------------------------------------------------------------------
// the mirror
// ---------------------------------------------------------------------------

bool soundcloudsync_favorites_known(void) {
	pthread_mutex_lock(&lock);
	bool known = favorites_loaded;
	pthread_mutex_unlock(&lock);
	return known;
}

static bool same_id(const char *a, const char *b) { return a && b && strcmp(a, b) == 0; }

bool soundcloudsync_is_favorite(const char *id) {
	if (!id || !*id) {
		return false;
	}
	pthread_mutex_lock(&lock);
	bool found = false;
	for (int i = 0; i < favorites_count && !found; i++) {
		found = same_id(favorites[i], id);
	}
	pthread_mutex_unlock(&lock);
	return found;
}

// Call with the lock held.
static void mirror_set_locked(const char *id, bool on) {
	for (int i = 0; i < favorites_count; i++) {
		if (!same_id(favorites[i], id)) {
			continue;
		}
		if (!on) {
			favorites_count--;
			if (i != favorites_count) {
				memcpy(favorites[i], favorites[favorites_count], SOUNDCLOUD_ID_MAX);
			}
		}
		return;
	}
	if (on && favorites_count < FAVORITES_MAX) {
		snprintf(favorites[favorites_count++], SOUNDCLOUD_ID_MAX, "%s", id);
	}
}

static void mirror_set(const char *id, bool on) {
	pthread_mutex_lock(&lock);
	mirror_set_locked(id, on);
	pthread_mutex_unlock(&lock);
}

void soundcloudsync_forget(void) {
	pthread_mutex_lock(&lock);
	favorites_count = 0;
	favorites_loaded = false;
	playlists_count = 0;
	playlists_loaded = false;
	pthread_mutex_unlock(&lock);
}

// ---------------------------------------------------------------------------
// the worker
//
// One thread, one queue slot. Submitting while a job is already waiting
// replaces it: these are user taps, and the last one wins. A job already
// running is always finished -- abandoning a request that writes to the
// account halfway through would leave its state unknown.
// ---------------------------------------------------------------------------

typedef enum {
	JOB_NONE = 0,
	JOB_FAVORITES_LOAD,
	JOB_FAVORITE_TOGGLE,
	JOB_PLAYLISTS_LOAD,
} job_kind_t;

typedef struct {
	job_kind_t kind;
	char id[SOUNDCLOUD_ID_MAX];
	bool want;
	soundcloudsync_done_cb done;
	void *user;
	void (*changed)(void);
} job_t;

static pthread_mutex_t job_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_ready = PTHREAD_COND_INITIALIZER;
static job_t pending;
static bool have_pending;
static bool worker_started;
// The addon is being unloaded: the worker leaves at its next look and no new
// one is started. Under job_lock, like the rest of the loop's state.
static bool worker_quit;

// Worker count for stop() wait (soundcloudworkers.h).
static soundcloudworkers_t sync_workers = SOUNDCLOUDWORKERS_INIT;

static void do_favorites_load(const job_t *job) {
	char cursor[SOUNDCLOUD_URL_MAX] = "";
	soundcloud_track_t batch[FAVORITES_PAGE];
	char ids[FAVORITES_MAX][SOUNDCLOUD_ID_MAX];
	int count = 0;

	for (;;) {
		char previous[SOUNDCLOUD_URL_MAX];
		snprintf(previous, sizeof(previous), "%s", cursor);

		int n = soundcloud_liked_tracks(cursor, sizeof(cursor), batch, FAVORITES_PAGE);
		if (n < 0) {
			// Keep the old mirror: a failed read is not an empty account.
			printf("soundcloudsync: favorites not read: %s\n", soundcloud_last_error());
			return;
		}
		if (n == 0) {
			break;
		}
		for (int i = 0; i < n && count < FAVORITES_MAX; i++) {
			snprintf(ids[count++], SOUNDCLOUD_ID_MAX, "%.63s", batch[i].id);
		}
		// The backend sets cursor to the next page's href. An empty or
		// unchanged cursor with more items would spin forever.
		if (!cursor[0] || strcmp(cursor, previous) == 0) {
			break;
		}
	}

	pthread_mutex_lock(&lock);
	for (int i = 0; i < count; i++) {
		memcpy(favorites[i], ids[i], SOUNDCLOUD_ID_MAX);
	}
	favorites_count = count;
	favorites_loaded = true;
	pthread_mutex_unlock(&lock);

	printf("soundcloudsync: %d liked tracks\n", count);
	if (job->changed) {
		job->changed();
	}
}

static void do_favorite_toggle(const job_t *job) {
	bool ok = soundcloud_like(job->id, job->want);
	if (!ok) {
		// The mirror was flipped before the request so the star could answer
		// the tap immediately; on failure it must agree with the account again.
		mirror_set(job->id, !job->want);
	}
	if (job->done) {
		job->done(ok, ok ? NULL : soundcloud_last_error(), job->user);
	}
}

static void do_playlists_load(const job_t *job) {
	soundcloud_playlist_t batch[8];
	soundcloud_playlist_t *got = calloc(SOUNDCLOUDSYNC_PLAYLISTS_MAX, sizeof(*got));
	if (!got) {
		return;
	}
	int count = 0;
	char cursor[SOUNDCLOUD_URL_MAX] = "";

	for (;;) {
		char previous[SOUNDCLOUD_URL_MAX];
		snprintf(previous, sizeof(previous), "%s", cursor);

		int n = soundcloud_user_playlists(cursor, sizeof(cursor), batch, 8);
		if (n < 0) {
			printf("soundcloudsync: playlists not read: %s\n", soundcloud_last_error());
			free(got);
			return;
		}
		if (n == 0) {
			break;
		}
		for (int i = 0; i < n && count < SOUNDCLOUDSYNC_PLAYLISTS_MAX; i++) {
			got[count++] = batch[i];
		}
		if (!cursor[0] || strcmp(cursor, previous) == 0 || count >= SOUNDCLOUDSYNC_PLAYLISTS_MAX) {
			break;
		}
	}

	pthread_mutex_lock(&lock);
	memcpy(playlists, got, sizeof(got[0]) * (size_t)count);
	playlists_count = count;
	playlists_loaded = true;
	pthread_mutex_unlock(&lock);
	free(got);

	printf("soundcloudsync: %d playlists\n", count);
	if (job->changed) {
		job->changed();
	}
}

static void *worker_main(void *arg) {
	(void)arg;
	thread_be_background("soundcloud sync");

	for (;;) {
		pthread_mutex_lock(&job_lock);
		while (!have_pending && !worker_quit) {
			pthread_cond_wait(&job_ready, &job_lock);
		}
		if (worker_quit) {
			pthread_mutex_unlock(&job_lock);
			break;
		}
		job_t job = pending;
		have_pending = false;
		pthread_mutex_unlock(&job_lock);

		switch (job.kind) {
		case JOB_FAVORITES_LOAD:
			do_favorites_load(&job);
			break;
		case JOB_FAVORITE_TOGGLE:
			do_favorite_toggle(&job);
			break;
		case JOB_PLAYLISTS_LOAD:
			do_playlists_load(&job);
			break;
		default:
			break;
		}
	}
	soundcloudworkers_done(&sync_workers);
	return NULL;
}

static void submit(const job_t *job) {
	pthread_mutex_lock(&job_lock);
	if (worker_quit) {
		pthread_mutex_unlock(&job_lock);
		if (job->done) {
			job->done(false, "Could not start the request", job->user);
		}
		return;
	}
	if (!worker_started) {
		soundcloudworkers_add(&sync_workers);
		pthread_t thread;
		if (pthread_create(&thread, NULL, worker_main, NULL) == 0) {
			pthread_detach(thread);
			worker_started = true;
		} else {
			soundcloudworkers_done(&sync_workers);
			pthread_mutex_unlock(&job_lock);
			if (job->done) {
				job->done(false, "Could not start the request", job->user);
			}
			return;
		}
	}
	pending = *job;
	have_pending = true;
	pthread_cond_signal(&job_ready);
	pthread_mutex_unlock(&job_lock);
}

// ---------------------------------------------------------------------------
// public face
// ---------------------------------------------------------------------------

void soundcloudsync_favorites_refresh(void (*done)(void)) {
	if (!soundcloud_logged_in() || soundcloudsync_favorites_known()) {
		return;
	}
	job_t job = {.kind = JOB_FAVORITES_LOAD, .changed = done};
	submit(&job);
}

void soundcloudsync_favorite_toggle(const char *id, bool want, soundcloudsync_done_cb done, void *user) {
	if (!id || !*id) {
		if (done) {
			done(false, "Could not start the request", user);
		}
		return;
	}

	// Mirror first, network after: the star fills under the finger instead of
	// a second and a half later.
	mirror_set(id, want);

	job_t job = {.kind = JOB_FAVORITE_TOGGLE, .want = want, .done = done, .user = user};
	snprintf(job.id, sizeof(job.id), "%s", id);
	submit(&job);
}

void soundcloudsync_playlists_refresh(void (*done)(void)) {
	if (!soundcloud_logged_in() || soundcloudsync_playlists_known()) {
		return;
	}
	job_t job = {.kind = JOB_PLAYLISTS_LOAD, .changed = done};
	submit(&job);
}

bool soundcloudsync_playlists_known(void) {
	pthread_mutex_lock(&lock);
	bool known = playlists_loaded;
	pthread_mutex_unlock(&lock);
	return known;
}

int soundcloudsync_playlists(soundcloud_playlist_t *out, int max) {
	if (!out || max <= 0) {
		return 0;
	}
	pthread_mutex_lock(&lock);
	int count = playlists_count < max ? playlists_count : max;
	memcpy(out, playlists, sizeof(playlists[0]) * (size_t)count);
	pthread_mutex_unlock(&lock);
	return count;
}

bool soundcloudsync_stop(void) {
	pthread_mutex_lock(&job_lock);
	worker_quit = true;
	have_pending = false;
	pthread_cond_broadcast(&job_ready);
	pthread_mutex_unlock(&job_lock);

	bool gone = soundcloudworkers_wait(&sync_workers, "the sync worker");

	pthread_mutex_lock(&job_lock);
	memset(&pending, 0, sizeof(pending));
	have_pending = false;
	if (gone) {
		worker_started = false;
		worker_quit = false;
	}
	pthread_mutex_unlock(&job_lock);

	soundcloudsync_forget();
	return gone;
}
