// Source: adapted for the youtube addon from addons/youtubemusic/src/system/streaming/ytmthreads.h
// (which adapted addons/qobuz/src/system/streaming/qobuzthreads.h). GPL-3.0.
#ifndef YTTHREADS_H
#define YTTHREADS_H

#include <pthread.h>
#include <time.h>

// How many of a module's threads are still running, and the wait for them to
// be gone. stop() runs on the GUI thread and the library may be dlclose()d
// the instant it returns, so every thread this addon started has to be back
// by then. The wait is bounded because the player's HTTP client has no cancel
// for POST requests; the cache's media read is woken by http_stream_wake().
typedef struct {
	pthread_mutex_t lock;
	pthread_cond_t gone;
	int live;
} yt_threads_t;

#define YT_THREADS_INIT { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 }

#define YT_STOP_WAIT_MS 2000

static inline void yt_threads_add(yt_threads_t *c) {
	pthread_mutex_lock(&c->lock);
	c->live++;
	pthread_mutex_unlock(&c->lock);
}

static inline void yt_threads_done(yt_threads_t *c) {
	pthread_mutex_lock(&c->lock);
	c->live--;
	if (c->live <= 0) {
		pthread_cond_broadcast(&c->gone);
	}
	pthread_mutex_unlock(&c->lock);
}

// Blocks until none are left or timeout_ms passes. Returns how many were still
// running.
static inline int yt_threads_wait(yt_threads_t *c, int timeout_ms) {
	// CLOCK_REALTIME: pthread_cond_timedwait() reads this clock unless the
	// condition variable has an attribute; it is in libc on the device's
	// glibc 2.16 while the monotonic one is in librt.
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

#endif /* YTTHREADS_H */
