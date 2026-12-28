// Source: adapted from addons/qobuz/src/system/streaming/qobuzthreads.h (itself
// from the same Sonix code base, GPL-3.0); adapted for the youtubemusic addon:
// worker count and bounded stop wait for the YouTube Music page, cache and sync
// threads.
#ifndef YTMTHREADS_H
#define YTMTHREADS_H

#include <pthread.h>
#include <time.h>

// How many of a module's threads are still running, and the wait for them to
// be gone.
//
// stop() runs on the GUI thread and the library may be dlclose()d the instant
// it returns (addon.h, "Unloading"): every thread this addon started has to be
// back by then, or the code it is still executing is unmapped underneath it.
// Waiting is therefore not politeness, it is the condition for being allowed to
// unload at all.
//
// The wait is bounded: the player's HTTP client has no cancel for POST/API
// calls, so a thread parked in a twenty-second request may outlast the bounded
// wait; the caller reports false and the shell keeps the mapping. Download
// sockets are woken through http_stream_wake() and normally leave at once.
typedef struct {
	pthread_mutex_t lock;
	pthread_cond_t gone;
	int live;
} ytm_threads_t;

#define YTM_THREADS_INIT { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 }

#define YTM_STOP_WAIT_MS 2000

static inline void ytm_threads_add(ytm_threads_t *c) {
	pthread_mutex_lock(&c->lock);
	c->live++;
	pthread_mutex_unlock(&c->lock);
}

static inline void ytm_threads_done(ytm_threads_t *c) {
	pthread_mutex_lock(&c->lock);
	c->live--;
	if (c->live <= 0) {
		pthread_cond_broadcast(&c->gone);
	}
	pthread_mutex_unlock(&c->lock);
}

// Blocks until none are left or timeout_ms passes. Returns how many were still
// running, which is what the caller logs and turns into stop()'s answer.
static inline int ytm_threads_wait(ytm_threads_t *c, int timeout_ms) {
	// CLOCK_REALTIME: pthread_cond_timedwait() reads this clock unless the
	// condition variable has an attribute, and it is in libc on the device's
	// glibc 2.16 while the monotonic one is in librt (see glibc_compat.h).
	struct timespec deadline;
	clock_gettime(CLOCK_REALTIME, &deadline);
	deadline.tv_sec += timeout_ms / 1000;
	deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
	if (deadline.tv_nsec >= 1000000000L) {
		deadline.tv_sec++;
		deadline.tv_nsec -= 1000000000L;
	}

	pthread_mutex_lock(&c->lock);
	while (c->live > 0) {
		if (pthread_cond_timedwait(&c->gone, &c->lock, &deadline) != 0) {
			break;
		}
	}
	int left = c->live;
	pthread_mutex_unlock(&c->lock);
	return left;
}

#endif /* YTMTHREADS_H */
