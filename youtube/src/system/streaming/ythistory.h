// Source: original for the youtube addon (GPL-3.0). Small persistent history
// store for the addon: recently played videos and search queries, in
// <card>/Addons/youtube/history.dat. Pure C (no LVGL/player dependencies) so it
// is unit-testable on the host.
#ifndef YTHISTORY_H
#define YTHISTORY_H

#include <stdbool.h>
#include <stddef.h>

#include "src/system/streaming/yt.h"

// Up to 20 entries per history: recently played videos and search queries.
#define YT_HISTORY_MAX 20
#define YT_HISTORY_QUERY_MAX 240

typedef struct {
	char id[YT_ID_MAX]; // video id
	char title[YT_TITLE_MAX];
	char channel[YT_NAME_MAX];
	int duration; // seconds, 0 when unknown
} yt_history_played_t;

// Loads <addon_dir>/history.dat (missing/corrupt/truncated lines are ignored;
// valid lines survive) and remembers the path for later saves. No network.
void ythistory_init(const char *addon_dir);
// Drops in-memory state and the path on addon unload; does not touch the file.
void ythistory_forget(void);

int ythistory_played_count(void);
bool ythistory_played_get(int index, yt_history_played_t *out);
int ythistory_search_count(void);
bool ythistory_search_get(int index, char *out, size_t size);

// Adds/refreshes an entry: deduped, newest first, capped at YT_HISTORY_MAX,
// saved atomically (temp file in the addon dir + fsync + rename). Returns
// false for an empty id, or when nothing could be stored.
bool ythistory_add_played(const char *id, const char *title, const char *channel, int duration);
bool ythistory_add_search(const char *query);

// Wipes one history (the other is kept) and saves the file.
void ythistory_clear_played(void);
void ythistory_clear_search(void);

// Trims leading/trailing ASCII whitespace, bounded to YT_HISTORY_QUERY_MAX-1
// (and sizeof(out)-1 when smaller). Empty when the input is whitespace only.
void ythistory_trim_query(const char *in, char *out, size_t size);

// The file path currently in use (for diagnostics/tests); "" when no dir.
const char *ythistory_path(void);

#endif /* YTHISTORY_H */
