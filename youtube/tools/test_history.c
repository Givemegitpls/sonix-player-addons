// Host-side unit tests for the youtube addon's persistent history store
// (ythistory.c): encoding/decoding, dedupe, 20-entry limit, clear, persistence
// and corrupt/truncated input tolerance. Pure C; linked by run_tests.sh.
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "src/system/streaming/ythistory.h"

static int failures;
#define CHECK(cond, msg, ...)                                                                                        \
	do {                                                                                                             \
		if (!(cond)) {                                                                                               \
			fprintf(stderr, "FAIL %s:%d: " msg "\n", __FILE__, __LINE__, ##__VA_ARGS__);                             \
			failures++;                                                                                              \
		} else {                                                                                                     \
			printf("ok   " msg "\n", ##__VA_ARGS__);                                                                 \
		}                                                                                                            \
	} while (0)

static const char *DIR = "/tmp/yt_history_unit";
static char HISTORY[256];

static void reset_dir(void) {
	mkdir(DIR, 0700);
	remove(HISTORY);
	char tmp[300];
	snprintf(tmp, sizeof(tmp), "%s.tmp", HISTORY);
	remove(tmp);
}

static long file_size(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static char *read_file(const char *path, size_t *len) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = calloc(1, (size_t)n + 1);
	if (buf) {
		size_t got = fread(buf, 1, (size_t)n, f);
		buf[got] = '\0';
		if (len) *len = got;
	}
	fclose(f);
	return buf;
}

static void write_text(const char *path, const char *text) {
	FILE *f = fopen(path, "wb");
	if (f) {
		fwrite(text, 1, strlen(text), f);
		fclose(f);
	}
}

static void test_played_limit_dedupe(void) {
	reset_dir();
	ythistory_init(DIR);
	CHECK(ythistory_played_count() == 0 && ythistory_search_count() == 0, "fresh history is empty");
	CHECK(strstr(ythistory_path(), "history.dat") != NULL, "history path names history.dat");

	char id[32], title[64], channel[64];
	for (int i = 1; i <= 25; i++) {
		snprintf(id, sizeof(id), "vid%05d", i);
		snprintf(title, sizeof(title), "Title %d", i);
		snprintf(channel, sizeof(channel), "Channel %d", i);
		CHECK(ythistory_add_played(id, title, channel, i * 10), "add played %d", i);
	}
	CHECK(ythistory_played_count() == YT_HISTORY_MAX, "played capped at 20 (%d)", ythistory_played_count());
	yt_history_played_t e;
	CHECK(ythistory_played_get(0, &e) && strcmp(e.id, "vid00025") == 0, "newest played is first (%s)", e.id);
	CHECK(ythistory_played_get(19, &e) && strcmp(e.id, "vid00006") == 0, "only 20 newest kept (%s)", e.id);
	CHECK(e.duration == 60, "duration persisted in memory (%d)", e.duration);

	// Bump an existing entry: moves to front, no duplicate, count unchanged.
	CHECK(ythistory_add_played("vid00010", "Bumped title", "Bumped channel", 999), "bump existing played");
	CHECK(ythistory_played_count() == 20, "bump keeps count 20");
	CHECK(ythistory_played_get(0, &e) && strcmp(e.id, "vid00010") == 0, "bumped entry at front (%s)", e.id);
	int seen = 0;
	for (int i = 0; i < ythistory_played_count(); i++) {
		yt_history_played_t x;
		ythistory_played_get(i, &x);
		if (strcmp(x.id, "vid00010") == 0) seen++;
	}
	CHECK(seen == 1, "bumped entry appears once (%d)", seen);
	CHECK(ythistory_played_get(19, &e) && strcmp(e.id, "vid00006") == 0, "bump keeps 20 newest (%s)", e.id);

	// New entry drops the oldest.
	CHECK(ythistory_add_played("vid00026", "T26", "C26", 5), "add 26th");
	CHECK(ythistory_played_count() == 20, "count stays 20 after 26th");
	CHECK(ythistory_played_get(0, &e) && strcmp(e.id, "vid00026") == 0, "26th at front");
	CHECK(ythistory_played_get(19, &e) && strcmp(e.id, "vid00007") == 0, "oldest dropped (%s)", e.id);

	// Reload from file: same order and fields, no temp file left.
	CHECK(access(HISTORY, R_OK) == 0, "history.dat exists after saves");
	char tmp[300];
	snprintf(tmp, sizeof(tmp), "%s.tmp", HISTORY);
	CHECK(access(tmp, F_OK) != 0, "no history.dat.tmp left behind");
	ythistory_init(DIR);
	CHECK(ythistory_played_count() == 20, "reload keeps 20 (%d)", ythistory_played_count());
	CHECK(ythistory_played_get(0, &e) && strcmp(e.id, "vid00026") == 0, "reload newest first");
	CHECK(ythistory_played_get(1, &e) && strcmp(e.id, "vid00010") == 0 && e.duration == 999, "reload bumped entry");
	ythistory_forget();
}

static void test_encoding(void) {
	reset_dir();
	ythistory_init(DIR);
	const char *title = "A\tB\nC\rD%20 \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xE6\x97\xA5\xE6\x9C\xAC";
	const char *channel = "Chan\tline\r\n\xD0\x9A\xD0\xB0\xD0\xBD\xD0\xB0\xD0\xBB 100%";
	CHECK(ythistory_add_played("vidSpecial1", title, channel, 321), "add special-char played");
	size_t n = 0;
	char *file = read_file(HISTORY, &n);
	CHECK(file != NULL, "special history file readable");
	if (file) {
		CHECK(strstr(file, "P\tvidSpecial1\t") != NULL, "played line uses delimiters");
		CHECK(strstr(file, "%09") != NULL && strstr(file, "%0A") != NULL, "tabs/newlines percent-encoded");
		CHECK(strstr(file, "A\tB") == NULL && strstr(file, "A\nB") == NULL, "no raw delimiter/newline in title");
		// Only header newline and the P line newline.
		int lines = 0;
		for (size_t i = 0; i < n; i++) {
			if (file[i] == '\n') lines++;
		}
		CHECK(lines == 2, "encoded title/channel did not add lines (%d)", lines);
		free(file);
	}
	ythistory_init(DIR); // reload from file
	yt_history_played_t e;
	CHECK(ythistory_played_get(0, &e) && strcmp(e.id, "vidSpecial1") == 0, "special played id roundtrip");
	CHECK(strcmp(e.title, title) == 0, "special title roundtrip");
	CHECK(strcmp(e.channel, channel) == 0, "special channel roundtrip");
	CHECK(e.duration == 321, "special duration roundtrip");

	// Long query near the maximum, percent-encoded past the title buffer size.
	ythistory_clear_search();
	char longq[YT_HISTORY_QUERY_MAX + 20];
	for (int i = 0; i < YT_HISTORY_QUERY_MAX + 10; i++) {
		longq[i] = (i % 3 == 0) ? '\xD0' : (i % 3 == 1 ? '\x9F' : 'x');
	}
	longq[YT_HISTORY_QUERY_MAX + 10] = '\0';
	CHECK(ythistory_add_search(longq), "add max-ish long utf8 query");
	char got[YT_HISTORY_QUERY_MAX];
	CHECK(ythistory_search_get(0, got, sizeof(got)), "get long query");
	CHECK(strlen(got) == YT_HISTORY_QUERY_MAX - 1, "long query fitted query max (%zu)", strlen(got));
	ythistory_init(DIR);
	CHECK(ythistory_search_get(0, got, sizeof(got)) && strlen(got) == YT_HISTORY_QUERY_MAX - 1,
		  "long query survived save/reload (%zu)", strlen(got));
	ythistory_forget();
}

static void test_search(void) {
	reset_dir();
	ythistory_init(DIR);
	CHECK(ythistory_add_search("  \t hello world \n "), "add trimmed search");
	char q[YT_HISTORY_QUERY_MAX];
	CHECK(ythistory_search_count() == 1, "one search stored");
	CHECK(ythistory_search_get(0, q, sizeof(q)) && strcmp(q, "hello world") == 0, "query trimmed (%s)", q);
	CHECK(!ythistory_add_search("   \t\r\n  "), "whitespace-only query rejected");
	CHECK(ythistory_search_count() == 1, "rejected query not stored");

	CHECK(ythistory_add_search("  hello world  "), "duplicate trimmed query accepted");
	CHECK(ythistory_search_count() == 1, "duplicate query deduped");

	char raw[64];
	snprintf(raw, sizeof(raw), "Z\xD0\xB5\xD0\xBC\xD0\xBB\xD1\x8F\tq\n1");
	CHECK(ythistory_add_search(raw), "add special query");
	CHECK(ythistory_search_count() == 2, "special query stored");
	CHECK(ythistory_search_get(0, q, sizeof(q)) && strcmp(q, raw) == 0, "special query roundtrip in memory");
	ythistory_init(DIR);
	CHECK(ythistory_search_get(0, q, sizeof(q)) && strcmp(q, raw) == 0, "special query roundtrip on disk");

	ythistory_clear_search();
	for (int i = 1; i <= 25; i++) {
		snprintf(raw, sizeof(raw), "query %d", i);
		ythistory_add_search(raw);
	}
	CHECK(ythistory_search_count() == 20, "search capped at 20 (%d)", ythistory_search_count());
	CHECK(ythistory_search_get(0, q, sizeof(q)) && strcmp(q, "query 25") == 0, "newest search first (%s)", q);
	CHECK(ythistory_search_get(19, q, sizeof(q)) && strcmp(q, "query 6") == 0, "oldest search kept (%s)", q);
	ythistory_add_search("query 10");
	CHECK(ythistory_search_count() == 20, "bump search keeps 20");
	CHECK(ythistory_search_get(0, q, sizeof(q)) && strcmp(q, "query 10") == 0, "bumped search at front (%s)", q);
	int seen = 0;
	for (int i = 0; i < ythistory_search_count(); i++) {
		ythistory_search_get(i, q, sizeof(q));
		if (strcmp(q, "query 10") == 0) seen++;
	}
	CHECK(seen == 1, "bumped search appears once (%d)", seen);

	// Clearing one history keeps the other.
	CHECK(ythistory_add_played("vidKeep", "Keep", "Chan", 10), "add played before cross-clear");
	ythistory_clear_played();
	CHECK(ythistory_played_count() == 0 && ythistory_search_count() == 20, "clear played keeps search");
	ythistory_init(DIR);
	CHECK(ythistory_played_count() == 0 && ythistory_search_count() == 20, "clear played persisted");
	CHECK(ythistory_add_played("vidKeep2", "Keep", "Chan", 10), "add played again");
	ythistory_clear_search();
	CHECK(ythistory_search_count() == 0 && ythistory_played_count() == 1, "clear search keeps played");
	ythistory_init(DIR);
	CHECK(ythistory_search_count() == 0 && ythistory_played_count() == 1, "clear search persisted");
	ythistory_forget();
}

static void test_corrupt(void) {
	reset_dir();
	FILE *f = fopen(HISTORY, "wb");
	CHECK(f != NULL, "open corrupt fixture");
	if (f) {
		fputs("# comment\n", f);
		fputs("P\tgoodid\tGood%20Title\tGood%20Channel\t123\n", f);
		fputs("P\tbadpct\tBad%ZZ\tChan\t1\n", f);
		fputs("P\tbadnul\tBad%00Title\tChan\t1\n", f);
		fputs("P\t\t\tChan\t1\n", f);
		fputs("P\tgoodid\tDup\tChan\t99\n", f);
		fputs("P\tshort\tOnly\n", f);
		fputs("S\tgood%20query\n", f);
		fputs("S\t%20%20%20\n", f);
		fputs("S\tbad%0\n", f);
		fputs("garbage line\n", f);
		fputs("S\tdupq\n", f);
		fputs("S\tdupq\n", f);
		fputs("P\tbadtime\tTitle\tChan\t-5\n", f);
		fputs("P\tbadtime2\tTitle\tChan\t12x\n", f);
		fputs("P\t", f);
		for (int i = 0; i < 3000; i++) fputc('a', f);
		fputs("\tLong\tChan\t1\n", f);
		fputs("S\tafterlong\n", f);
		fputs("P\tlasttrunc\tNoNewline\tChan\t10", f); // no trailing newline
		fclose(f);
	}
	ythistory_init(DIR);
	yt_history_played_t e;
	CHECK(ythistory_played_count() == 1, "corrupt played parsed only valid (got %d)", ythistory_played_count());
	CHECK(ythistory_played_get(0, &e) && strcmp(e.id, "goodid") == 0, "corrupt played id");
	CHECK(strcmp(e.title, "Good Title") == 0 && strcmp(e.channel, "Good Channel") == 0 && e.duration == 123,
		  "corrupt played fields");
	char q[YT_HISTORY_QUERY_MAX];
	CHECK(ythistory_search_count() == 3, "corrupt search parsed valid lines (got %d)", ythistory_search_count());
	CHECK(ythistory_search_get(0, q, sizeof(q)) && strcmp(q, "good query") == 0, "corrupt search first");
	CHECK(ythistory_search_get(1, q, sizeof(q)) && strcmp(q, "dupq") == 0, "corrupt search dedupe");
	CHECK(ythistory_search_get(2, q, sizeof(q)) && strcmp(q, "afterlong") == 0, "long corrupt line skipped");

	// An empty/garbage-only file loads as empty and does not crash.
	write_text(HISTORY, "not a history\nP\nS\n%%%\n");
	ythistory_init(DIR);
	CHECK(ythistory_played_count() == 0 && ythistory_search_count() == 0, "garbage file loads empty");
	remove(HISTORY);
	ythistory_init(DIR);
	CHECK(ythistory_played_count() == 0 && ythistory_search_count() == 0, "missing file loads empty");
	ythistory_forget();
}

static void *thread_add(void *arg) {
	int base = (int)(intptr_t)arg;
	char id[32], query[48];
	for (int i = 0; i < 20; i++) {
		snprintf(id, sizeof(id), "th%05d", base * 100 + i);
		snprintf(query, sizeof(query), "tq %d %d", base, i);
		ythistory_add_played(id, id, "Thread", i + 1);
		ythistory_add_search(query);
	}
	return NULL;
}

static void test_threads(void) {
	reset_dir();
	ythistory_init(DIR);
	pthread_t th[4];
	for (int i = 0; i < 4; i++) {
		pthread_create(&th[i], NULL, thread_add, (void *)(intptr_t)i);
	}
	for (int i = 0; i < 4; i++) {
		pthread_join(th[i], NULL);
	}
	CHECK(ythistory_played_count() == 20 && ythistory_search_count() == 20,
		  "concurrent adds stay within 20/20 (%d/%d)", ythistory_played_count(), ythistory_search_count());
	ythistory_init(DIR);
	CHECK(file_size(HISTORY) > 0 && ythistory_played_count() > 0 && ythistory_search_count() > 0,
		  "concurrent saves leave a readable file");
	ythistory_forget();
}

int main(void) {
	snprintf(HISTORY, sizeof(HISTORY), "%s/history.dat", DIR);
	test_played_limit_dedupe();
	test_encoding();
	test_search();
	test_corrupt();
	test_threads();
	remove(HISTORY);
	char tmp[300];
	snprintf(tmp, sizeof(tmp), "%s.tmp", HISTORY);
	remove(tmp);
	printf("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures, failures == 1 ? "" : "s");
	return failures == 0 ? 0 : 1;
}
