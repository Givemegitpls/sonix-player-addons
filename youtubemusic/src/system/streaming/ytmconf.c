// Source: original for the youtubemusic addon, following the layout of
// addons/qobuz/src/system/streaming/qobuzconf.{h,c}; GPL-3.0.
#include "ytmconf.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "common/store.h"

#define CONF_DIR_MAX 512
#define SESSION_VALUE_MAX 4096

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char addon_dir[CONF_DIR_MAX];
static char sd_root_path[CONF_DIR_MAX];
static store_t settings;
static bool settings_loaded;

static void settings_path(char *out, size_t size) {
	if (!addon_dir[0]) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "%s/settings.ini", addon_dir);
}

static void session_path(char *out, size_t size) {
	if (!addon_dir[0]) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "%s/session.ini", addon_dir);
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

void ytmconf_reload(void) {
	pthread_mutex_lock(&lock);
	load_locked();
	pthread_mutex_unlock(&lock);
}

void ytmconf_init(const char *dir, const char *sd_root) {
	pthread_mutex_lock(&lock);
	snprintf(addon_dir, sizeof(addon_dir), "%s", dir ? dir : "");
	snprintf(sd_root_path, sizeof(sd_root_path), "%s", sd_root ? sd_root : "");
	load_locked();
	pthread_mutex_unlock(&lock);
}

void ytmconf_get(const char *key, const char *fallback, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	pthread_mutex_lock(&lock);
	const char *value = settings_loaded ? store_get(&settings, key) : "";
	snprintf(out, size, "%s", value && value[0] ? value : (fallback ? fallback : ""));
	pthread_mutex_unlock(&lock);
}

int ytmconf_get_int(const char *key, int fallback) {
	pthread_mutex_lock(&lock);
	int value = settings_loaded ? store_get_int(&settings, key, fallback) : fallback;
	pthread_mutex_unlock(&lock);
	return value;
}

static void save_settings_locked(void) {
	if (!addon_dir[0]) {
		return;
	}
	if (store_save(&settings)) {
		settings_loaded = true;
	}
}

void ytmconf_set(const char *key, const char *value) {
	pthread_mutex_lock(&lock);
	if (addon_dir[0]) {
		if (!settings_loaded) {
			char path[CONF_DIR_MAX + 32];
			settings_path(path, sizeof(path));
			store_init(&settings, path);
			store_load(&settings);
			settings_loaded = true;
		}
		store_set(&settings, key, value ? value : "");
		save_settings_locked();
	}
	pthread_mutex_unlock(&lock);
}

void ytmconf_set_int(const char *key, int value) {
	pthread_mutex_lock(&lock);
	if (addon_dir[0]) {
		if (!settings_loaded) {
			char path[CONF_DIR_MAX + 32];
			settings_path(path, sizeof(path));
			store_init(&settings, path);
			store_load(&settings);
			settings_loaded = true;
		}
		store_set_int(&settings, key, value);
		save_settings_locked();
	}
	pthread_mutex_unlock(&lock);
}

void ytmconf_client_id(char *out, size_t size) { ytmconf_get("client_id", "", out, size); }
void ytmconf_client_secret(char *out, size_t size) { ytmconf_get("client_secret", "", out, size); }
void ytmconf_redirect_uri(char *out, size_t size) { ytmconf_get("redirect_uri", "", out, size); }

static void strip_newline(char *s) {
	char *nl = strpbrk(s, "\r\n");
	if (nl) {
		*nl = '\0';
	}
}

void ytmconf_session_load(char *access, size_t access_size, char *refresh, size_t refresh_size, long *expires_at,
						  char *user, size_t user_size) {
	if (access && access_size) access[0] = '\0';
	if (refresh && refresh_size) refresh[0] = '\0';
	if (user && user_size) user[0] = '\0';
	if (expires_at) *expires_at = 0;

	char path[CONF_DIR_MAX + 32];
	pthread_mutex_lock(&lock);
	session_path(path, sizeof(path));
	pthread_mutex_unlock(&lock);
	if (!path[0]) {
		return;
	}
	FILE *f = fopen(path, "r");
	if (!f) {
		return;
	}
	char line[SESSION_VALUE_MAX];
	while (fgets(line, sizeof(line), f)) {
		strip_newline(line);
		char *eq = strchr(line, '=');
		if (!eq) {
			continue;
		}
		*eq = '\0';
		const char *value = eq + 1;
		if (strcmp(line, "access_token") == 0 && access && access_size) {
			snprintf(access, access_size, "%s", value);
		} else if (strcmp(line, "refresh_token") == 0 && refresh && refresh_size) {
			snprintf(refresh, refresh_size, "%s", value);
		} else if (strcmp(line, "expires_at") == 0 && expires_at) {
			*expires_at = strtol(value, NULL, 10);
		} else if (strcmp(line, "user") == 0 && user && user_size) {
			snprintf(user, user_size, "%s", value);
		}
	}
	memset(line, 0, sizeof(line));
	fclose(f);
}

bool ytmconf_session_save(const char *access, const char *refresh, long expires_at, const char *user) {
	char path[CONF_DIR_MAX + 32], tmp[CONF_DIR_MAX + 64];
	pthread_mutex_lock(&lock);
	session_path(path, sizeof(path));
	pthread_mutex_unlock(&lock);
	if (!path[0]) {
		return false;
	}
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f) {
		return false;
	}
	if (fchmod(fileno(f), 0600) != 0) {
		fclose(f);
		remove(tmp);
		return false;
	}
	bool wrote = fprintf(f, "access_token=%s\nrefresh_token=%s\nexpires_at=%ld\nuser=%s\n",
						 access ? access : "", refresh ? refresh : "", expires_at, user ? user : "") > 0;
	bool closed = fclose(f) == 0;
	if (!wrote || !closed || rename(tmp, path) != 0) {
		remove(tmp);
		return false;
	}
	return true;
}
