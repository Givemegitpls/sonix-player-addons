// Source: Drane22/Ribbon-UI, branch main, commit 8924aee684; adapted for arcade addon:
// common/store-backed replacement for the player's config_* functions.
#include "arcade_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/store.h"

static store_t store;
static bool ready;

// Word's statistics and daily counters: 15 values kept as a comma-separated
// list in one physical key (word_stats), leaving room for the other keys in
// common/store's 32-key table.
static const char *const WORD_STAT_KEYS[] = {
	"played", "wins", "completed", "last_win_day", "streak", "max_streak",
	"series_fewest", "series_guesses", "series_wins",
	"dist_1", "dist_2", "dist_3", "dist_4", "dist_5", "dist_6",
};
#define WORD_STAT_COUNT ((int)(sizeof(WORD_STAT_KEYS) / sizeof(WORD_STAT_KEYS[0])))

// Rotating buffers for values formatted out of the packed word_stats key.
static char packed_ring[4][32];
static int packed_ring_next;

static int word_stat_index(const char *key) {
	if (!key) {
		return -1;
	}
	for (int i = 0; i < WORD_STAT_COUNT; i++) {
		if (strcmp(WORD_STAT_KEYS[i], key) == 0) {
			return i;
		}
	}
	return -1;
}

static void physical_key(const char *section, const char *key, char *out, size_t size) {
	snprintf(out, size, "%s_%s", section && section[0] ? section : "arcade", key ? key : "");
}

static void word_stats_load(long values[WORD_STAT_COUNT]) {
	for (int i = 0; i < WORD_STAT_COUNT; i++) {
		values[i] = 0;
	}
	const char *packed = store_get(&store, "word_stats");
	if (!packed || !packed[0]) {
		return;
	}
	const char *p = packed;
	for (int i = 0; i < WORD_STAT_COUNT && *p; i++) {
		char *end = NULL;
		values[i] = strtol(p, &end, 10);
		if (end == p) {
			break;
		}
		p = end;
		if (*p == ',') {
			p++;
		}
	}
}

static void word_stats_store(const long values[WORD_STAT_COUNT]) {
	char packed[STORE_VALUE_MAX];
	size_t pos = 0;
	packed[0] = '\0';
	for (int i = 0; i < WORD_STAT_COUNT; i++) {
		int n = snprintf(packed + pos, sizeof(packed) - pos, "%s%ld", i ? "," : "", values[i]);
		if (n < 0 || (size_t)n >= sizeof(packed) - pos) {
			break;
		}
		pos += (size_t)n;
	}
	store_set(&store, "word_stats", packed);
}

void arcade_config_init(const char *addon_dir) {
	char path[STORE_PATH_MAX];
	snprintf(path, sizeof(path), "%s/settings.ini", addon_dir && addon_dir[0] ? addon_dir : ".");
	store_init(&store, path);
	store_load(&store);
	ready = true;
}

const char *arcade_cfg_get(const char *section, const char *key, const char *fallback) {
	if (!fallback) {
		fallback = "";
	}
	if (!ready) {
		return fallback;
	}
	int stat = (section && strcmp(section, "word") == 0) ? word_stat_index(key) : -1;
	if (stat >= 0) {
		long values[WORD_STAT_COUNT];
		word_stats_load(values);
		char *buf = packed_ring[packed_ring_next++ & 3];
		snprintf(buf, sizeof(packed_ring[0]), "%ld", values[stat]);
		return buf;
	}
	char name[STORE_KEY_MAX];
	physical_key(section, key, name, sizeof(name));
	const char *value = store_get(&store, name);
	return value && value[0] ? value : fallback;
}

int arcade_cfg_get_int(const char *section, const char *key, int fallback) {
	if (!ready) {
		return fallback;
	}
	int stat = (section && strcmp(section, "word") == 0) ? word_stat_index(key) : -1;
	if (stat >= 0) {
		const char *packed = store_get(&store, "word_stats");
		if (!packed || !packed[0]) {
			return fallback;
		}
		long values[WORD_STAT_COUNT];
		word_stats_load(values);
		return (int)values[stat];
	}
	char name[STORE_KEY_MAX];
	physical_key(section, key, name, sizeof(name));
	if (!store_get(&store, name)[0]) {
		return fallback;
	}
	return store_get_int(&store, name, fallback);
}

bool arcade_cfg_get_bool(const char *section, const char *key, bool fallback) {
	if (!ready) {
		return fallback;
	}
	char name[STORE_KEY_MAX];
	physical_key(section, key, name, sizeof(name));
	const char *value = store_get(&store, name);
	if (!value || !value[0]) {
		return fallback;
	}
	return strcmp(value, "1") == 0 || strcmp(value, "true") == 0 || strcmp(value, "yes") == 0 ||
		   strcmp(value, "on") == 0;
}

void arcade_cfg_set(const char *section, const char *key, const char *value) {
	if (!ready) {
		return;
	}
	if (!value) {
		value = "";
	}
	int stat = (section && strcmp(section, "word") == 0) ? word_stat_index(key) : -1;
	if (stat >= 0) {
		long values[WORD_STAT_COUNT];
		word_stats_load(values);
		values[stat] = strtol(value, NULL, 10);
		word_stats_store(values);
		return;
	}
	char name[STORE_KEY_MAX];
	physical_key(section, key, name, sizeof(name));
	store_set(&store, name, value);
}

void arcade_cfg_set_int(const char *section, const char *key, long value) {
	if (!ready) {
		return;
	}
	int stat = (section && strcmp(section, "word") == 0) ? word_stat_index(key) : -1;
	if (stat >= 0) {
		long values[WORD_STAT_COUNT];
		word_stats_load(values);
		values[stat] = value;
		word_stats_store(values);
		return;
	}
	char name[STORE_KEY_MAX];
	physical_key(section, key, name, sizeof(name));
	char text[24];
	snprintf(text, sizeof(text), "%ld", value);
	store_set(&store, name, text);
}

void arcade_cfg_set_bool(const char *section, const char *key, bool value) {
	if (!ready) {
		return;
	}
	char name[STORE_KEY_MAX];
	physical_key(section, key, name, sizeof(name));
	store_set(&store, name, value ? "1" : "0");
}

void arcade_cfg_save(void) {
	if (!ready) {
		return;
	}
	store_save(&store);
}
