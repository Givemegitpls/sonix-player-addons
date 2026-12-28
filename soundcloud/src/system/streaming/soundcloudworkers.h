// Source: CookieCaptainD/sonix-player, branch feat/soundcloud-17, commit 7010f05cc/30ad720185; adapted for soundcloud addon: bounded worker waiting for the addon stop hook,
// modelled on the service addon's workers helper.
#ifndef SOUNDCLOUDWORKERS_H
#define SOUNDCLOUDWORKERS_H

#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/time.h>

// Waiting for a worker of this addon to be gone. A detached thread still
// inside the library at unload time is executing code about to be unmapped, so
// stop() waits for the count to fall, bounded so the GUI thread is not held for
// a whole network timeout.
#define SOUNDCLOUDWORKERS_WAIT_MS 2000

typedef struct {
	pthread_mutex_t lock;
	pthread_cond_t returned;
	int live;
} soundcloudworkers_t;

#define SOUNDCLOUDWORKERS_INIT {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0}

// Counted before pthread_create(), never after: a thread that exists but is not
// counted is one stop() would not wait for.
static inline void soundcloudworkers_add(soundcloudworkers_t *w) {
	pthread_mutex_lock(&w->lock);
	w->live++;
	pthread_mutex_unlock(&w->lock);
}

// The last thing a worker does, on every way out of it.
static inline void soundcloudworkers_done(soundcloudworkers_t *w) {
	pthread_mutex_lock(&w->lock);
	w->live--;
	pthread_cond_broadcast(&w->returned);
	pthread_mutex_unlock(&w->lock);
}

// True when every counted thread has returned. `what` is named on stderr when
// the bound runs out.
static inline bool soundcloudworkers_wait(soundcloudworkers_t *w, const char *what) {
	struct timeval now;
	gettimeofday(&now, NULL);

	struct timespec until;
	until.tv_sec = now.tv_sec + SOUNDCLOUDWORKERS_WAIT_MS / 1000;
	until.tv_nsec = (long)now.tv_usec * 1000;

	pthread_mutex_lock(&w->lock);
	while (w->live > 0) {
		if (pthread_cond_timedwait(&w->returned, &w->lock, &until) == ETIMEDOUT) {
			break;
		}
	}
	int left = w->live;
	pthread_mutex_unlock(&w->lock);

	if (left > 0) {
		fprintf(stderr, "soundcloud: %s did not stop in %d ms (%d still inside the library)\n", what,
				SOUNDCLOUDWORKERS_WAIT_MS, left);
	}
	return left == 0;
}

#endif /* SOUNDCLOUDWORKERS_H */
