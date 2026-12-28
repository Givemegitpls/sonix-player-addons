// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// bookstore rewritten for the books addon: state.ini under the addon folder,
// atomic tmp+rename writes, hex values.
#include "src/system/ebook/bookstore.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Flat key/value store for the books addon. Keys are section + "|" + key and
// the value is hex encoded on disk, so a path or a bookmark note can hold any
// byte. Writes go to a temporary file and rename over the old one: the card can
// be pulled or power lost at any moment.
//
// Source: derived from the player's config_store interface used by
// lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// rewritten for the addon store rules in this repository (state.ini under the
// addon folder, atomic tmp+rename, bounded values).

#define BOOKSTORE_KEY_MAX 160
#define BOOKSTORE_VALUE_MAX 8192

typedef struct {
	char *name;
	char *value;
} entry_t;

struct config_store {
	char path[512];
	entry_t *entries;
	int count;
	int cap;
	const char *last;
};

static struct config_store ebook_store;
static char addon_dir[512];

void books_set_addon_dir(const char *dir) {
	if (dir && strlen(dir) < sizeof(addon_dir)) snprintf(addon_dir, sizeof(addon_dir), "%s", dir);
	else addon_dir[0] = 0;
}
const char *books_addon_dir(void) { return addon_dir; }

static bool valid_part(const char *s) {
	if (!s || !s[0]) return false;
	for (const char *p = s; *p; p++) {
		if ((unsigned char)*p < 32 || *p == '|' || *p == '=' || *p == '\n' || *p == '\r') return false;
	}
	return true;
}

static bool make_name(const char *section, const char *key, char *out, size_t size) {
	if (!valid_part(section) || !valid_part(key)) return false;
	int n = snprintf(out, size, "%s|%s", section, key);
	return n > 0 && (size_t)n < size;
}

static int find_entry(const config_store_t *s, const char *name) {
	for (int i = 0; i < s->count; i++) {
		if (strcmp(s->entries[i].name, name) == 0) return i;
	}
	return -1;
}

static void free_entries(struct config_store *s) {
	for (int i = 0; i < s->count; i++) {
		free(s->entries[i].name);
		free(s->entries[i].value);
	}
	free(s->entries);
	s->entries = NULL;
	s->count = s->cap = 0;
}

static int hexval(int c) {
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static char *hex_encode(const char *text) {
	static const char hex[] = "0123456789abcdef";
	size_t n = strlen(text);
	char *out = malloc(n * 2 + 1);
	if (!out) return NULL;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)text[i];
		out[i * 2] = hex[c >> 4];
		out[i * 2 + 1] = hex[c & 15];
	}
	out[n * 2] = 0;
	return out;
}

static char *hex_decode(const char *text) {
	size_t n = strlen(text);
	if (n % 2) return NULL;
	char *out = malloc(n / 2 + 1);
	if (!out) return NULL;
	for (size_t i = 0; i < n; i += 2) {
		int a = hexval((unsigned char)text[i]), b = hexval((unsigned char)text[i + 1]);
		if (a < 0 || b < 0) { free(out); return NULL; }
		out[i / 2] = (char)((a << 4) | b);
	}
	out[n / 2] = 0;
	return out;
}

static bool set_raw(struct config_store *s, const char *name, const char *value) {
	int at = find_entry(s, name);
	if (!value || !value[0]) {
		if (at < 0) return true;
		free(s->entries[at].name);
		free(s->entries[at].value);
		s->entries[at] = s->entries[--s->count];
		return true;
	}
	if (strlen(value) > BOOKSTORE_VALUE_MAX) return false;
	char *copy = strdup(value);
	if (!copy) return false;
	if (at >= 0) {
		free(s->entries[at].value);
		s->entries[at].value = copy;
		return true;
	}
	if (s->count == s->cap) {
		int want = s->cap ? s->cap * 2 : 64;
		entry_t *bigger = realloc(s->entries, (size_t)want * sizeof(*bigger));
		if (!bigger) { free(copy); return false; }
		s->entries = bigger;
		s->cap = want;
	}
	s->entries[s->count].name = strdup(name);
	if (!s->entries[s->count].name) { free(copy); return false; }
	s->entries[s->count].value = copy;
	s->count++;
	return true;
}

config_store_t *config_ebook_store(void) { return &ebook_store; }

bool config_store_init(config_store_t *store, const char *path) {
	if (!store || !path || !path[0] || strlen(path) >= sizeof(store->path)) return false;
	free_entries(store);
	snprintf(store->path, sizeof(store->path), "%s", path);
	store->last = NULL;

	FILE *f = fopen(path, "r");
	if (!f) return errno == ENOENT;
	char line[BOOKSTORE_VALUE_MAX * 2 + BOOKSTORE_KEY_MAX + 8];
	while (fgets(line, sizeof(line), f)) {
		size_t n = strlen(line);
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
		if (!line[0] || line[0] == '#') continue;
		char *eq = strchr(line, '=');
		if (!eq || eq == line) continue;
		*eq++ = 0;
		if (!valid_part(line)) continue;
		char *path_key = line;
		// section|key
		char *bar = strchr(path_key, '|');
		if (!bar || bar == path_key || !bar[1]) continue;
		char *value = hex_decode(eq);
		if (!value) continue;
		if (!set_raw(store, path_key, value)) { free(value); break; }
		free(value);
	}
	fclose(f);
	return true;
}

const char *config_store_path(const config_store_t *store) {
	return store && store->path[0] ? store->path : NULL;
}

const char *config_store_get(config_store_t *store, const char *section, const char *key, const char *fallback) {
	if (!store) return fallback ? fallback : "";
	char name[BOOKSTORE_KEY_MAX];
	if (!make_name(section, key, name, sizeof(name))) return fallback ? fallback : "";
	int at = find_entry(store, name);
	return at >= 0 ? store->entries[at].value : (fallback ? fallback : "");
}

long config_store_get_int(config_store_t *store, const char *section, const char *key, long fallback) {
	const char *text = config_store_get(store, section, key, NULL);
	if (!text || !text[0]) return fallback;
	char *end = NULL;
	errno = 0;
	long value = strtol(text, &end, 10);
	return (errno || !end || *end) ? fallback : value;
}

void config_store_set(config_store_t *store, const char *section, const char *key, const char *value) {
	if (!store) return;
	char name[BOOKSTORE_KEY_MAX];
	if (!make_name(section, key, name, sizeof(name))) return;
	// Copy before changing the entry: callers may pass a pointer returned by
	// config_store_get() for the same key.
	char *copy = value && value[0] ? strdup(value) : NULL;
	if (value && value[0] && !copy) return;
	set_raw(store, name, copy ? copy : "");
	free(copy);
}

void config_store_set_int(config_store_t *store, const char *section, const char *key, long value) {
	char text[32];
	snprintf(text, sizeof(text), "%ld", value);
	config_store_set(store, section, key, text);
}

bool config_store_save(config_store_t *store) {
	if (!store || !store->path[0]) return false;
	char tmp[560];
	snprintf(tmp, sizeof(tmp), "%s.tmp", store->path);
	FILE *f = fopen(tmp, "w");
	if (!f) return false;
	bool ok = true;
	for (int i = 0; ok && i < store->count; i++) {
		char *value = hex_encode(store->entries[i].value);
		if (!value) { ok = false; break; }
		if (fprintf(f, "%s=%s\n", store->entries[i].name, value) < 0) ok = false;
		free(value);
	}
	if (ok && fflush(f) != 0) ok = false;
	if (ok && fsync(fileno(f)) != 0) ok = false;
	if (fclose(f) != 0) ok = false;
	if (!ok || rename(tmp, store->path) != 0) {
		unlink(tmp);
		return false;
	}
	return true;
}

config_apply_result_t config_store_apply(config_store_t *store, const char *section,
	const config_change_t *changes, unsigned count) {
	if (!store || !changes) return CONFIG_APPLY_INVALID;
	// Validate before touching memory.
	for (unsigned i = 0; i < count; i++) {
		if (!valid_part(changes[i].key)) return CONFIG_APPLY_INVALID;
		if (changes[i].value && strlen(changes[i].value) > BOOKSTORE_VALUE_MAX) return CONFIG_APPLY_FULL;
	}
	// Snapshot for rollback if the write fails.
	struct config_store backup = {0};
	snprintf(backup.path, sizeof(backup.path), "%s", store->path);
	backup.cap = store->count ? store->count : 1;
	backup.entries = calloc((size_t)backup.cap, sizeof(*backup.entries));
	if (!backup.entries) return CONFIG_APPLY_MEMORY;
	for (int i = 0; i < store->count; i++) {
		backup.entries[i].name = strdup(store->entries[i].name);
		backup.entries[i].value = strdup(store->entries[i].value);
		if (!backup.entries[i].name || !backup.entries[i].value) {
			backup.count = i;
			free_entries(&backup);
			return CONFIG_APPLY_MEMORY;
		}
		backup.count = i + 1;
	}
	for (unsigned i = 0; i < count; i++) {
		char name[BOOKSTORE_KEY_MAX];
		if (!make_name(section, changes[i].key, name, sizeof(name)) ||
			!set_raw(store, name, changes[i].value ? changes[i].value : "")) {
			free_entries(store);
			*store = backup;
			return CONFIG_APPLY_MEMORY;
		}
	}
	if (!config_store_save(store)) {
		free_entries(store);
		*store = backup;
		return CONFIG_APPLY_IO;
	}
	free_entries(&backup);
	return CONFIG_APPLY_OK;
}
