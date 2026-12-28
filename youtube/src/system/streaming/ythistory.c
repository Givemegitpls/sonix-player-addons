// Source: original for the youtube addon (GPL-3.0).
//
// File format (<card>/Addons/youtube/history.dat), UTF-8/byte safe:
//
//   # youtube addon history v1
//   P<TAB><percent-encoded video id><TAB><percent-encoded title><TAB><percent-encoded channel><TAB><duration>
//   S<TAB><percent-encoded query>
//
// Lines are ordered newest first inside each kind. Every field is
// percent-encoded for all bytes outside [A-Za-z0-9._~-], so tabs, newlines,
// CR, '%' and arbitrary UTF-8 bytes round-trip without breaking the delimiter.
// Unknown/malformed/truncated lines (including a trailing line without '\n')
// are ignored; valid lines up to YT_HISTORY_MAX per kind are kept, deduped.
#include "ythistory.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HISTORY_FILE "history.dat"
#define HISTORY_DIR_MAX 512
#define HISTORY_LINE_MAX 2048

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char history_path[HISTORY_DIR_MAX + 32];
static yt_history_played_t played[YT_HISTORY_MAX];
static int played_count;
static char searches[YT_HISTORY_MAX][YT_HISTORY_QUERY_MAX];
static int search_count;

// ---------------------------------------------------------------------------
// percent encoding (all bytes, not just UTF-8 code points)
// ---------------------------------------------------------------------------

static bool field_safe(unsigned char c) {
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
		   c == '.' || c == '~';
}

static int hex_value(int c) {
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

static void encode_field(const char *in, char *out, size_t size) {
	static const char HEX[] = "0123456789ABCDEF";
	if (!out || size == 0) {
		return;
	}
	size_t n = 0;
	for (const unsigned char *p = (const unsigned char *)(in ? in : ""); *p; p++) {
		unsigned char c = *p;
		if (field_safe(c)) {
			if (n + 1 >= size) {
				break;
			}
			out[n++] = (char)c;
		} else {
			if (n + 3 >= size) {
				break;
			}
			out[n++] = '%';
			out[n++] = HEX[c >> 4];
			out[n++] = HEX[c & 0x0f];
		}
	}
	out[n] = '\0';
}

static bool decode_field(const char *in, char *out, size_t size) {
	if (!out || size == 0) {
		return false;
	}
	out[0] = '\0';
	if (!in) {
		return true;
	}
	size_t n = 0;
	for (const char *p = in; *p;) {
		unsigned char c = (unsigned char)*p++;
		if (c == '%') {
			if (!p[0] || !p[1]) {
				return false;
			}
			int hi = hex_value((unsigned char)p[0]);
			int lo = hex_value((unsigned char)p[1]);
			if (hi < 0 || lo < 0) {
				return false;
			}
			c = (unsigned char)((hi << 4) | lo);
			p += 2;
			if (c == 0) {
				return false; // NUL cannot be carried in a C string field
			}
		}
		if (n + 1 >= size) {
			return false; // field longer than its struct slot: bad line
		}
		out[n++] = (char)c;
	}
	out[n] = '\0';
	return true;
}

// ---------------------------------------------------------------------------
// query trimming
// ---------------------------------------------------------------------------

void ythistory_trim_query(const char *in, char *out, size_t size) {
	if (!out || size == 0) {
		return;
	}
	const char *s = in ? in : "";
	while (*s && isspace((unsigned char)*s)) {
		s++;
	}
	size_t len = strlen(s);
	while (len > 0 && isspace((unsigned char)s[len - 1])) {
		len--;
	}
	size_t limit = size - 1;
	if (limit > YT_HISTORY_QUERY_MAX - 1) {
		limit = YT_HISTORY_QUERY_MAX - 1;
	}
	if (len > limit) {
		len = limit;
		while (len > 0 && isspace((unsigned char)s[len - 1])) {
			len--;
		}
	}
	memcpy(out, s, len);
	out[len] = '\0';
}

// ---------------------------------------------------------------------------
// persistence
// ---------------------------------------------------------------------------

const char *ythistory_path(void) { return history_path; }

static bool played_has(const char *id) {
	for (int i = 0; i < played_count; i++) {
		if (strcmp(played[i].id, id) == 0) {
			return true;
		}
	}
	return false;
}

static int search_find(const char *query) {
	for (int i = 0; i < search_count; i++) {
		if (strcmp(searches[i], query) == 0) {
			return i;
		}
	}
	return -1;
}

static void insert_played_front(const yt_history_played_t *entry) {
	int existing = -1;
	for (int i = 0; i < played_count; i++) {
		if (strcmp(played[i].id, entry->id) == 0) {
			existing = i;
			break;
		}
	}
	if (existing >= 0) {
		for (int i = existing; i > 0; i--) {
			played[i] = played[i - 1];
		}
		played[0] = *entry;
		return;
	}
	if (played_count < YT_HISTORY_MAX) {
		played_count++;
	}
	for (int i = played_count - 1; i > 0; i--) {
		played[i] = played[i - 1];
	}
	played[0] = *entry;
}

static bool insert_search_front(const char *query) {
	int existing = search_find(query);
	if (existing >= 0) {
		char saved[YT_HISTORY_QUERY_MAX];
		memcpy(saved, searches[existing], sizeof(saved));
		saved[sizeof(saved) - 1] = '\0';
		for (int i = existing; i > 0; i--) {
			memcpy(searches[i], searches[i - 1], sizeof(searches[0]));
		}
		snprintf(searches[0], sizeof(searches[0]), "%s", saved);
		return true;
	}
	if (search_count < YT_HISTORY_MAX) {
		search_count++;
	}
	for (int i = search_count - 1; i > 0; i--) {
		memcpy(searches[i], searches[i - 1], sizeof(searches[0]));
	}
	snprintf(searches[0], sizeof(searches[0]), "%s", query);
	return true;
}

// Parses one complete line (newline already stripped) into the arrays.
static void parse_line(char *line) {
	if (!line || !line[0] || line[0] == '#') {
		return;
	}
	char *fields[6];
	int nf = 0;
	char *p = line;
	while (nf < 6) {
		fields[nf++] = p;
		char *tab = strchr(p, '\t');
		if (!tab) {
			break;
		}
		*tab = '\0';
		p = tab + 1;
	}
	if (nf < 2) {
		return;
	}
	if (strcmp(fields[0], "P") == 0) {
		if (nf != 5 || played_count >= YT_HISTORY_MAX) {
			return;
		}
		yt_history_played_t entry;
		memset(&entry, 0, sizeof(entry));
		if (!decode_field(fields[1], entry.id, sizeof(entry.id)) || !entry.id[0]) {
			return;
		}
		if (!decode_field(fields[2], entry.title, sizeof(entry.title)) ||
			!decode_field(fields[3], entry.channel, sizeof(entry.channel))) {
			return;
		}
		const char *dur = fields[4];
		if (!dur[0]) {
			return;
		}
		for (const char *d = dur; *d; d++) {
			if (!isdigit((unsigned char)*d)) {
				return;
			}
		}
		long value = strtol(dur, NULL, 10);
		if (value < 0 || value > 1000000000L) {
			return;
		}
		entry.duration = (int)value;
		if (played_has(entry.id)) {
			return; // keep the newest (first) occurrence
		}
		// File order is already newest first: append, do not insert at front.
		played[played_count++] = entry;
	} else if (strcmp(fields[0], "S") == 0) {
		if (nf != 2 || search_count >= YT_HISTORY_MAX) {
			return;
		}
		char query[YT_HISTORY_QUERY_MAX];
		if (!decode_field(fields[1], query, sizeof(query))) {
			return;
		}
		char trimmed[YT_HISTORY_QUERY_MAX];
		ythistory_trim_query(query, trimmed, sizeof(trimmed));
		if (!trimmed[0] || search_find(trimmed) >= 0) {
			return;
		}
		snprintf(searches[search_count++], sizeof(searches[0]), "%s", trimmed);
	}
}

static void load_locked(void) {
	played_count = 0;
	search_count = 0;
	memset(played, 0, sizeof(played));
	memset(searches, 0, sizeof(searches));
	if (!history_path[0]) {
		return;
	}
	FILE *f = fopen(history_path, "rb");
	if (!f) {
		return;
	}
	char line[HISTORY_LINE_MAX];
	while (fgets(line, sizeof(line), f)) {
		size_t len = strlen(line);
		if (len == 0 || line[len - 1] != '\n') {
			// Truncated last line or an over-long corrupt line: discard the
			// rest of the physical line and carry on with the next one.
			int c;
			while ((c = fgetc(f)) != EOF && c != '\n') {
			}
			continue;
		}
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
			line[--len] = '\0';
		}
		parse_line(line);
	}
	fclose(f);
}

static void save_locked(void) {
	if (!history_path[0]) {
		return;
	}
	char tmp[HISTORY_DIR_MAX + 64];
	snprintf(tmp, sizeof(tmp), "%s.tmp", history_path);
	FILE *f = fopen(tmp, "wb");
	if (!f) {
		fprintf(stderr, "ythistory: cannot write %s: %s\n", tmp, strerror(errno));
		return;
	}
	bool ok = fprintf(f, "# youtube addon history v1\n") > 0;
	// Must hold the widest field: a query (240 bytes) percent-encoded.
	char enc[YT_HISTORY_QUERY_MAX * 3 + 4];
	for (int i = 0; i < played_count && ok; i++) {
		encode_field(played[i].id, enc, sizeof(enc));
		ok = fprintf(f, "P\t%s", enc) > 0;
		if (ok) {
			encode_field(played[i].title, enc, sizeof(enc));
			ok = fprintf(f, "\t%s", enc) > 0;
		}
		if (ok) {
			encode_field(played[i].channel, enc, sizeof(enc));
			ok = fprintf(f, "\t%s", enc) > 0;
		}
		if (ok) {
			ok = fprintf(f, "\t%d\n", played[i].duration > 0 ? played[i].duration : 0) > 0;
		}
	}
	for (int i = 0; i < search_count && ok; i++) {
		encode_field(searches[i], enc, sizeof(enc));
		ok = fprintf(f, "S\t%s\n", enc) > 0;
	}
	if (ok && fflush(f) != 0) {
		ok = false;
	}
	if (ok) {
		// Best effort durability: the card may not support fsync on every FS,
		// so its return does not undo a successfully written temp file.
		(void)fsync(fileno(f));
	}
	if (fclose(f) != 0) {
		ok = false;
	}
	if (!ok || rename(tmp, history_path) != 0) {
		fprintf(stderr, "ythistory: cannot save %s: %s\n", history_path, strerror(errno));
		remove(tmp);
	}
}

// ---------------------------------------------------------------------------
// public API
// ---------------------------------------------------------------------------

void ythistory_init(const char *addon_dir) {
	pthread_mutex_lock(&lock);
	memset(history_path, 0, sizeof(history_path));
	if (addon_dir && addon_dir[0]) {
		snprintf(history_path, sizeof(history_path), "%s/%s", addon_dir, HISTORY_FILE);
	}
	load_locked();
	pthread_mutex_unlock(&lock);
}

void ythistory_forget(void) {
	pthread_mutex_lock(&lock);
	played_count = 0;
	search_count = 0;
	memset(played, 0, sizeof(played));
	memset(searches, 0, sizeof(searches));
	history_path[0] = '\0';
	pthread_mutex_unlock(&lock);
}

int ythistory_played_count(void) {
	pthread_mutex_lock(&lock);
	int count = played_count;
	pthread_mutex_unlock(&lock);
	return count;
}

bool ythistory_played_get(int index, yt_history_played_t *out) {
	if (!out) {
		return false;
	}
	pthread_mutex_lock(&lock);
	bool ok = index >= 0 && index < played_count;
	if (ok) {
		*out = played[index];
	}
	pthread_mutex_unlock(&lock);
	return ok;
}

int ythistory_search_count(void) {
	pthread_mutex_lock(&lock);
	int count = search_count;
	pthread_mutex_unlock(&lock);
	return count;
}

bool ythistory_search_get(int index, char *out, size_t size) {
	if (!out || size == 0) {
		return false;
	}
	out[0] = '\0';
	pthread_mutex_lock(&lock);
	bool ok = index >= 0 && index < search_count;
	if (ok) {
		snprintf(out, size, "%s", searches[index]);
	}
	pthread_mutex_unlock(&lock);
	return ok;
}

bool ythistory_add_played(const char *id, const char *title, const char *channel, int duration) {
	if (!id || !id[0]) {
		return false;
	}
	yt_history_played_t entry;
	memset(&entry, 0, sizeof(entry));
	snprintf(entry.id, sizeof(entry.id), "%s", id);
	snprintf(entry.title, sizeof(entry.title), "%s", title ? title : "");
	snprintf(entry.channel, sizeof(entry.channel), "%s", channel ? channel : "");
	entry.duration = duration > 0 ? duration : 0;

	pthread_mutex_lock(&lock);
	insert_played_front(&entry);
	save_locked();
	pthread_mutex_unlock(&lock);
	return true;
}

bool ythistory_add_search(const char *query) {
	char trimmed[YT_HISTORY_QUERY_MAX];
	ythistory_trim_query(query, trimmed, sizeof(trimmed));
	if (!trimmed[0]) {
		return false;
	}
	pthread_mutex_lock(&lock);
	insert_search_front(trimmed);
	save_locked();
	pthread_mutex_unlock(&lock);
	return true;
}

void ythistory_clear_played(void) {
	pthread_mutex_lock(&lock);
	played_count = 0;
	memset(played, 0, sizeof(played));
	save_locked();
	pthread_mutex_unlock(&lock);
}

void ythistory_clear_search(void) {
	pthread_mutex_lock(&lock);
	search_count = 0;
	memset(searches, 0, sizeof(searches));
	save_locked();
	pthread_mutex_unlock(&lock);
}
