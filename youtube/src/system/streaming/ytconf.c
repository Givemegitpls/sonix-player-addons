// Source: original for the youtube addon, modelled on
// addons/youtubemusic/src/system/streaming/ytmconf.c (which followed
// addons/qobuz/src/system/streaming/qobuzconf.{h,c}); uses common/store. GPL-3.0.
#include "ytconf.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "common/store.h"

#define CONF_DIR_MAX 512

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char addon_dir[CONF_DIR_MAX];
static store_t settings;
static bool settings_loaded;

static void settings_path(char *out, size_t size) {
	if (!addon_dir[0]) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "%s/settings.ini", addon_dir);
}

static void load_locked(void) {
	char path[CONF_DIR_MAX + 32];
	settings_path(path, sizeof(path));
	settings = (store_t){0};
	settings_loaded = false;
	if (!path[0]) {
		return;
	}
	store_init(&settings, path);
	settings_loaded = store_load(&settings);
}

void ytconf_reload(void) {
	pthread_mutex_lock(&lock);
	load_locked();
	pthread_mutex_unlock(&lock);
}

void ytconf_init(const char *dir, const char *sd_root) {
	(void)sd_root;
	pthread_mutex_lock(&lock);
	snprintf(addon_dir, sizeof(addon_dir), "%s", dir ? dir : "");
	load_locked();
	pthread_mutex_unlock(&lock);
}

void ytconf_get(const char *key, const char *fallback, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	pthread_mutex_lock(&lock);
	const char *value = settings_loaded ? store_get(&settings, key) : "";
	snprintf(out, size, "%s", value && value[0] ? value : (fallback ? fallback : ""));
	pthread_mutex_unlock(&lock);
}

int ytconf_get_int(const char *key, int fallback) {
	pthread_mutex_lock(&lock);
	int value = settings_loaded ? store_get_int(&settings, key, fallback) : fallback;
	pthread_mutex_unlock(&lock);
	return value;
}

static void ensure_loaded_locked(void) {
	if (settings_loaded || !addon_dir[0]) {
		return;
	}
	char path[CONF_DIR_MAX + 32];
	settings_path(path, sizeof(path));
	store_init(&settings, path);
	store_load(&settings);
	settings_loaded = true;
}

static void save_locked(void) {
	if (addon_dir[0] && store_save(&settings)) {
		settings_loaded = true;
	}
}

void ytconf_set(const char *key, const char *value) {
	pthread_mutex_lock(&lock);
	if (addon_dir[0]) {
		ensure_loaded_locked();
		store_set(&settings, key, value ? value : "");
		save_locked();
	}
	pthread_mutex_unlock(&lock);
}

void ytconf_set_int(const char *key, int value) {
	pthread_mutex_lock(&lock);
	if (addon_dir[0]) {
		ensure_loaded_locked();
		store_set_int(&settings, key, value);
		save_locked();
	}
	pthread_mutex_unlock(&lock);
}
