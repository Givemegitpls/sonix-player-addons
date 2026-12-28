#include "src/gui/ebook/reader_input.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "src/system/input/readingkeys.h"

#ifdef HOST_BUILD
void reader_input_grab(bool on) { (void)on; }
void reader_input_release(void) {}
#else

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "src/gui/ebook/ebookreader.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/gui.h"
#include "src/gui/shell/powermenu.h"
#include "src/system/audio/alsa-controls.h"
#include "src/system/core/config.h"
#include "src/system/device/power.h"
#include "src/system/playback/device_state.h"

// Source: evdev key handling pattern from gravity/platform/touch.c in this
// repository (EVIOCGRAB on /dev/input/event1, power key forwarded by hand, 1.2 s
// long-press deadline). The reader maps the buttons as the fork's
// readingkeys.c intends: prev/next turn pages, play/pause opens the reader
// menu, volume follows the Reading settings choice (volume, or page turns),
// and the power key keeps the player's short/long press behaviour.

#define KEYS_NODE "/dev/input/event1"
#define POWER_LONG_MS 1200

static int fd = -1;
static pthread_t thread;
static bool thread_started;
static volatile bool running;
static volatile bool stop_flag;

static bool power_down;
static bool power_long;
static int64_t power_since;

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void key_post_cb(void *user) {
	gui_key_t key = (gui_key_t)(uintptr_t)user;
	ebookreader_key(key);
}

static void post_key(gui_key_t key) {
	gui_post(key_post_cb, (void *)(uintptr_t)key);
}

static void handle_press(int code) {
	power_notify_activity();
	switch (code) {
	case KEY_PLAYPAUSE:
		post_key(GUI_KEY_PLAY_PAUSE);
		break;
	case KEY_NEXTSONG:
		post_key(GUI_KEY_NEXT);
		break;
	case KEY_PREVIOUSSONG:
		post_key(GUI_KEY_PREV);
		break;
	case KEY_VOLUMEUP:
	case KEY_VOLUMEDOWN: {
		readingkeys_mode_t mode = readingkeys_mode();
		if (mode == READINGKEYS_VOLUME_NORMAL) {
			int step = (int)config_get_int("other", "volume_step", 5);
			if (step <= 0) step = 5;
			int delta = code == KEY_VOLUMEUP ? step : -step;
			device_state_change_volume_percent(delta);
			gui_notify_volume(device_state_get_volume_percent());
			break;
		}
		bool next = (code == KEY_VOLUMEDOWN) == (mode == READINGKEYS_VOLUME_UP_PREV);
		post_key(next ? GUI_KEY_NEXT : GUI_KEY_PREV);
		break;
	}
	case KEY_POWER:
		power_down = true;
		power_long = false;
		power_since = now_ms();
		break;
	default:
		break;
	}
}

static void handle_release(int code) {
	power_notify_activity();
	switch (code) {
	case KEY_POWER:
		if (power_down) {
			if (!power_long) {
				power_notify_power_button();
			}
			power_down = false;
		}
		break;
	default:
		break;
	}
}

static void power_watch(void) {
	if (power_down && !power_long && now_ms() - power_since >= POWER_LONG_MS) {
		power_long = true;
		powermenu_request_show();
	}
}

static void *input_thread(void *arg) {
	(void)arg;
	struct input_event events[32];
	while (!stop_flag) {
		struct pollfd p = {.fd = fd, .events = POLLIN};
		int ready = poll(&p, 1, 100);
		if (ready > 0 && (p.revents & POLLIN)) {
			ssize_t got = read(fd, events, sizeof(events));
			if (got >= (ssize_t)sizeof(events[0])) {
				int count = (int)(got / (ssize_t)sizeof(events[0]));
				for (int i = 0; i < count; i++) {
					const struct input_event *e = &events[i];
					if (e->type != EV_KEY) continue;
					if (e->value == 1) handle_press(e->code);
					else if (e->value == 0) handle_release(e->code);
				}
			}
		}
		power_watch();
	}
	return NULL;
}

void reader_input_grab(bool on) {
	if (!on) {
		reader_input_release();
		return;
	}
	if (thread_started) return;
	fd = open(KEYS_NODE, O_RDONLY | O_NONBLOCK);
	if (fd < 0) {
		printf("books: %s: %s\n", KEYS_NODE, strerror(errno));
		return;
	}
	if (ioctl(fd, EVIOCGRAB, 1) != 0) {
		printf("books: %s: cannot grab keys: %s\n", KEYS_NODE, strerror(errno));
		close(fd);
		fd = -1;
		return;
	}
	stop_flag = false;
	running = true;
	power_down = power_long = false;
	if (pthread_create(&thread, NULL, input_thread, NULL) != 0) {
		running = false;
		ioctl(fd, EVIOCGRAB, 0);
		close(fd);
		fd = -1;
		return;
	}
	thread_started = true;
}

void reader_input_release(void) {
	if (!thread_started) return;
	stop_flag = true;
	pthread_join(thread, NULL);
	thread_started = false;
	running = false;
	if (fd >= 0) {
		ioctl(fd, EVIOCGRAB, 0);
		close(fd);
		fd = -1;
	}
}

#endif
