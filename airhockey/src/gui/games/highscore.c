// Source: Simplyph0/sonix-plus, branch main, commit 4b7dce0e3c717612b6f92baced13be47bcdd1e17; adapted for airhockey: addon entry/stop, plain English strings without tr(), SC() layout scaling, card settings via common/store, timer/worker cleanup.
#include "highscore.h"

#include <stdio.h>

#include "common/store.h"

// One flat settings file beside the addon, shared by the scores and the small
// per-game settings (sound, level). Everything runs on the UI thread.
static store_t store;
static bool ready;

void highscore_init(const char *addon_dir) {
	char path[STORE_PATH_MAX];
	snprintf(path, sizeof(path), "%s/settings.ini", addon_dir && addon_dir[0] ? addon_dir : "");
	store_init(&store, path);
	store_load(&store); // false on a fresh card, which is not an error
	ready = true;
}

long highscore_get(const char *name) {
	if (!ready || !name) {
		return 0;
	}
	return store_get_int(&store, name, 0);
}

long highscore_get_or(const char *name, long fallback) {
	if (!ready || !name) {
		return fallback;
	}
	return store_get_int(&store, name, (int)fallback);
}

void highscore_set(const char *name, long value) {
	if (!ready || !name) {
		return;
	}
	store_set_int(&store, name, (int)value);
	store_save(&store);
}

bool highscore_submit(const char *name, long value, bool lower_is_better) {
	long old = highscore_get(name);
	bool better = lower_is_better ? (old == 0 || value < old) : value > old;
	if (better && value > 0) {
		highscore_set(name, value);
		return true;
	}
	return false;
}
