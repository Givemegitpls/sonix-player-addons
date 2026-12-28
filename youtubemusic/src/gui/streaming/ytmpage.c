// Source: trianayulianto/sonix-ap80, branch main, commit be54bfd15e356512c387aefed83d00f074f52f0a (identical blobs in the local upstream cache ref refs/forks/Fos4ity__sonix-ap80/ap80 at 36ab20d700d4c28e98c21066047803b8b1cad206); GPL-3.0.
// Adapted for the youtubemusic addon: addon ABI/lifecycle, addon-local settings/session, cache under Addons/youtubemusic/cache, paced card writes, cancellable downloads, English string fallbacks, listart covers, SC() layout, stop() hooks.
#include "ytmpage.h"
#include "src/gui/shell/scrolltext.h"

#include "src/addon/addon.h"
#include "src/system/device/power.h"
#include "src/system/streaming/ytmi18n.h"
#include "src/system/streaming/ytmthreads.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <malloc.h>

#include "src/gui/shell/confirm.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/icons.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/popover.h"
#include "src/gui/streaming/listart.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/spinner.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/toast.h"
#include "src/gui/shell/keyboard.h"
#include "src/gui/wireless/wifisettings.h"
#include "src/system/decode/growfile.h"
#include "src/system/playback/device_state.h"
#include "src/system/core/lang.h"
#include "src/system/playback/playlist.h"
#include "src/system/device/system.h"
#include "src/system/streaming/ytm.h"
#include "src/system/streaming/ytmcache.h"
#include "src/system/streaming/streamturn.h"
#include "src/system/streaming/ytmsync.h"
#include "src/system/streaming/ytmservice.h"
#include "src/system/core/utils.h"
#include "src/system/net/wifi.h"
#include "src/system/net/wifitransfer.h"

// ---------------------------------------------------------------------------
// YouTube Music, front end.
//
// Shaped like the Qobuz page. Everything that talks to the network blocks (see
// ytm.h) and cannot run on the GUI thread: one worker, one slot for the job
// to do, and results come back via gui_post() (lv_async_call is not
// thread-safe, see gui.h). One slot rather than a queue -- if a second entry is
// tapped while the first is still loading, the second is the one that matters.
//
// Three things differ from Qobuz: login is a code typed elsewhere rather than a
// password; playlists are identified by UUID rather than by number; and a
// track's address is a manifest that can be a file or a list of segments, so it
// travels in a large struct instead of a string.
// ---------------------------------------------------------------------------

#define YTM_PAGE_LIMIT 50
// Cap on held entries: four pages, like the radio stations. Reaching the end
// asks for fifty more; past this cap the list really does stop, because every
// entry is static memory on a device with 64 MB in total.
#define YTM_MAX_HELD (4 * YTM_PAGE_LIMIT)

// A mix is one answer of at most fifty songs, the tapped one included. No
// second page and no refill: what arrives is the queue.
#define YTM_MIX_MAX 50


static lv_obj_t *login_screen;
lv_obj_t *ytm_list_screen;
#define list_screen ytm_list_screen
static lv_obj_t *search_screen;

// Global rather than behind a function: the Streaming grid wants the address
// of the variable (grid_entry_t.target), as for every other page.
lv_obj_t *ytm_screen;

static lv_obj_t *tsettings_screen;

// ---------------------------------------------------------------------------
// stopping
//
// The player unloads this library when the page is left ("unload": "leave"),
// when the card leaves, or when the files on the card changed; dlclose() takes
// the code with it, so nothing of ours may still run when stop() returns
// (addon.h, "Unloading"). Two threads live here -- the job worker and the
// prefetch thread -- and both park on condition variables, so each watches this
// flag beside its work and stop broadcasts to wake them.
// ---------------------------------------------------------------------------

static bool page_stopping;
static ytm_threads_t page_threads = YTM_THREADS_INIT;
static bool hooks_installed;
static const char *page_owner;
static const char *page_addon_dir;
static lv_timer_t *queue_watch_timer;

// Every top-level screen this file builds goes through here so the shell can
// unload the library: a widget whose callback is code in a dlclose()d .so is a
// crash on the next tap (addon.h, sonix_addon_own_screen).
static void busy_screen_unloaded_cb(lv_event_t *e);

static lv_obj_t *own_screen(void) {
	lv_obj_t *screen = lv_obj_create(NULL);
	lv_obj_add_style(screen, &theme_style_screen, 0);
	sonix_addon_own_screen(page_owner, screen);
	lv_obj_add_event_cb(screen, busy_screen_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, NULL);
	return screen;
}

// ---------------------------------------------------------------------------
// the worker
// ---------------------------------------------------------------------------

typedef enum {
	JOB_NONE = 0,
	JOB_LOGIN_BEGIN,
	JOB_LOGIN_POLL,
	JOB_SEARCH_TRACKS,
	JOB_SEARCH_ALBUMS,
	JOB_SEARCH_ARTISTS,
	JOB_SEARCH_PLAYLISTS,
	JOB_ALBUM_TRACKS,
	JOB_ARTIST_ALBUMS,
	JOB_PLAYLIST_TRACKS,
	JOB_FAV_TRACKS,
	JOB_FAV_ALBUMS,
	JOB_USER_PLAYLISTS,
	JOB_FEATURED,
	JOB_PLAY,
	JOB_START_MIX,
	JOB_PLAY_SEARCH, // search for the text and play the first hit with its mix
} job_kind_t;

typedef struct {
	job_kind_t kind;
	char text[256];	  // search terms, or the title the list will carry
	char text2[64];	  // which showcase, for the featured lists
	// Album and playlist share one field: both identifiers are text (YouTube Music
	// playlists are named by UUID), and a job can never concern an album and a
	// playlist at the same time.
	char id_text[YTM_ID_MAX];
	long id;   // numeric identifier: artists only
	int index; // which track playback starts from; which showcase for the featured lists
	int offset; // which entry this page starts at: 0 = new list
} job_t;

static pthread_mutex_t job_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_ready = PTHREAD_COND_INITIALIZER;
static job_t pending;
static bool have_pending;
static bool worker_started;

// Job generation: when it changes, a late result belongs to a request nobody
// cares about any more and is discarded.
static unsigned job_serial;

// What came back. Only the worker writes here, and only while the GUI is not
// reading (it reads inside the async, which runs after the worker is done).
static ytm_track_t result_tracks[YTM_MAX_HELD];
static ytm_album_t result_albums[YTM_MAX_HELD];
static ytm_artist_t result_artists[YTM_MAX_HELD];
static ytm_playlist_t result_playlists[YTM_MAX_HELD];
static int result_count;
static int result_from; // where the last page received starts (0 = new list)
// The result just delivered has not been read yet.
//
// The result_* buffers are a single slot, written by the worker and read by the
// GUI inside the async, so the worker waits for the result to be taken before
// picking up the next job. Code-based login polls every two seconds, fast
// enough for the next job to overwrite a result the GUI has not read yet.
//
// The wait is bounded: if the gui_post queue is full the message is dropped and
// nothing will ever take the result, and a permanently stuck page would be
// worse than one lost result.
static bool result_pending;
static pthread_cond_t result_taken = PTHREAD_COND_INITIALIZER;

static job_kind_t result_kind;
static char result_error[256];
static char result_title[160];

// The showcase that came back empty, as a slot among the three featured
// entries; -1 when it worked.
static int result_featured_gone = -1;

// The last list answer carried a next page. Kept separately because a search
// page holds about twenty rows: the page-limit guess below would never ask for
// page two of a search.
static bool result_more;

// What the list currently shows, so a tap on a row knows what to do.
static job_kind_t list_kind;

// Pagination, like the radio: the last page came back full, so another one may
// exist -- and only one request at a time.
static bool page_more;
static bool page_loading;

static void submit(const job_t *job) {
	pthread_mutex_lock(&job_lock);
	if (!page_stopping) {
		pending = *job;
		have_pending = true;
		job_serial++;
		pthread_cond_signal(&job_ready);
	}
	pthread_mutex_unlock(&job_lock);
}

// ---------------------------------------------------------------------------
// the busy veil
//
// Only for requests that lead to a list, and only because it stops a second
// entry being tapped while the first is arriving. It lasts as long as one HTTP
// request.
//
// Neither playback (the track starts while it downloads, see ytmcache_start)
// nor login raises it; login has its own spinner on the code page, which the
// veil would hide.
// ---------------------------------------------------------------------------

// A spinner in the middle of the screen, no text: understood without reading
// and needing no translation. The string callers pass is ignored.
static lv_obj_t *busy_layer;
static lv_timer_t *busy_timer;

// The veil sits below the header on purpose: while a request is in flight the
// status bar, the title and the back button stay reachable. A tap on the veil
// dismisses it, and it also goes away by itself after BUSY_TIMEOUT_MS, so a
// slow or dead network can never leave the page locked.
#define BUSY_TIMEOUT_MS 30000

static void busy_hide(void) {
	if (busy_timer) {
		lv_timer_delete(busy_timer);
		busy_timer = NULL;
	}
	if (busy_layer) {
		lv_obj_set_hidden(busy_layer, true);
	}
}

static void busy_timeout_cb(lv_timer_t *timer) {
	(void)timer;
	busy_timer = NULL; // repeat count 1: LVGL deletes it after this call
	busy_hide();
}

static void busy_show(const char *text) {
	(void)text;
	if (!busy_layer) {
		return;
	}
	if (busy_timer) {
		lv_timer_delete(busy_timer);
		busy_timer = NULL;
	}
	busy_timer = lv_timer_create(busy_timeout_cb, BUSY_TIMEOUT_MS, NULL);
	if (busy_timer) {
		lv_timer_set_repeat_count(busy_timer, 1);
	}
	lv_obj_set_hidden(busy_layer, false);
	lv_obj_move_foreground(busy_layer);
}

static void busy_dismiss_cb(lv_event_t *e) {
	(void)e;
	busy_hide();
}

static void busy_screen_unloaded_cb(lv_event_t *e) {
	(void)e;
	busy_hide();
}

static void build_busy_layer(gui_config_t *cfg) {
	int top = settingsrow_content_top(cfg);
	busy_layer = lv_obj_create(lv_layer_sys());
	lv_obj_set_size(busy_layer, lv_pct(100), cfg->screen_height - top);
	lv_obj_set_pos(busy_layer, 0, top);
	lv_obj_set_style_bg_color(busy_layer, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(busy_layer, LV_OPA_50, 0);
	lv_obj_set_style_border_width(busy_layer, 0, 0);
	lv_obj_set_style_radius(busy_layer, 0, 0);
	lv_obj_set_scrollable(busy_layer, false);
	lv_obj_set_hidden(busy_layer, true);
	lv_obj_set_flex_flow(busy_layer, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(busy_layer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	lv_obj_set_clickable(busy_layer, true);
	lv_obj_add_event_cb(busy_layer, busy_dismiss_cb, LV_EVENT_CLICKED, NULL);

	// White rather than the theme colour: the veil underneath is 50% black over
	// any page, so the background here is dark in both themes.
	lv_obj_t *spin = spinner_create(busy_layer, &icon_loader_big);
	lv_obj_set_style_image_recolor(spin, lv_color_white(), 0);
	lv_obj_set_style_image_recolor_opa(spin, LV_OPA_COVER, 0);
}

// ---------------------------------------------------------------------------
// the result list
// ---------------------------------------------------------------------------

static lv_obj_t *list_container;
static lv_obj_t *list_title;
static lv_obj_t *list_empty;

static void rebuild_home(void);
static void row_clicked_cb(lv_event_t *e);
static void login_code_arrived(void);
static void login_poll_result(void);
static void login_failed(const char *why);
static void featured_gone(int slot);

// The list history lives at the end of the file, but job_done_cb() above
// decides whether to move it: the arrival of the result is what says whether
// the page actually opened.
static bool job_is_list(job_kind_t kind);
static bool job_keeps_list(job_kind_t kind);
static void list_nav_commit(void);
static void list_nav_drop(void);

// "3:42"
static void duration_text(int seconds, char *out, size_t size) {
	if (seconds <= 0) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "%d:%02d", seconds / 60, seconds % 60);
}

// ---------------------------------------------------------------------------
// the per-row menu
//
// Not every list has something to offer on a row, and those that do offer
// different things: search results add to favourites, the favourites list
// removes, "My playlists" deletes. Three actions, two of them irreversible and
// therefore behind a confirmation.
// ---------------------------------------------------------------------------

static void run(const job_t *job, const char *waiting_text);

// A short notice when something is added to favourites: the list on screen
// does not change, so without a word nothing would be visible.
static void added_toast_async(void *user) {
	(void)user;
	toast_success("Added to favourites");
}

typedef enum {
	ROW_MENU_NONE = 0,
	ROW_MENU_TRACK_ADD,	   // "add to favourites" on a track
	ROW_MENU_TRACK_REMOVE, // "remove from favourites" on a track
	ROW_MENU_ALBUM_ADD,
	ROW_MENU_ALBUM_REMOVE,
	ROW_MENU_PLAYLIST_DELETE,
} row_menu_t;

static row_menu_t row_menu_kind(job_kind_t kind) {
	switch (kind) {
	case JOB_SEARCH_TRACKS:
	case JOB_ALBUM_TRACKS:
	case JOB_PLAYLIST_TRACKS:
		return ROW_MENU_TRACK_ADD;
	case JOB_FAV_TRACKS:
		return ROW_MENU_TRACK_REMOVE;
	case JOB_SEARCH_ALBUMS:
	case JOB_ARTIST_ALBUMS:
	case JOB_FEATURED:
		return ROW_MENU_ALBUM_ADD;
	case JOB_FAV_ALBUMS:
		return ROW_MENU_ALBUM_REMOVE;
	case JOB_USER_PLAYLISTS:
		return ROW_MENU_PLAYLIST_DELETE;
	default:
		return ROW_MENU_NONE;
	}
}

// The row the menu was opened on. Only one: the menu is modal.
static int menu_index = -1;

static char sync_message[192];

// Re-reads the list on screen: after removing a favourite or deleting a
// playlist, what is displayed is no longer true.
static void reload_current_list(void) {
	job_t job = {0};
	job.kind = list_kind;
	switch (list_kind) {
	case JOB_FAV_TRACKS:
	case JOB_FAV_ALBUMS:
	case JOB_USER_PLAYLISTS:
		run(&job, "loading");
		break;
	default:
		break;
	}
}

static void sync_result_async(void *user) {
	bool reload = (bool)(intptr_t)user;
	if (sync_message[0]) {
		gui_notify_popup(sync_message);
		return;
	}
	if (reload) {
		reload_current_list();
	}
}

static void row_sync_done(bool ok, const char *error, void *user) {
	snprintf(sync_message, sizeof(sync_message), "%s",
			 ok ? "" : (error && error[0] ? error : ytm_tr("ytm_change_refused")));
	gui_post(sync_result_async, user);
}

// Adding to favourites does not change the list on screen (this happens from
// search results), so only success is reported.
static void row_added_done(bool ok, const char *error, void *user) {
	(void)user;
	snprintf(sync_message, sizeof(sync_message), "%s",
			 ok ? "" : (error && error[0] ? error : ytm_tr("ytm_change_refused")));
	gui_post(sync_result_async, (void *)(intptr_t)0);
	if (ok) {
		gui_post(added_toast_async, NULL);
	}
}

static void do_track_add(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	long id = result_tracks[menu_index].id;
	ytmsync_favorite_toggle(id, true, row_added_done, NULL);
}

static void do_track_remove(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	ytmsync_favorite_toggle(result_tracks[menu_index].id, false, row_sync_done, (void *)(intptr_t)1);
}

static void do_album_add(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	ytmsync_album_favorite(result_albums[menu_index].id_text, true, row_added_done, NULL);
}

static void do_album_remove(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	ytmsync_album_favorite(result_albums[menu_index].id_text, false, row_sync_done, (void *)(intptr_t)1);
}

static void do_playlist_delete(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	ytmsync_playlist_remove(result_playlists[menu_index].id, row_sync_done, (void *)(intptr_t)1);
}

// The two destructive actions ask first: an accidental tap on the three dots
// must not delete a playlist.
static void ask_track_remove(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	char message[YTM_TITLE_MAX + 64];
	snprintf(message, sizeof(message), ytm_tr("will_no_longer_be_one_of"),
			 result_tracks[menu_index].title);
	confirm_show(ytm_tr("remove_from_favourites_2"), message, "Remove", do_track_remove, NULL);
}

static void ask_album_remove(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	char message[YTM_TITLE_MAX + 64];
	snprintf(message, sizeof(message), ytm_tr("will_no_longer_be_one_of_2"),
			 result_albums[menu_index].title);
	confirm_show(ytm_tr("remove_from_favourites_2"), message, "Remove", do_album_remove, NULL);
}

static void ask_playlist_delete(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	char message[YTM_TITLE_MAX + 64];
	snprintf(message, sizeof(message), ytm_tr("ytm_delete_playlist_confirm_note"),
			 result_playlists[menu_index].name);
	confirm_show(ytm_tr("delete_the_playlist"), message, "Delete", do_playlist_delete, NULL);
}

// "Start mix": one request for what to play after this song, then straight into
// the queue. The row under the menu is the whole input; a failed request leaves
// the queue that is already playing untouched (see JOB_START_MIX).
static void do_start_mix(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count) {
		return;
	}
	job_t job = {0};
	job.kind = JOB_START_MIX;
	job.index = menu_index;
	run(&job, NULL);
}

static void row_menu_cb(lv_event_t *e) {
	lv_event_stop_bubbling(e); // the tap belongs to the menu, not the row
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}

	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (index < 0 || index >= result_count) {
		return;
	}
	menu_index = index;

	popover_item_t items[2];
	memset(items, 0, sizeof(items));
	int count = 0;

	switch (row_menu_kind(list_kind)) {
	case ROW_MENU_TRACK_ADD:
		// A track already in favourites is offered for removal, not for
		// adding again.
		if (ytmsync_is_favorite(result_tracks[index].id)) {
			items[count].label = "Remove from favourites";
			items[count].action = ask_track_remove;
		} else {
			items[count].label = "Add to favourites";
			items[count].action = do_track_add;
		}
		count++;
		break;
	case ROW_MENU_TRACK_REMOVE:
		items[count].label = "Remove from favourites";
		items[count].action = ask_track_remove;
		count++;
		break;
	case ROW_MENU_ALBUM_ADD:
		items[count].label = "Add to favourites";
		items[count].action = do_album_add;
		count++;
		break;
	case ROW_MENU_ALBUM_REMOVE:
		items[count].label = "Remove from favourites";
		items[count].action = ask_album_remove;
		count++;
		break;
	case ROW_MENU_PLAYLIST_DELETE:
		items[count].label = "Delete playlist";
		items[count].action = ask_playlist_delete;
		count++;
		break;
	default:
		return;
	}

	// A song that can play gets one more entry: the mix that starts from it.
	// After the favourite action, which stays first on every track row.
	if ((row_menu_kind(list_kind) == ROW_MENU_TRACK_ADD || row_menu_kind(list_kind) == ROW_MENU_TRACK_REMOVE) &&
		result_tracks[index].streamable) {
		// Older SD-card language packs predate this key. The popover translates the label.
		const char *key = "start_mix";
		items[count].label = strcmp(ytm_tr(key), key) == 0 ? "Start Mix" : key;
		items[count].action = do_start_mix;
		count++;
	}

	popover_show(lv_event_get_current_target(e), items, count);
}

// Side length of a row thumbnail.
#define ROW_THUMB SC(60)

// Row cover art.
//
// The loader has twelve slots and a list can hold up to YTM_MAX_HELD rows, so
// slots are a shared pool, not an assigned seat: they go to the rows that are
// visible and move to new ones on scroll.
//
// The loader is the Qobuz one, which is fine: it names cached images by the
// MD5 of the URL, so the two services cannot collide even by accident (see
// listart.h). The URLs here are built by ytm.c from a UUID and are short,
// well within LISTART_URL_MAX.
static lv_obj_t *row_thumbs[YTM_MAX_HELD];
static char row_cover_url[YTM_MAX_HELD][LISTART_URL_MAX];
static cover_image_t row_images[YTM_MAX_HELD];
static bool row_has_image[YTM_MAX_HELD];

// This row already asked for its cover and did not get one: dead URL, image
// that will not decode, host that does not answer. The reload pass restarts
// every time a slot frees up, so without this one broken row would be asked for
// forever and keep a slot from the rows that can be served.
static bool row_art_failed[YTM_MAX_HELD];

// The token claiming the art slots for this page: only its address matters,
// never its value. See listart.h.
static const char ytm_art_owner;

// Which row owns each slot right now, -1 = free.
static int slot_owner[LISTART_SLOTS];

// Timer that collects covers as they arrive. It lives exactly as long as the
// requests do: resumed when a slot is taken (art_wake()) and pausing itself
// when the last one frees, so it costs nothing when no art is in flight.
static lv_timer_t *art_timer;

static bool art_any_pending(void) {
	for (int i = 0; i < LISTART_SLOTS; i++) {
		if (slot_owner[i] >= 0) {
			return true;
		}
	}
	return false;
}

static void art_wake(void) {
	if (art_timer) {
		lv_timer_resume(art_timer);
	}
}

static void art_release_slot(int slot) {
	if (slot < 0 || slot >= LISTART_SLOTS) {
		return;
	}
	listart_release(&ytm_art_owner, slot);
	slot_owner[slot] = -1;
}

// Finished thumbnails are collected here periodically, in the same shape as
// the local cover loader: the thread works, the list draws, and whatever is
// ready appears on the next pass.
static void art_request_visible(void);

static void art_poll_cb(lv_timer_t *timer) {
	bool freed = false;
	if (!art_any_pending()) {
		lv_timer_pause(timer); // nothing in flight: art_wake() resumes it
		return;
	}

	for (int slot = 0; slot < LISTART_SLOTS; slot++) {
		int row = slot_owner[slot];
		if (row < 0 || row >= YTM_MAX_HELD || !row_thumbs[row]) {
			continue;
		}
		cover_image_t image;
		bool finished = false;
		if (!listart_take(&ytm_art_owner, slot, &image, &finished)) {
			if (finished) {
				row_art_failed[row] = true; // failed: never ask again
				freed = true;
				slot_owner[slot] = -1; // nothing to show: slot back to the pool
			}
			continue;
		}

		cover_free(&row_images[row]);
		row_images[row] = image;
		row_has_image[row] = true;
		// The grey note placeholder was recoloured by the theme; a real cover
		// must keep its own colours or it becomes a solid square.
		lv_obj_remove_style(row_thumbs[row], &theme_style_icon, 0);
		lv_obj_set_style_image_recolor_opa(row_thumbs[row], LV_OPA_TRANSP, 0);
		lv_obj_set_style_radius(row_thumbs[row], SC(6), 0);
		lv_obj_set_style_clip_corner(row_thumbs[row], true, 0);
		lv_image_set_src(row_thumbs[row], &row_images[row].dsc);

		// Served: the slot returns to the pool for the next row.
		slot_owner[slot] = -1;
		freed = true;
	}

	// A freed slot must be handed out again immediately. There are more rows
	// than slots, so art_request_visible() serves what it can and returns;
	// without this pass the rows beyond the twelfth would only be asked for
	// again on the next scroll, and never at all if the last scroll happened
	// while every slot was busy.
	if (freed) {
		art_request_visible();
	}

}

// Requests covers for the visible rows plus a margin above and below, so slow
// scrolling finds them already there. Called on fill and on every scroll.
// How many rows at the top of the list are not results (the shortcuts): row
// N of the results is child N + list_lead of the container.
static int list_lead;

static void art_request_visible(void) {
	if (!list_container) {
		return;
	}

	int32_t view_top = lv_obj_get_scroll_y(list_container);
	int32_t view_height = lv_obj_get_height(list_container);
	int32_t margin = view_height / 2;

	uint32_t children = lv_obj_get_child_count(list_container);
	for (uint32_t c = (uint32_t)list_lead; c < children && c - (uint32_t)list_lead < YTM_MAX_HELD; c++) {
		int row = (int)c - list_lead;
		if (!row_thumbs[row] || row_has_image[row] || row_art_failed[row] || !row_cover_url[row][0]) {
			continue;
		}

		lv_obj_t *widget = lv_obj_get_child(list_container, (int32_t)c);
		int32_t y = lv_obj_get_y(widget);
		int32_t h = lv_obj_get_height(widget);
		if (y + h < view_top - margin || y > view_top + view_height + margin) {
			continue; // too far away to be worth a request
		}

		// Already queued for this row?
		bool queued = false;
		for (int slot = 0; slot < LISTART_SLOTS && !queued; slot++) {
			queued = slot_owner[slot] == row;
		}
		if (queued) {
			continue;
		}

		int free_slot = -1;
		for (int slot = 0; slot < LISTART_SLOTS && free_slot < 0; slot++) {
			if (slot_owner[slot] < 0) {
				free_slot = slot;
			}
		}
		if (free_slot < 0) {
			return; // all busy: the rest on the next pass
		}

		slot_owner[free_slot] = row;
		art_wake();
		listart_request(&ytm_art_owner, free_slot, row_cover_url[row], ROW_THUMB);
	}
}

static void maybe_load_more(void);

static void list_scrolled_cb(lv_event_t *e) {
	(void)e;
	art_request_visible();
	maybe_load_more();
}

// The rows all go at once (lv_obj_clean): the pointers have to be forgotten
// first, or the thumbnail pass writes to dead objects.
static void art_forget_rows(void) {
	for (int slot = 0; slot < LISTART_SLOTS; slot++) {
		art_release_slot(slot);
	}
	for (int row = 0; row < YTM_MAX_HELD; row++) {
		row_thumbs[row] = NULL;
		row_cover_url[row][0] = '\0';
		row_has_image[row] = false;
		row_art_failed[row] = false;
		cover_free(&row_images[row]);
	}
}

// Gives the decoded thumbnails back without taking the list apart.
//
// Not art_forget_rows(): that one is only safe because an lv_obj_clean()
// follows it immediately, so the widgets pointing at the freed pixels are
// destroyed before anything can draw them. Here the rows survive -- coming back
// to the page finds the list where it was left -- so every widget goes back to
// the grey note first, with the note's styles on and the photograph's off.
//
// row_art_failed is deliberately NOT cleared: a cover that would not download
// still will not, and clearing it would send the same failing requests again at
// every visit.
static void art_drop_pictures(void) {
	for (int slot = 0; slot < LISTART_SLOTS; slot++) {
		art_release_slot(slot);
	}
	for (int row = 0; row < YTM_MAX_HELD; row++) {
		if (row_thumbs[row] && row_has_image[row]) {
			lv_image_set_src(row_thumbs[row], &icon_music2);
			lv_obj_add_style(row_thumbs[row], &theme_style_icon, 0);
			lv_obj_set_style_image_recolor_opa(row_thumbs[row], LV_OPA_COVER, 0);
			lv_obj_set_style_clip_corner(row_thumbs[row], false, 0);
			lv_obj_set_style_radius(row_thumbs[row], 0, 0);
		}
		row_has_image[row] = false;
		cover_free(&row_images[row]);
	}
}

// Two hundred rows of 60x60 is 1.4 MB, held until the list is rebuilt, so the
// pictures are given back a while after the page is left. Not the moment it is
// left: tapping a track goes to the player and coming straight back is the
// ordinary way to use this page, and freeing on the way out would re-read and
// re-decode a dozen pictures every time a track is played.
#define ART_DROP_DELAY_MS 20000

static lv_timer_t *art_drop_timer;

static void art_drop_cb(lv_timer_t *timer) {
	lv_timer_pause(timer);
	art_drop_pictures();

	// And back to the kernel, not merely back to the arena. A thumbnail is
	// 7200 bytes, well under the 96 kB mmap threshold main.c sets, so the
	// thumbnails come out of the heap rather than out of their own mappings
	// and freeing them alone leaves the arena holding the space.
	malloc_trim(0);
}

static void list_loaded_cb(lv_event_t *e) {
	(void)e;
	if (art_drop_timer) {
		lv_timer_pause(art_drop_timer); // back before the wait ran out
	}
	if (!list_container) {
		return; // the screen exists before the page inside it does
	}
	// Whatever was given back while the page was away is asked for again. Free
	// when nothing was dropped: every row still holding its picture is skipped.
	art_wake();
	lv_obj_update_layout(list_container);
	art_request_visible();
}

static void list_unloaded_cb(lv_event_t *e) {
	(void)e;
	if (art_drop_timer) {
		lv_timer_reset(art_drop_timer);
		lv_timer_resume(art_drop_timer);
	}
}

// A list row: name on top, detail below, and where needed the three dots on
// the right.
//
// The two labels form a flex column with a declared gap, each exactly one line
// high: that is what forces an ellipsis as the only outcome for text that is
// too long, instead of letting it wrap over the subtitle.
// Rows that are not results: the shortcuts at the top of the song results.
#define ROW_SHORTCUT_ALBUMS (-1)
#define ROW_SHORTCUT_ARTISTS (-2)

static lv_obj_t *make_row(const char *name, const char *detail, const char *cover_url, bool dimmed, int index) {
	lv_obj_t *row = lv_btn_create(list_container);
	lv_obj_set_size(row, lv_pct(100), SC(88));
	lv_obj_add_style(row, &theme_style_card, 0);
	lv_obj_add_style(row, &theme_style_card_pressed, LV_STATE_PRESSED);
	lv_obj_set_style_radius(row, SC(12), 0);
	lv_obj_set_style_border_width(row, 0, 0);
	lv_obj_set_style_shadow_width(row, 0, 0);
	lv_obj_set_style_pad_hor(row, SC(16), 0);
	lv_obj_set_style_pad_ver(row, 0, 0);
	lv_obj_set_style_pad_column(row, SC(8), 0);
	lv_obj_set_scrollable(row, false);
	lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
	lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	// The gestures (back, and pulling in the player) often start on a row, and
	// a button keeps the press to itself: without this neither drag works on
	// the lists.
	lv_obj_set_event_bubble(row, true);
	lv_obj_add_event_cb(row, row_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);

	// The cover, where there is a URL for it. Starts as the grey note and
	// becomes the real image once the thread has downloaded it, so the list is
	// readable at once without waiting for the network.
	if (cover_url && cover_url[0] && index < YTM_MAX_HELD) {
		lv_obj_t *thumb = lv_image_create(row);
		lv_obj_set_size(thumb, ROW_THUMB, ROW_THUMB);
		lv_image_set_inner_align(thumb, LV_IMAGE_ALIGN_CENTER);
		lv_image_set_src(thumb, &icon_music2);
		lv_obj_add_style(thumb, &theme_style_icon, 0);
		lv_obj_set_style_image_recolor_opa(thumb, LV_OPA_COVER, 0);
		lv_obj_set_event_bubble(thumb, true);
		row_thumbs[index] = thumb;
		snprintf(row_cover_url[index], sizeof(row_cover_url[0]), "%s", cover_url);
	}

	lv_obj_t *texts = lv_obj_create(row);
	lv_obj_set_flex_grow(texts, 1);
	lv_obj_set_height(texts, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(texts, 0, 0);
	lv_obj_set_style_border_width(texts, 0, 0);
	lv_obj_set_style_pad_all(texts, 0, 0);
	lv_obj_set_style_pad_row(texts, SC(6), 0); // breathing room between title and subtitle
	lv_obj_set_scrollable(texts, false);
	lv_obj_set_event_bubble(texts, true);
	lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(texts, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *label = lv_label_create(texts);
	lv_label_set_text(label, name);
	scrolltext_apply(label);
	lv_obj_set_width(label, lv_pct(100));
	lv_obj_set_height(label, lv_font_get_line_height(&font_ui_22));
	lv_obj_add_style(label, &theme_style_text, 0);
	lv_obj_set_style_text_font(label, &font_ui_22, 0);

	// A track the subscription does not cover stays in the list but reads as
	// unplayable: hiding it would leave a gap in the album with no explanation.
	if (dimmed) {
		lv_obj_set_style_text_color(label, theme()->text_secondary, 0);
	}

	if (detail && detail[0]) {
		lv_obj_t *sub = lv_label_create(texts);
		lv_label_set_text(sub, detail);
		scrolltext_apply(sub);
		lv_obj_set_width(sub, lv_pct(100));
		lv_obj_set_height(sub, lv_font_get_line_height(&font_ui_18));
		lv_obj_add_style(sub, &theme_style_text_dim, 0);
		lv_obj_set_style_text_font(sub, &font_ui_18, 0);
	}

	// The three dots, where the list has something to offer on a single entry.
	if (index >= 0 && row_menu_kind(result_kind) != ROW_MENU_NONE) {
		lv_obj_t *menu_btn = lv_btn_create(row);
		lv_obj_set_size(menu_btn, SC(44), SC(44));
		lv_obj_set_style_bg_opa(menu_btn, LV_OPA_TRANSP, 0);
		lv_obj_set_style_border_width(menu_btn, 0, 0);
		lv_obj_set_style_shadow_width(menu_btn, 0, 0);
		lv_obj_set_style_pad_all(menu_btn, 0, 0);
		lv_obj_add_event_cb(menu_btn, row_menu_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);

		lv_obj_t *dots = lv_image_create(menu_btn);
		lv_image_set_src(dots, &icon_ellipsis_vertical);
		lv_obj_add_style(dots, &theme_style_icon, 0);
		lv_obj_set_style_image_recolor_opa(dots, LV_OPA_COVER, 0);
		lv_obj_center(dots);
	}

	return row;
}

// `from` is the first row to create: 0 rebuilds everything, a higher value
// appends the new rows at the bottom without touching the others -- which is
// what keeps the scroll position steady when the next page arrives.
static void fill_list(int from) {
	if (from == 0) {
		art_forget_rows();
		lv_obj_clean(list_container);
	}
	list_kind = result_kind;

	// Song results lead with two shortcuts to the same words searched as
	// albums and as artists: typing a band's name should get to its albums
	// without going back to switch the filter.
	if (from == 0) {
		list_lead = 0;
	}
	if (from == 0 && result_kind == JOB_SEARCH_TRACKS && result_title[0]) {
		list_lead = 2;
		char quoted[300];
		snprintf(quoted, sizeof(quoted), "\xE2\x80\x9E%.150s\xE2\x80\x9C", result_title);
		make_row(ytm_tr("albums"), quoted, NULL, false, ROW_SHORTCUT_ALBUMS);
		make_row(ytm_tr("artists"), quoted, NULL, false, ROW_SHORTCUT_ARTISTS);
	}

	for (int i = from; i < result_count; i++) {
		char detail[400];

		switch (result_kind) {
		case JOB_SEARCH_TRACKS:
		case JOB_ALBUM_TRACKS:
		case JOB_PLAYLIST_TRACKS:
		case JOB_FAV_TRACKS: {
			const ytm_track_t *t = &result_tracks[i];
			char length[16];
			duration_text(t->duration, length, sizeof(length));
			if (!t->streamable) {
				snprintf(detail, sizeof(detail), "%s \xC2\xB7 %s", t->artist, ytm_tr("not_included"));
			} else if (t->hires && t->sample_rate > 0) {
				snprintf(detail, sizeof(detail), "%s \xC2\xB7 %d bit %d kHz \xC2\xB7 %s", t->artist, t->bit_depth,
						 t->sample_rate / 1000, length);
			} else {
				snprintf(detail, sizeof(detail), "%s \xC2\xB7 %s", t->artist, length);
			}
			make_row(t->title, detail, t->cover, !t->streamable, i);
			break;
		}
		case JOB_SEARCH_ALBUMS:
		case JOB_FAV_ALBUMS:
		case JOB_ARTIST_ALBUMS:
		case JOB_FEATURED: {
			const ytm_album_t *a = &result_albums[i];
			snprintf(detail, sizeof(detail), "%s%s%s", a->artist, a->released[0] ? " \xC2\xB7 " : "", a->released);
			make_row(a->title, detail, a->cover, false, i);
			break;
		}
		case JOB_SEARCH_ARTISTS: {
			const ytm_artist_t *a = &result_artists[i];
			snprintf(detail, sizeof(detail), "%d album", a->album_count);
			make_row(a->name, a->album_count > 0 ? detail : "", a->image, false, i);
			break;
		}
		case JOB_USER_PLAYLISTS: {
			const ytm_playlist_t *p = &result_playlists[i];
			snprintf(detail, sizeof(detail), "%s \xC2\xB7 %d", p->owner, p->track_count);
			make_row(p->name, detail, p->image, false, i);
			break;
		}
		case JOB_SEARCH_PLAYLISTS: {
			// "Curator • 36". A row that gave no song count drops the number
			// rather than printing a zero.
			const ytm_playlist_t *p = &result_playlists[i];
			char count[32] = "";
			if (p->track_count > 0) {
				snprintf(count, sizeof(count), " \xC2\xB7 %d", p->track_count);
			}
			snprintf(detail, sizeof(detail), "%s%s", p->owner, count);
			make_row(p->name, detail, p->image, false, i);
			break;
		}
		default:
			break;
		}
	}

	// Covers for the visible rows. Must run once the rows exist and LVGL has
	// computed the layout, because this reads coordinates.
	lv_obj_update_layout(list_container);
	art_request_visible();

	if (result_count == 0) {
		lv_obj_set_hidden(list_empty, false);
	} else {
		lv_obj_set_hidden(list_empty, true);
	}

	lv_label_set_text(list_title, result_title);
}

// ---------------------------------------------------------------------------
// what comes back from the worker, on the GUI thread
// ---------------------------------------------------------------------------

static void job_result_taken(void) {
	pthread_mutex_lock(&job_lock);
	result_pending = false;
	pthread_cond_broadcast(&result_taken);
	pthread_mutex_unlock(&job_lock);
}

static bool ytm_page_active(void) {
	lv_obj_t *active = lv_screen_active();
	return active == ytm_screen || active == list_screen || active == search_screen || active == login_screen ||
		   active == tsettings_screen;
}

static void job_done_cb(void *user) {
	(void)user;
	// Before reading any result_*: from here on the worker is held and nothing
	// writes underneath. It is released on the way out, in job_result_taken().
	busy_hide();

	if (result_error[0]) {
		// Login has its own page to report on. A transient popup would leave
		// the spinner turning on a code that will never arrive, with no way to
		// retry.
		if (result_kind == JOB_LOGIN_BEGIN || result_kind == JOB_LOGIN_POLL) {
			login_failed(result_error);
			job_result_taken();
			return;
		}
		// This returns without fill_list() and without switch_screen(): the
		// previous list stays on screen, so the history must stay as it was.
		// list_nav_commit() pushes the step, and only for a page actually
		// shown.
		if (job_is_list(result_kind)) {
			list_nav_drop();
		}
		if (ytm_page_active()) {
			gui_notify_popup(result_error);
		}
		page_loading = false;
		job_result_taken();
		return;
	}

	switch (result_kind) {
	case JOB_LOGIN_BEGIN:
		login_code_arrived();
		break;

	case JOB_LOGIN_POLL:
		login_poll_result();
		break;

	case JOB_PLAY:
		// Nothing: the worker already opened the player the moment the music
		// started. This runs much later -- after the next track has also been
		// prefetched, which is minutes -- and reopening it now would tear away
		// whatever page the user has since opened.
		break;

	case JOB_START_MIX:
	case JOB_PLAY_SEARCH:
		// Same as playback: the queue is already running and the player is
		// open. The list on screen stays exactly as it was.
		break;

	case JOB_FEATURED:
		// A showcase that does not answer disappears from the main page rather
		// than opening an empty list: see the comment on
		// ytm_featured_albums.
		if (result_featured_gone >= 0) {
			list_nav_drop(); // no list opens: the history does not move
			featured_gone(result_featured_gone);
			job_result_taken();
			return;
		}
		fill_list(result_from);
		page_loading = false;
		page_more = (result_count - result_from == YTM_PAGE_LIMIT) && result_count < YTM_MAX_HELD;
		// Before switch_screen(): to tell whether the page is being entered
		// from outside, the history looks at which screen is active, and must
		// see it as it was before the change.
		list_nav_commit();
		if (ytm_page_active() && lv_screen_active() != list_screen && result_from == 0) {
			switch_screen(list_screen);
		}
		break;

	default:
		fill_list(result_from);
		// A full last page probably means another one follows; a short one
		// means the list really ended and nothing more is requested. A search
		// answer states its next page outright, which is the only way its
		// twenty-row pages ever continue.
		page_loading = false;
		page_more = ((result_count - result_from == YTM_PAGE_LIMIT) || result_more) && result_count < YTM_MAX_HELD;
		list_nav_commit();
		if (ytm_page_active() && lv_screen_active() != list_screen && result_from == 0) {
			switch_screen(list_screen);
		}
		break;
	}
	job_result_taken();
}

// ---------------------------------------------------------------------------
// playback
//
// The tapped track downloads and starts on its own. The ones after it in the
// same list download while it plays and queue up as they arrive, so an album
// plays straight through without waiting for the whole thing before the first
// note.
// ---------------------------------------------------------------------------

// How many tracks to prefetch. Two and not four: a hi-res track runs to about
// a hundred and ninety megabytes, and four ahead fills the cache (and the
// card) for a queue nobody may listen to.
#define PREFETCH_AHEAD 2

// The network is slower than the track and a chunk has to arrive before
// playback starts; say so instead of leaving the screen frozen. A transient
// popup, not a blocking veil.
static void slow_start_async(void *user) {
	int seconds = (int)(intptr_t)user;
	char message[128];
	snprintf(message, sizeof(message), ytm_tr("stream_slow_connection"), seconds);
	gui_notify_popup(message);
}

static void on_slow_start(int seconds) { gui_post(slow_start_async, (void *)(intptr_t)seconds); }

// Playback stopped on a track that was not there yet: when the file arrives,
// it resumes from where it stopped.
static bool waiting_for_track;
static void requeue_with_path(int index, const char *real);

static bool track_is_playable(const char *path);
static void prefetch_urgent(const char *wanted_path);

// The file this queued track is really on the card under: the complete one,
// whatever container the manifest chose, or the one being written right now.
// False when neither exists yet. The queue names the container it guessed from
// the quality setting; the manifest decides the real one and it can differ, so
// the queue's own path is not to be trusted when opening anything.
static bool resolve_real_path(const char *path, char *out, size_t size) {
	long id = ytmcache_track_id(path);
	if (id == 0) {
		return false;
	}
	if (ytmcache_find(id, out, size)) {
		return true; // complete, under whichever extension it landed
	}
	char growing[512];
	if (ytmcache_downloading_path(growing, sizeof(growing)) && ytmcache_track_id(growing) == id &&
		growfile_is_growing(growing)) {
		snprintf(out, size, "%s", growing);
		return true;
	}
	return false;
}

static void resume_if_waiting_async(void *user) {
	(void)user;
	if (!waiting_for_track) {
		return;
	}
	// The Wi-Fi transfer is a file server running as root on the card this
	// track was just written to. Nothing starts playing under it.
	if (wifitransfer_get_enabled()) {
		return;
	}
	int index = playlist_current_index();
	char path[512];
	if (index < 0 || !playlist_path_at(index, path, sizeof(path))) {
		return;
	}
	// The queue was built before the manifest was seen, so its path may name
	// the other container. Point the queue at the file that really exists
	// before the player opens anything.
	char real[512];
	bool resolved = resolve_real_path(path, real, sizeof(real));
	if (!resolved) {
		if (ytmcache_owns(path)) {
			// Nothing to play yet: a different track arrived, not this one.
			// Logged, because when the resume does not fire this is the place
			// to look.
			fprintf(stderr, "ytm: something arrived but the queue is waiting for '%s', which is not ready\n", path);
			return;
		}
	} else {
		if (ytmcache_owns(real) && !track_is_playable(real)) {
			fprintf(stderr, "ytm: '%s' is not playable after all\n", real);
			return;
		}
		if (strcmp(real, path) != 0) {
			waiting_for_track = false;
			fprintf(stderr, "ytm: restarting the queue from slot %d with '%s'\n", index, real);
			requeue_with_path(index, real);
			return;
		}
	}
	waiting_for_track = false;
	fprintf(stderr, "ytm: restarting the queue from slot %d ('%s')\n", index, path);
	device_state_play_queue_index(index);
	player_refresh_now_playing();
}

static bool track_is_playable(const char *path) {
	long id = ytmcache_track_id(path);
	// Fully downloaded, under this name or under another container -- which
	// happens more often than on Qobuz: which container arrives is decided by
	// the manifest, only seen at play time.
	if (ytmcache_find(id, NULL, 0)) {
		return true;
	}
	// Or it is downloading right now: the decoder can read a growing file, and
	// that is how the first note plays without waiting for the end.
	//
	// Two questions, not one: growfile compares paths, the cache compares the
	// track id. Both are asked, and a disagreement is logged.
	bool growing = growfile_is_growing(path);
	bool downloading = id != 0 && ytmcache_downloading_id() == id;
	if (growing != downloading) {
		fprintf(stderr, "ytm: '%s' -- growfile says %d, the cache says %d: THEY DISAGREE\n", path, growing,
				downloading);
	}
	// Same answer the Qobuz page gives: either the file growfile follows can be
	// opened, or the cache is writing this track right now. Callers reach this
	// only with a path already resolved by resolve_real_path(), so a track that
	// is downloading under another container is not mistaken for "not ready".
	return growing || downloading;
}

// The "downloading" notice must go through gui_post.
//
// device_state calls ytmpage_prepare_track when starting a file, and it
// calls it from whatever thread it happens to be on: the UI thread when a
// finger picked the track, but also this page's worker when do_play() started
// the queue. LVGL is not reentrant and has no locks (LV_USE_OS is off), so
// drawing a popup from there is the class of fault that shows up as an
// occasional crash with no pattern.
static void downloading_note_async(void *user) {
	(void)user;
	gui_notify_popup("Downloading...");
}

bool ytmpage_prepare_track(const char *path) {
	if (!ytmcache_owns(path)) {
		waiting_for_track = false;
		return true; // not a YouTube Music file
	}
	// If another page (Qobuz) says "not yet" first, this function is not called
	// at all -- device_state stops at the first refusal. So the flag is also
	// cleared in queue_watch_cb, which runs every second regardless; a flag
	// raised here and never lowered keeps the Wi-Fi awake forever.
	char real[512];
	if (resolve_real_path(path, real, sizeof(real))) {
		if (strcmp(real, path) == 0) {
			waiting_for_track = false;
			return true;
		}
		// The queue names the container it guessed; the file is under another
		// one. Set the resume path, which requeues the corrected path -- the
		// player's queue API no longer exposes a replace-by-index call to
		// addons, and handing the decoder the stale guessed path would loop.
		fprintf(stderr, "ytm: queue path '%s' -> '%s' (requeueing)\n", path, real);
		waiting_for_track = true;
		gui_post(resume_if_waiting_async, NULL);
		return false;
	}
	// Not there. Log the reason in full: when this decision is wrong the
	// player loops, and a silent log gives no way to see it.
	fprintf(stderr, "ytm: '%s' not ready (id=%ld, downloading=%ld): stopping and requesting it\n", path,
			ytmcache_track_id(path), ytmcache_downloading_id());

	// The network is needed right now: tell the Wi-Fi idle logic before even
	// stopping playback.
	ytmcache_set_network_wanted(true);
	waiting_for_track = true;
	// Stop what was playing first, and not out of politeness: the previous
	// track is reading a file that is still downloading, and it is one of the
	// downloads prefetch_urgent() is about to abandon. Pulling the file out
	// from under the audio thread makes it report "track finished", the queue
	// advances by itself onto another missing track, and the loop starts over.
	// Stopped, there is nothing to pull out from under anyone.
	device_state_stop();
	prefetch_urgent(path);
	gui_post(downloading_note_async, NULL);
	return false;
}

// A track's cover arrives with the track, so it can land an instant after the
// player has already checked for one. If it belongs to the playing track the
// player has to be told, or the grey note stays until the next track.
static void cover_ready_async(void *user) {
	char *path = user;
	device_state_t state;
	device_state_get(&state);
	if (path && strcmp(path, state.current_file) == 0) {
		player_refresh_now_playing();
	}
	free(path);
}

static void play_started_async(void *user) {
	(void)user;
	player_refresh_now_playing();
	switch_screen(player_screen);
}


// ---------------------------------------------------------------------------
// prefetch, on its own thread
//
// Not on the worker that serves taps: prefetching waits its turn among the
// downloads (ytmcache_wait_idle), which on a real network is minutes, and
// for all that time tapping another entry would do nothing. The worker always
// responds, and this thread checks before every step whether the track it is
// fetching is still wanted.
// ---------------------------------------------------------------------------

static pthread_mutex_t prefetch_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t prefetch_ready = PTHREAD_COND_INITIALIZER;

// Which queued track to download now, as a YouTube Music track id; 0 = nothing to do.
// Written by the queue watchdog on the GUI thread, the only one that knows
// where playback is and which files already exist.
//
// An id, not a position: with shuffle on the play queue has its own order, and
// position N of the queue is not position N of the list it came from. An id
// always names the same track in any order.
static long prefetch_want_id;
static bool prefetch_started;

// The last track that failed to download and when it was tried: wait a moment
// before going at the same id again.
static long prefetch_failed_id;
static uint32_t prefetch_failed_ms;
static int prefetch_failed_count;
// Set by prefetch_urgent() under prefetch_lock: an explicit play request
// bypasses the failure backoff once, so pressing play again never waits out
// the watchdog's pause.
static long prefetch_urgent_id;
#define PREFETCH_RETRY_MS 4000
#define PREFETCH_RETRY_MAX_MS 60000

// Repeated failures of the same track (dead network or proxy) back off from
// 4 s to a minute instead of being retried every few seconds forever.
static int prefetch_retry_delay_ms(void) {
	int shift = prefetch_failed_count <= 1 ? 0 : prefetch_failed_count - 1;
	if (shift > 4) {
		shift = 4;
	}
	int delay = PREFETCH_RETRY_MS << shift;
	return delay > PREFETCH_RETRY_MAX_MS ? PREFETCH_RETRY_MAX_MS : delay;
}

static void note_prefetch_failure(long id) {
	if (prefetch_failed_id == id && prefetch_failed_count > 0) {
		if (prefetch_failed_count < 100) {
			prefetch_failed_count++;
		}
	} else {
		prefetch_failed_id = id;
		prefetch_failed_count = 1;
	}
	prefetch_failed_ms = lv_tick_get();
}

static void *prefetch_main(void *arg);

// Whether a download is still worth doing is decided by looking the track up in
// queued_tracks, not by comparing job serials: the serial is bumped by every job
// on this page, browsing included, so it says nothing about what is playing.

static void prefetch_submit(int index) {
	(void)index;
	pthread_mutex_lock(&prefetch_lock);

	if (!prefetch_started && !page_stopping) {
		pthread_t thread;
		ytm_threads_add(&page_threads);
		if (pthread_create(&thread, NULL, prefetch_main, NULL) == 0) {
			pthread_detach(thread);
			prefetch_started = true;
		} else {
			ytm_threads_done(&page_threads);
		}
	}
	pthread_cond_broadcast(&prefetch_ready);
	pthread_mutex_unlock(&prefetch_lock);
}

// The whole queued list: used by the prefetch thread, and used for on-demand
// fetches -- when playback reaches a track that has not downloaded yet, this
// is where to find what to ask YouTube Music for.
static ytm_track_t queued_tracks[YTM_MAX_HELD];
static char queued_paths[YTM_MAX_HELD][512];
static const char *queued_path_ptr[YTM_MAX_HELD];
static int queued_count;

// The track needed right now -- prev was pressed, or the queue reached one
// that was never prefetched.
//
// Two things, both of which remove seconds of waiting after a key press: the
// thread is asked immediately instead of waiting for the watchdog tick, and
// the running download is abandoned -- only one downloads at a time, and
// letting it finish means waiting a whole track before this one starts.
//
// Two things not done: never abandon while music is still playing (the caller
// stops first, see ytmpage_prepare_track), and never abandon when the
// download in progress is already the wanted track.
static void prefetch_urgent(const char *wanted_path) {
	long wanted = ytmcache_track_id(wanted_path ? wanted_path : "");
	if (wanted == 0) {
		return; // not a cache track: nothing to download
	}

	// The name stem, without extension: the real container is decided by the
	// manifest, so the file in progress for this track may be named otherwise.
	char stem[512];
	snprintf(stem, sizeof(stem), "%s", wanted_path ? wanted_path : "");
	char *dot = strrchr(stem, '.');
	if (dot) {
		*(dot + 1) = '\0'; // "<dir>/12345678."
	}
	// "Is this exact track already downloading?" asked both ways: by path to
	// growfile and by id to the cache. Abandoning the download of the very
	// track being waited for is the most expensive mistake here -- it restarts
	// from zero every time and never finishes.
	bool already_ours = (stem[0] && growfile_prefix_is_growing(stem)) || ytmcache_downloading_id() == wanted;
	if (!already_ours) {
		streamturn_abandon_all();
	} else {
		fprintf(stderr, "ytm: %ld is already downloading, not dropping it\n", wanted);
	}

	ytmcache_set_network_wanted(true);

	pthread_mutex_lock(&prefetch_lock);
	if (!page_stopping) {
		prefetch_want_id = wanted;
		prefetch_urgent_id = wanted;
	}
	pthread_cond_broadcast(&prefetch_ready);
	pthread_mutex_unlock(&prefetch_lock);
}

#define STREAM_ATTEMPTS_MAX 12

static bool client_in_list(const char *list, const char *name) {
	if (!list || !name || !name[0]) {
		return false;
	}
	size_t n = strlen(name);
	const char *p = list;
	while (*p) {
		if (*p == ',') {
			p++;
			continue;
		}
		const char *start = p;
		while (*p && *p != ',') {
			p++;
		}
		if ((size_t)(p - start) == n && strncmp(start, name, n) == 0) {
			return true;
		}
	}
	return false;
}

static bool client_add_excluded(char *list, size_t size, const char *name) {
	if (!list || size == 0 || !name || !name[0] || client_in_list(list, name)) {
		return false;
	}
	size_t used = strlen(list);
	size_t need = strlen(name) + (used ? 1 : 0);
	if (used + need + 1 > size) {
		return false;
	}
	if (used) {
		list[used++] = ',';
	}
	snprintf(list + used, size - used, "%s", name);
	return true;
}

// Resolves a playable stream (trying another player client when YouTube
// refuses the media URL with HTTP 403/429) and starts its cache download.
// The audio request always goes first; tags and cover are written by the
// caller after it has started. If `check_prefetch` is true, drops the attempt
// when the prefetch request has moved on to another track. Returns the stream
// on success (caller frees) or NULL with `err` filled.
static ytm_stream_t *stream_and_cache(const ytm_track_t *track, bool check_prefetch, char *path, size_t path_size,
									  char *err, size_t err_size) {
	char excluded[256] = "";
	for (int attempt = 0; attempt < STREAM_ATTEMPTS_MAX; attempt++) {
		// On the heap, not the stack: the struct carries the signed segment
		// URLs and runs to just under three kilobytes, which is a lot on a
		// service thread's stack (ytm.h says so, and it is that function's
		// only usage rule).
		ytm_stream_t *stream = calloc(1, sizeof(*stream));
		if (!stream) {
			snprintf(err, err_size, "%s", ytm_tr("out_of_memory"));
			return NULL;
		}
		if (!ytm_track_stream_excluding(track->id, stream, excluded[0] ? excluded : NULL)) {
			const char *why = ytm_last_error();
			if (excluded[0] && why && strstr(why, "No player client left")) {
				// All configured clients were refused for media; retry the
				// list once more with fresh player responses (a new response
				// can land on a different googlevideo backend/URL).
				excluded[0] = '\0';
				free(stream);
				continue;
			}
			snprintf(err, err_size, "%s", why && why[0] ? why : ytm_tr("download_failed"));
			free(stream);
			return NULL;
		}

		if (check_prefetch) {
			// Between manifest and download the request may already have
			// changed: fetching the manifest costs hundreds of milliseconds of
			// real network, and inside that window a next abandons everything
			// and asks for another track. A download that starts after that
			// abandon can no longer be stopped: it holds the single slot for a
			// whole file, and the track the user is looking at waits its turn.
			pthread_mutex_lock(&prefetch_lock);
			bool superseded = prefetch_want_id != 0 && prefetch_want_id != track->id;
			pthread_mutex_unlock(&prefetch_lock);
			if (superseded) {
				fprintf(stderr, "ytm: %ld no longer needed, not even starting it\n", track->id);
				snprintf(err, err_size, "%s", "no longer needed");
				free(stream);
				return NULL;
			}
		}

		// The list row's duration when it had one, otherwise the length the
		// player response stated. The cache needs it for the prebuffer and
		// keeps it for the now-playing bar until the file is complete.
		int duration = track->duration > 0 ? track->duration : stream->duration_secs;

		// Audio first: the download/prebuffer and playback must not wait for
		// the cover or metadata sidecars.
		if (ytmcache_start(track->id, stream, duration, path, path_size)) {
			return stream;
		}
		int status = ytmcache_last_http_status();
		if ((status == 403 || status == 429) && stream->client[0]) {
			fprintf(stderr, "ytm: media %ld refused via %s (HTTP %d); trying another player client\n", track->id,
					stream->client, status);
			client_add_excluded(excluded, sizeof(excluded), stream->client);
			free(stream);
			continue;
		}
		const char *why = ytmcache_last_error();
		snprintf(err, err_size, "%s", why && why[0] ? why : ytm_tr("download_failed"));
		free(stream);
		return NULL;
	}
	snprintf(err, err_size, "%s", ytm_tr("ytm_refused_playback"));
	return NULL;
}

// Prefetch of one list track while another plays: manifest, then the audio
// download starts as soon as possible; tags and cover are written after it has
// started.
static bool prepare_track(const ytm_track_t *track, char *path, size_t size, char *err, size_t err_size) {
	ytm_stream_t *stream = stream_and_cache(track, true, path, size, err, err_size);
	if (!stream) {
		return false;
	}

	// The real name against the one the queue guessed. If they differ, the
	// whole queue points at a file that does not exist -- exactly the kind of
	// thing only this line catches.
	char guessed[512];
	ytmcache_path(track->id, ytm_expected_mime(), guessed, sizeof(guessed));
	if (strcmp(guessed, path) != 0) {
		fprintf(stderr, "ytm: WARNING real name '%s' but the queue expects '%s'\n", path, guessed);
	}

	// The real MIME type from the manifest, not the guessed one: a FLAC
	// stitched back together from segments carries no tags of its own, and
	// these sidecars are all the player will have to read. They and the cover
	// follow the started audio download.
	ytmcache_write_sidecars(track->id, stream->mime, track->title, track->artist, track->album, track->album_id,
							  track->track_number, track->cover);
	free(stream);

	// Prefetched tracks count too: they occupy the card, which is what the
	// periodic cleanup has to keep in check.
	ytmcache_note_played(path);

	char *owned = strdup(path);
	if (owned) {
		gui_post(cover_ready_async, owned);
	}
	return true;
}

// Starts playback of `tracks` at `index`, queueing the whole array. Shared by
// a tap on a row (the list on screen) and by Start mix (the list that just
// arrived from the service), which differ only in where the rows come from.
static void do_play_list(const ytm_track_t *tracks, int count, int index) {
	if (index < 0 || index >= count) {
		return;
	}

	const ytm_track_t *track = &tracks[index];
	if (!track->streamable) {
		snprintf(result_error, sizeof(result_error), "%s", ytm_tr("stream_not_in_subscription"));
		return;
	}

	// Whatever was downloading for another track is no longer needed: the
	// bandwidth belongs to this one.
	streamturn_abandon_all();

	char path[512];
	char err[192] = "";
	ytm_stream_t *stream = stream_and_cache(track, false, path, sizeof(path), err, sizeof(err));
	if (!stream) {
		snprintf(result_error, sizeof(result_error), "%s", err[0] ? err : ytm_tr("download_failed"));
		return;
	}

	// Only the MIME type is still needed from the manifest, and everything
	// after this takes a while: holding three kilobytes through the queue
	// build would be three kilobytes wasted.
	char mime[sizeof(stream->mime)];
	snprintf(mime, sizeof(mime), "%s", stream->mime);
	free(stream);

	// One more track in the cache; it prunes itself from time to time.
	ytmcache_note_played(path);

	// Tags after the audio download has started, but before playback begins:
	// that is when device_state reads the metadata.
	ytmcache_write_sidecars(track->id, mime, track->title, track->artist, track->album, track->album_id,
							  track->track_number, NULL);

	// --- the queue: the whole list, not only what has downloaded ------------
	//
	// Every track's path is known before asking for the manifest: the file
	// name is the id plus the extension, and the extension is guessed from the
	// chosen quality (ytm_expected_mime). So the queue is built in full up
	// front and the files land underneath -- the thread prefetches the ones
	// ahead, and if playback reaches a missing one first, device_state asks for
	// it and it downloads then.
	//
	// The guess is less safe than on Qobuz, because the manifest decides the
	// container: if the track already exists under another name, the real one
	// is used, which ytmcache_find locates by trying the extensions.
	const char *expected = ytm_expected_mime();

	queued_count = 0;
	int start = 0;
	for (int i = 0; i < count && queued_count < YTM_MAX_HELD; i++) {
		if (!tracks[i].streamable) {
			continue; // unplayable: keep it out of the queue
		}
		if (i == index) {
			start = queued_count;
			// The tapped one has already downloaded: queue its real name.
			snprintf(queued_paths[queued_count], sizeof(queued_paths[0]), "%s", path);
		} else if (!ytmcache_find(tracks[i].id, queued_paths[queued_count], sizeof(queued_paths[0]))) {
			ytmcache_path(tracks[i].id, expected, queued_paths[queued_count], sizeof(queued_paths[0]));
		}
		queued_path_ptr[queued_count] = queued_paths[queued_count];
		queued_tracks[queued_count] = tracks[i];
		queued_count++;
	}

	if (queued_count == 0) {
		return;
	}

	// Tags for the whole queue, right away. They are text files of a few dozen
	// bytes and cost nothing (no covers here: each track's cover follows its
	// own audio start). Without them the Queue page would show the track id
	// instead of the title for everything not yet downloaded.
	for (int i = 0; i < queued_count; i++) {
		if (i == start) {
			continue; // already written, and with the real MIME type
		}
		const ytm_track_t *t = &queued_tracks[i];
		ytmcache_write_sidecars(t->id, expected, t->title, t->artist, t->album, t->album_id, t->track_number, NULL);
	}

	device_state_play_list(queued_path_ptr, queued_count, start);

	// Now Playing as soon as the prebuffer is on the card. The audio has
	// already started; the cover is one more download and must not hold the
	// page back, so it is fetched after the screen is asked for and the player
	// is refreshed when it lands.
	gui_post(play_started_async, NULL);

	ytmcache_write_sidecars(track->id, mime, track->title, track->artist, track->album, track->album_id,
							  track->track_number, track->cover);

	// The cover is on the card now, one refresh after the page appeared.
	char *cover_owned = strdup(path);
	if (cover_owned) {
		gui_post(cover_ready_async, cover_owned);
	}

	// The following tracks are prefetched on their own thread.
	prefetch_submit(start);
}

static void do_play(int index) { do_play_list(result_tracks, result_count, index); }

// The queue was built before each manifest was seen, so one entry can name
// the other container's extension than the file that really exists. The
// player's queue API has no replace-by-index call exported to addons, so the
// page keeps its own copy of the queue paths and replays the queue from the
// corrected entry when the mismatch is discovered.
static void requeue_with_path(int index, const char *real) {
	if (index < 0 || index >= queued_count) {
		return;
	}
	if (real && real[0] && strcmp(queued_paths[index], real) != 0) {
		snprintf(queued_paths[index], sizeof(queued_paths[index]), "%s", real);
		fprintf(stderr, "ytm: queue path '%s' -> '%s'\n", queued_path_ptr[index], real);
	}
	device_state_play_list(queued_path_ptr, queued_count, index);
	player_refresh_now_playing();
}

// ---------------------------------------------------------------------------

// The queue watchdog, once a second on the GUI thread.
//
// It does two things, both of which need to know where playback is -- which
// cannot be asked from another thread, because the queue belongs to the GUI.
//
//   1. tells the cache which files it must not discard (the ones still to
//      play): a fully downloaded track is no longer protected by growfile, and
//      deleting it while queued stops playback halfway through an album;
//   2. tells the prefetch thread which track to download now: the first
//      missing one between the playing track and the two after it.
static void queue_watch_cb(lv_timer_t *timer) {
	(void)timer;
	if (page_stopping) {
		return;
	}
	// A queue that is a library list holds no cache files, and walking it here
	// would be a database read per entry, once a second, for nothing. The
	// bookkeeping below still has to run: something was very likely being
	// waited for when the user started that list, and the flag keeping Wi-Fi
	// awake is only ever lowered here.
	bool library_queue = playlist_is_library_backed();
	if (library_queue) {
		ytmcache_set_protected(NULL, 0);
		waiting_for_track = false;
	}

	// Nothing further is asked of the network while the Wi-Fi transfer is on:
	// the track would land on a card a server outside this process is writing,
	// and the wait it feeds is a wait to start playing, which is what
	// switching the transfer on put a stop to. The queued files stay protected
	// below either way -- they are still the queue.
	bool transfer_on = wifitransfer_get_enabled();
	if (transfer_on) {
		waiting_for_track = false;
	}

	int count = playlist_count();
	int current = playlist_current_index();

	static char queued[YTMCACHE_PROTECTED_MAX][512];
	static const char *queued_ptr[YTMCACHE_PROTECTED_MAX];
	int protect = 0;
	for (int i = current; !library_queue && i >= 0 && i < count && protect < YTMCACHE_PROTECTED_MAX; i++) {
		if (playlist_path_at(i, queued[protect], sizeof(queued[0]))) {
			queued_ptr[protect] = queued[protect];
			protect++;
		}
	}
	if (!library_queue) {
		ytmcache_set_protected(queued_ptr, protect);
	}

	// The first missing one in the window, `current` included: if that is the
	// missing one, it is what playback is waiting for.
	//
	// The id is read from the path the queue gives for that position -- the
	// queue is what knows its own order, shuffle included. `queued_tracks[i]`
	// for the same `i` can be an entirely different track.
	long want_id = 0;
	if (!library_queue && !transfer_on && current >= 0 && queued_count > 0) {
		for (int i = current; i <= current + PREFETCH_AHEAD && i < count && want_id == 0; i++) {
			char path[512];
			if (!playlist_path_at(i, path, sizeof(path)) || !ytmcache_owns(path)) {
				continue;
			}
			long id = ytmcache_track_id(path);
			if (id != 0 && !ytmcache_find(id, NULL, 0)) {
				want_id = id;
			}
		}
	}

	pthread_mutex_lock(&prefetch_lock);
	if (want_id != prefetch_want_id) {
		prefetch_want_id = want_id;
		pthread_cond_broadcast(&prefetch_ready);
	}
	pthread_mutex_unlock(&prefetch_lock);

	// The flag that keeps the Wi-Fi awake is recomputed here, the only place
	// that reconsiders it in full. Whoever raises it (prefetch_urgent,
	// ytmpage_prepare_track) does so immediately to avoid a gap; lowering it
	// is this pass's job.
	//
	// The waiting flag only holds while the track the queue waits for is a
	// YouTube Music one. Once the queue moves to another file -- a local track, or a
	// Qobuz one -- "waiting" describes nothing: left raised it keeps the radio
	// awake forever and, when a YouTube Music download finishes, restarts a track
	// nobody is listening to any more.
	//
	// The queue is what is asked, not device_state_get().current_file:
	// audio_stop() leaves the previous track's path in current_file, so right
	// after device_state_stop() -- exactly when the wait begins -- current_file
	// still names the earlier file. The queue already points at the new track.
	if (waiting_for_track) {
		int index = playlist_current_index();
		char wanted[512];
		if (index >= 0 && playlist_path_at(index, wanted, sizeof(wanted)) && !ytmcache_owns(wanted)) {
			waiting_for_track = false;
		}
	}

	ytmcache_set_network_wanted(want_id != 0 || waiting_for_track);
}

static void *prefetch_main(void *arg) {
	(void)arg;
	thread_be_background("ytm prefetch");

	for (;;) {
		pthread_mutex_lock(&prefetch_lock);
		while (prefetch_want_id == 0 && !page_stopping) {
			pthread_cond_wait(&prefetch_ready, &prefetch_lock);
		}
		if (page_stopping) {
			prefetch_want_id = 0;
			pthread_mutex_unlock(&prefetch_lock);
			break;
		}
		long id = prefetch_want_id;
		// An explicit play request gets its turn at once, without the failure
		// pause the watchdog obeys.
		bool urgent = prefetch_urgent_id == id;
		if (urgent) {
			prefetch_urgent_id = 0;
		}
		pthread_mutex_unlock(&prefetch_lock);
		if (urgent) {
			prefetch_failed_id = 0;
			prefetch_failed_count = 0;
			prefetch_failed_ms = 0;
		}

		// A track that just failed is not retried at once: the watchdog would
		// requeue it every second, hammering YouTube Music sixty times a minute for the
		// same answer.
		if (id == prefetch_failed_id &&
			lv_tick_get() - prefetch_failed_ms < (uint32_t)prefetch_retry_delay_ms()) {
			usleep(300 * 1000);
			continue;
		}

		// From id to track: the data (title, duration, cover) is looked up by
		// searching the queued list, never by trusting a position.
		int index = -1;
		for (int i = 0; i < queued_count && index < 0; i++) {
			if (queued_tracks[i].id == id) {
				index = i;
			}
		}

		if (index < 0) {
			// Not in the queue being played: wait for the watchdog to
			// recompute rather than download for the previous queue.
			fprintf(stderr, "ytm: %ld is not in the list we know, not downloading it\n", id);
			note_prefetch_failure(id);
			pthread_mutex_lock(&prefetch_lock);
			if (prefetch_want_id == id) {
				prefetch_want_id = 0;
			}
			pthread_mutex_unlock(&prefetch_lock);
			continue;
		}

		ytm_track_t track = queued_tracks[index];
		ytmcache_wait_idle();
		if (page_stopping) {
			break;
		}

		// The request may have changed while waiting for a turn: prev is
		// pressed and another track is needed. Without this check the one
		// chosen before the wait would download, and whoever pressed would wait
		// a whole extra track.
		pthread_mutex_lock(&prefetch_lock);
		bool moved_on = prefetch_want_id != id;
		pthread_mutex_unlock(&prefetch_lock);
		if (moved_on) {
			continue;
		}

		char next_path[512];
		char prep_err[192] = "";
		bool ok = prepare_track(&track, next_path, sizeof(next_path), prep_err, sizeof(prep_err));
		if (!ok) {
			fprintf(stderr, "ytm: %ld does not download: %s\n", track.id,
					prep_err[0] ? prep_err : ytmcache_last_error());
			note_prefetch_failure(id);
		} else if (prefetch_failed_id == id) {
			prefetch_failed_id = 0;
			prefetch_failed_count = 0;
		}

		// Either way this request is done: the watchdog recomputes on its next
		// pass. Without this, a track that will not download would keep the
		// thread retrying the same one forever.
		pthread_mutex_lock(&prefetch_lock);
		if (prefetch_want_id == id) {
			prefetch_want_id = 0;
		}
		bool superseded = prefetch_want_id != 0 && prefetch_want_id != id;
		pthread_mutex_unlock(&prefetch_lock);

		// Belt and braces: if the request changed while the download was
		// already starting (the abandon passed an instant earlier and missed
		// it), what was just started is a zombie nobody else will stop. It is
		// stopped here, the only place that knows it exists.
		if (ok && superseded && ytmcache_downloading_id() == id) {
			fprintf(stderr, "ytm: %ld had started but is no longer needed, dropping it\n", id);
			// Only YouTube Music's, not everyone's: this is not a user request but
			// cleanup of a YouTube Music download that started and is no longer
			// needed. Abandoning everything here would also discard the
			// track another service is downloading to play right now.
			ytmcache_abandon_all();
		}

		if (ok && !superseded) {
			// If playback was waiting for exactly this, it can resume now.
			gui_post(resume_if_waiting_async, NULL);
		}
	}
	ytm_threads_done(&page_threads);
	return NULL;
}

// ---------------------------------------------------------------------------
// the worker thread
// ---------------------------------------------------------------------------

// What is shown on screen while waiting for the code, and what the worker saw
// at the last poll. Written by the worker, read by the GUI inside the async:
// the same rule as the result_* buffers.
static ytm_login_t login;
static ytm_login_state_t login_result;

static void *worker_main(void *arg) {
	(void)arg;

	for (;;) {
		pthread_mutex_lock(&job_lock);
		while (!have_pending && !page_stopping) {
			pthread_cond_wait(&job_ready, &job_lock);
		}
		if (page_stopping) {
			have_pending = false;
			pthread_mutex_unlock(&job_lock);
			break;
		}

		// The previous result must have been taken, or it would be overwritten.
		// Two seconds of patience and then proceed anyway: see the comment on
		// result_pending.
		if (result_pending) {
			struct timespec until;
			struct timeval now;
			gettimeofday(&now, NULL);
			until.tv_sec = now.tv_sec + 2;
			until.tv_nsec = now.tv_usec * 1000;
			while (result_pending) {
				if (pthread_cond_timedwait(&result_taken, &job_lock, &until) == ETIMEDOUT) {
					break;
				}
			}
		}

		job_t job = pending;
		have_pending = false;
		pthread_mutex_unlock(&job_lock);

		result_error[0] = '\0';
		result_kind = job.kind;
		result_featured_gone = -1;
		result_more = false;

		// The length of the list currently on screen, saved before touching
		// anything.
		//
		// The result_* buffers back the visible list: fill_list() draws the
		// rows from them, and row_clicked_cb() looks up what to do when one is
		// tapped. A failing job never calls fill_list() -- job_done_cb() shows
		// the error and returns -- so the previous rows stay on screen and the
		// count has to be put back, or `index >= result_count` would reject
		// every tap on them. Failing requests do not write into the arrays
		// (they return -1 before touching them, see ytm.c), so restoring the
		// count is enough to leave the list as it was.
		int kept_count = result_count;
		char kept_title[sizeof(result_title)];
		snprintf(kept_title, sizeof(kept_title), "%s", result_title);

		// Where this page starts. 0 is a new list; anything higher continues
		// the existing one, and only the tail of the array is written.
		int off = job.offset;
		if (off < 0 || off >= YTM_MAX_HELD) {
			off = 0;
		}
		int want = YTM_MAX_HELD - off;
		if (want > YTM_PAGE_LIMIT) {
			want = YTM_PAGE_LIMIT;
		}

		// Playback does not clear the list: what has to play is exactly the
		// track held in it, plus the ones after it to prefetch. (Clearing here
		// makes do_play() a no-op: it finds an empty list and returns
		// silently.) Nor does an extra page clear it: the old rows stay on
		// screen and usable while the new ones download.
		if (!job_keeps_list(job.kind) && off == 0) {
			result_count = 0;
			result_title[0] = '\0';
		}

		int n = 0;
		switch (job.kind) {
		case JOB_LOGIN_BEGIN:
			memset(&login, 0, sizeof(login));
			if (!ytm_login_begin(&login)) {
				snprintf(result_error, sizeof(result_error), "%s", ytm_last_error());
			}
			break;
		case JOB_LOGIN_POLL:
			login_result = ytm_login_poll(&login);
			// Only this thread knows why: ytm_last_error() is per-thread and
			// would come back empty from the GUI.
			if (login_result == YTM_LOGIN_ERROR) {
				snprintf(result_error, sizeof(result_error), "%s", ytm_last_error());
			}
			break;

		case JOB_SEARCH_TRACKS:
			n = ytm_search_tracks(job.text, off, result_tracks + off, want);
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;
		case JOB_SEARCH_ALBUMS:
			n = ytm_search_albums(job.text, off, result_albums + off, want);
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;
		case JOB_SEARCH_ARTISTS:
			n = ytm_search_artists(job.text, off, result_artists + off, want);
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;
		case JOB_SEARCH_PLAYLISTS:
			n = ytm_search_playlists(job.text, off, result_playlists + off, want);
			// A search answer is about twenty rows, not fifty: the service
			// has to say whether another page exists.
			result_more = ytm_more_pages();
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;

		case JOB_ALBUM_TRACKS:
			n = ytm_album_tracks(job.id_text, off, result_tracks + off, want);
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;
		case JOB_ARTIST_ALBUMS:
			n = ytm_artist_albums(job.id, off, result_albums + off, want);
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;
		case JOB_PLAYLIST_TRACKS:
			// The only list requested by text rather than by number: YouTube Music
			// playlists are named by UUID.
			n = ytm_playlist_tracks(job.id_text, off, result_tracks + off, want);
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;

		case JOB_FAV_TRACKS:
			n = ytm_favorite_tracks(off, result_tracks + off, want);
			snprintf(result_title, sizeof(result_title), "%s", ytm_tr("favourite_tracks"));
			break;
		case JOB_FAV_ALBUMS:
			n = ytm_favorite_albums(off, result_albums + off, want);
			snprintf(result_title, sizeof(result_title), "%s", ytm_tr("favourite_albums"));
			break;
		case JOB_USER_PLAYLISTS:
			n = ytm_user_playlists(off, result_playlists + off, want);
			snprintf(result_title, sizeof(result_title), "%s", ytm_tr("my_playlists"));
			break;
		case JOB_FEATURED:
			n = ytm_featured_albums(job.text2, off, result_albums + off, want);
			// The showcase is the only request that can fail without anything
			// being wrong: the endpoint it needs is no longer confirmed by
			// anyone (ytm.c explains at length). An error here is not shown
			// -- the row is simply removed -- and must not even reach the
			// generic check below.
			if (n <= 0) {
				result_featured_gone = job.index;
				n = 0;
			}
			snprintf(result_title, sizeof(result_title), "%.150s", job.text);
			break;

		case JOB_PLAY:
			do_play(job.index);
			break;

		case JOB_START_MIX: {
			// The tapped song first, then what YouTube Music suggests after
			// it. One request, one page: no second fetch and no refill.
			static ytm_track_t mix[YTM_MIX_MAX];
			if (job.index < 0 || job.index >= result_count) {
				snprintf(result_error, sizeof(result_error), "%s", ytm_tr("ytm_mix_failed"));
				break;
			}
			const ytm_track_t chosen = result_tracks[job.index];
			int m = ytm_start_mix(chosen.id, mix, YTM_MIX_MAX - 1);
			if (m <= 0) {
				const char *why = ytm_last_error();
				snprintf(result_error, sizeof(result_error), "%s", why && why[0] ? why : ytm_tr("ytm_mix_failed"));
				break;
			}
			static ytm_track_t queue[YTM_MIX_MAX];
			int total = 0;
			queue[total++] = chosen;
			for (int i = 0; i < m && total < YTM_MIX_MAX; i++) {
				if (mix[i].id == chosen.id) {
					continue; // the seed song appears once, at the front
				}
				bool seen = false;
				for (int j = 0; j < total && !seen; j++) {
					seen = queue[j].id == mix[i].id;
				}
				if (!seen) {
					queue[total++] = mix[i];
				}
			}
			if (total < 2) {
				snprintf(result_error, sizeof(result_error), "%s", ytm_tr("ytm_mix_failed"));
				break;
			}
			do_play_list(queue, total, 0);
			break;
		}

		case JOB_PLAY_SEARCH: {
			// The first playable hit, then what YouTube Music suggests after
			// it; the hit alone when no mix comes back.
			static ytm_track_t hits[10];
			static ytm_track_t queue[YTM_MIX_MAX];
			static ytm_track_t mix[YTM_MIX_MAX];
			int h = ytm_search_tracks(job.text, 0, hits, 10);
			int pick = -1;
			for (int i = 0; i < h && pick < 0; i++) {
				if (hits[i].streamable) {
					pick = i;
				}
			}
			if (pick < 0) {
				const char *why = h < 0 ? ytm_last_error() : NULL;
				snprintf(result_error, sizeof(result_error), "%s", why && why[0] ? why : ytm_tr("no_results"));
				break;
			}
			int total = 0;
			queue[total++] = hits[pick];
			int m = ytm_start_mix(hits[pick].id, mix, YTM_MIX_MAX - 1);
			for (int i = 0; i < m && total < YTM_MIX_MAX; i++) {
				bool seen = false;
				for (int j = 0; j < total && !seen; j++) {
					seen = queue[j].id == mix[i].id;
				}
				if (!seen) {
					queue[total++] = mix[i];
				}
			}
			do_play_list(queue, total, 0);
			break;
		}

		default:
			break;
		}

		if (n < 0) {
			snprintf(result_error, sizeof(result_error), "%s", ytm_last_error());
			n = 0;
		}
		if (!job_keeps_list(job.kind)) {
			// A job that will draw nothing -- an error, or a vanished showcase
			// -- restores what it saved: the list on screen is still the
			// previous one, and these numbers must keep describing it. Zero
			// results without an error is a real answer ("no results") and
			// stands.
			if (result_error[0] || result_featured_gone >= 0) {
				result_count = kept_count;
				snprintf(result_title, sizeof(result_title), "%s", kept_title);
			} else {
				result_from = off;
				result_count = off + n;
			}
		}

		pthread_mutex_lock(&job_lock);
		result_pending = true;
		pthread_mutex_unlock(&job_lock);
		gui_post(job_done_cb, NULL);
	}
	ytm_threads_done(&page_threads);
	return NULL;
}

static void start_worker(void) {
	if (worker_started || page_stopping) {
		return;
	}
	pthread_t thread;
	ytm_threads_add(&page_threads);
	if (pthread_create(&thread, NULL, worker_main, NULL) == 0) {
		pthread_detach(thread);
		worker_started = true;
	} else {
		ytm_threads_done(&page_threads);
	}
}

// ---------------------------------------------------------------------------
// going back
//
// All YouTube Music lists live on one reused screen: search results, an album's
// tracks, an artist's albums, favourites. The screen manager always sees the
// same screen and so has nothing to stack -- opening an album from the results
// and going back would return to the search page, skipping the results.
//
// The page keeps its own history: a stack of jobs. The chevron (and the
// gesture, which goes through the same function) consults this first; only
// when it is empty does back actually leave the page.
// ---------------------------------------------------------------------------

#define LIST_HISTORY_DEPTH 8
static job_t list_history[LIST_HISTORY_DEPTH];
static int list_history_len;
static job_t current_list_job;
static bool have_current_list;

// The list job in flight, and which direction it is going.
//
// The history moves when the result arrives, not when the request starts: a
// request that never answers is not a step, since job_done_cb() with an error
// returns without fill_list() and without switch_screen() and the previous list
// stays on screen. Pushing at request time would leave current_list_job naming
// a page nobody ever saw, and the whole stack one step out.
static job_t inflight_job;
static bool inflight_valid;
static bool inflight_is_back; // going back consumes a step instead of adding one

static bool job_is_list(job_kind_t kind) {
	return kind != JOB_PLAY && kind != JOB_START_MIX && kind != JOB_PLAY_SEARCH && kind != JOB_LOGIN_BEGIN && kind != JOB_LOGIN_POLL &&
		   kind != JOB_NONE;
}

// Jobs that start playback rather than open a list: they need the rows already
// on screen and must not be treated as a list arriving.
static bool job_keeps_list(job_kind_t kind) {
	return kind == JOB_PLAY || kind == JOB_START_MIX || kind == JOB_PLAY_SEARCH;
}

// The job put nothing on screen: navigation stays exactly as it was, and the
// next tap starts from the list currently displayed.
static void list_nav_drop(void) { inflight_valid = false; }

// The list has been drawn: now, and only now, the history moves. Call before
// switch_screen(), because it looks at which screen is active to tell whether
// the page is being entered from outside.
static void list_nav_commit(void) {
	if (!inflight_valid) {
		return;
	}
	inflight_valid = false;

	if (inflight_is_back) {
		// The step had only been peeked at: it is removed now that what it
		// named is really on screen.
		if (list_history_len > 0) {
			list_history_len--;
		}
	} else {
		// Re-reading the same list (after removing a favourite, say) is not a
		// step forward: the whole job is compared, not only the kind, or two
		// albums in a row would not stack.
		bool same = have_current_list && current_list_job.kind == inflight_job.kind &&
					current_list_job.id == inflight_job.id &&
					strcmp(current_list_job.id_text, inflight_job.id_text) == 0 &&
					strcmp(current_list_job.text, inflight_job.text) == 0;
		if (have_current_list && !same && lv_screen_active() == list_screen && list_history_len < LIST_HISTORY_DEPTH) {
			list_history[list_history_len++] = current_list_job;
		} else if (lv_screen_active() != list_screen) {
			list_history_len = 0; // entering from outside: the history restarts
		}
	}

	current_list_job = inflight_job;
	have_current_list = true;
}

// Preview for the back swipe: is there a step to consume inside the page? It
// moves nothing -- it only stops another screen's page being drawn under the
// finger.
static bool list_back_has_step(void) { return list_history_len > 0; }

static bool list_back_guard(void) {
	if (list_history_len == 0) {
		have_current_list = false;
		return false; // nothing underneath: leave the page
	}
	// The step below is only peeked at; list_nav_commit() consumes it once
	// that list has actually come back. Removing it here and then failing to
	// reload would lose that step back forever.
	job_t previous = list_history[list_history_len - 1];
	inflight_job = previous;
	inflight_valid = true;
	inflight_is_back = true;
	page_more = false;
	page_loading = false;
	start_worker();
	busy_show("loading");
	submit(&previous);
	return true;
}

static void run(const job_t *job, const char *waiting_text) {
	if (page_stopping) {
		return;
	}
	// A job opening another list while one is already open: the previous one
	// has to be remembered -- but when the new one is visible, not now.
	if (job_is_list(job->kind)) {
		inflight_job = *job;
		inflight_valid = true;
		inflight_is_back = false;
	}

	// A new list is starting: the old one's pagination must not fire while
	// waiting.
	if (job_is_list(job->kind)) {
		page_more = false;
		page_loading = false;
	}

	start_worker();
	// No veil for playback or a mix (they open the player once the music
	// starts), nor for login, which has its own spinner on the code page.
	if (!job_keeps_list(job->kind) && job->kind != JOB_LOGIN_BEGIN && job->kind != JOB_LOGIN_POLL) {
		busy_show(waiting_text);
	}
	submit(job);
}

// Another page when the scroll nears the bottom, like the radio. No veil and
// no history -- it is the same list continuing, not a new one (inflight is
// deliberately left off so list_nav_commit() does not count the continuation
// as a step forward), and the existing rows stay usable meanwhile.
static void maybe_load_more(void) {
	if (page_loading || !page_more) {
		return;
	}
	if (lv_screen_active() != list_screen || !have_current_list || !job_is_list(current_list_job.kind)) {
		return;
	}
	// A sideways drag (back, or pulling in the player) moves this list too:
	// that is not a request for more rows.
	if (player_sheet_drag_active() || switcher_back_drag_active()) {
		return;
	}
	// Less than one screen from the bottom is enough: the request takes a
	// moment, and reaching the last row only to find the list stops there is
	// exactly what this replaces.
	if (lv_obj_get_scroll_bottom(list_container) > lv_obj_get_height(list_container)) {
		return;
	}
	page_loading = true;
	job_t job = current_list_job;
	job.offset = result_count;
	start_worker();
	submit(&job);
}

// ---------------------------------------------------------------------------
// taps
// ---------------------------------------------------------------------------

static void row_clicked_cb(lv_event_t *e) {
	// A gesture that ends over a row is not a tap on the row: events bubble, so
	// the click that closes a drag arrives here too.
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	job_t job = {0};

	if ((index == ROW_SHORTCUT_ALBUMS || index == ROW_SHORTCUT_ARTISTS) && list_kind == JOB_SEARCH_TRACKS) {
		job.kind = index == ROW_SHORTCUT_ALBUMS ? JOB_SEARCH_ALBUMS : JOB_SEARCH_ARTISTS;
		snprintf(job.text, sizeof(job.text), "%s", lv_label_get_text(list_title));
		run(&job, "searching");
		return;
	}
	if (index < 0 || index >= result_count) {
		return;
	}

	switch (list_kind) {
	case JOB_SEARCH_TRACKS:
	case JOB_ALBUM_TRACKS:
	case JOB_PLAYLIST_TRACKS:
	case JOB_FAV_TRACKS:
		job.kind = JOB_PLAY;
		job.index = index;
		run(&job, NULL);
		return;

	case JOB_SEARCH_ALBUMS:
	case JOB_FAV_ALBUMS:
	case JOB_ARTIST_ALBUMS:
	case JOB_FEATURED:
		job.kind = JOB_ALBUM_TRACKS;
		snprintf(job.id_text, sizeof(job.id_text), "%s", result_albums[index].id_text);
		snprintf(job.text, sizeof(job.text), "%s", result_albums[index].title);
		run(&job, "loading");
		return;

	case JOB_SEARCH_ARTISTS:
		job.kind = JOB_ARTIST_ALBUMS;
		job.id = result_artists[index].id;
		snprintf(job.text, sizeof(job.text), "%s", result_artists[index].name);
		run(&job, "loading");
		return;

	case JOB_SEARCH_PLAYLISTS:
	case JOB_USER_PLAYLISTS:
		job.kind = JOB_PLAYLIST_TRACKS;
		snprintf(job.id_text, sizeof(job.id_text), "%s", result_playlists[index].id);
		snprintf(job.text, sizeof(job.text), "%s", result_playlists[index].name);
		run(&job, "loading");
		return;

	default:
		return;
	}
}

// ---------------------------------------------------------------------------
// search
// ---------------------------------------------------------------------------

static lv_obj_t *search_field;
static lv_obj_t *search_clear_btn; // the x that empties it
static keyboard_t *search_keyboard;
static int search_kind_index; // 0 tracks, 1 albums, 2 artists, 3 playlists
static lv_obj_t *search_pills[4];

static void paint_search_pills(void) {
	for (int i = 0; i < 4; i++) {
		bool on = i == search_kind_index;
		lv_obj_set_style_bg_color(search_pills[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(search_pills[i], 0), on ? lv_color_white() : theme()->text_primary,
									0);
	}
}

static void search_pill_cb(lv_event_t *e) {
	search_kind_index = (int)(intptr_t)lv_event_get_user_data(e);
	paint_search_pills();
}

// The x is only visible when there is something to clear.
static void refresh_search_clear(void) {
	if (!search_clear_btn) {
		return;
	}
	const char *text = lv_textarea_get_text(search_field);
	if (text && text[0]) {
		lv_obj_set_hidden(search_clear_btn, false);
	} else {
		lv_obj_set_hidden(search_clear_btn, true);
	}
}

static void search_field_changed_cb(lv_event_t *e) {
	(void)e;
	refresh_search_clear();
}

static void search_clear_cb(lv_event_t *e) {
	(void)e;
	lv_textarea_set_text(search_field, "");
	keyboard_reset(search_keyboard);
	lv_obj_add_state(search_field, LV_STATE_FOCUSED);
	lv_obj_send_event(search_field, LV_EVENT_FOCUSED, NULL);
	refresh_search_clear();
}

static void search_accept_cb(lv_event_t *e) {
	(void)e;
	const char *text = lv_textarea_get_text(search_field);
	if (!text || !*text) {
		return;
	}

	job_t job = {0};
	switch (search_kind_index) {
	case 1:
		job.kind = JOB_SEARCH_ALBUMS;
		break;
	case 2:
		job.kind = JOB_SEARCH_ARTISTS;
		break;
	case 3:
		job.kind = JOB_SEARCH_PLAYLISTS;
		break;
	default:
		job.kind = JOB_SEARCH_TRACKS;
		break;
	}
	snprintf(job.text, sizeof(job.text), "%s", text);
	run(&job, "searching");
}

static void open_search_cb(lv_event_t *e) {
	(void)e;
	lv_textarea_set_text(search_field, "");
	keyboard_reset(search_keyboard);
	lv_obj_add_state(search_field, LV_STATE_FOCUSED);
	lv_obj_send_event(search_field, LV_EVENT_FOCUSED, NULL);
	refresh_search_clear();
	switch_screen(search_screen);
}

static void build_search_page(gui_config_t *cfg) {
	search_screen = own_screen();
	lv_obj_add_style(search_screen, &theme_style_screen, 0);

	settingsrow_title(search_screen, cfg, ytm_tr("ytm_search_ytm"));
	int top = settingsrow_content_top(cfg);

	search_field = lv_textarea_create(search_screen);
	lv_textarea_set_one_line(search_field, true);
	lv_textarea_set_placeholder_text(search_field, ytm_tr("artist_album_or_track"));
	lv_obj_set_size(search_field, cfg->screen_width - 2 * cfg->padding, SC(62));
	lv_obj_set_scrollbar_mode(search_field, LV_SCROLLBAR_MODE_OFF);
	lv_obj_align(search_field, LV_ALIGN_TOP_LEFT, cfg->padding, top);
	lv_obj_add_style(search_field, &theme_style_card, 0);
	lv_obj_set_style_radius(search_field, SC(12), 0);
	lv_obj_set_style_border_width(search_field, 0, 0);
	lv_obj_set_style_shadow_width(search_field, 0, 0);
	lv_obj_set_style_pad_all(search_field, SC(14), 0);
	lv_obj_set_style_text_font(search_field, &font_ui_24, 0);
	keyboard_style_caret(search_field);
	lv_obj_add_event_cb(search_field, search_field_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

	// The x on the right edge of the field, as in local search: clears the
	// query with one tap. Hidden while the field is empty.
	search_clear_btn = lv_btn_create(search_screen);
	lv_obj_set_size(search_clear_btn, SC(56), SC(56));
	lv_obj_align(search_clear_btn, LV_ALIGN_TOP_RIGHT, -cfg->padding - 4, top + (62 - 56) / 2);
	lv_obj_set_style_bg_opa(search_clear_btn, LV_OPA_TRANSP, 0);
	lv_obj_set_style_shadow_width(search_clear_btn, 0, 0);
	lv_obj_set_style_border_width(search_clear_btn, 0, 0);
	lv_obj_set_style_pad_all(search_clear_btn, 0, 0);
	lv_obj_set_hidden(search_clear_btn, true);
	lv_obj_add_event_cb(search_clear_btn, search_clear_cb, LV_EVENT_CLICKED, NULL);

	lv_obj_t *search_clear_icon = lv_image_create(search_clear_btn);
	lv_image_set_src(search_clear_icon, &icon_clear);
	lv_obj_add_style(search_clear_icon, &theme_style_icon, 0);
	lv_obj_set_style_image_opa(search_clear_icon, LV_OPA_70, 0);
	lv_obj_center(search_clear_icon);

	// Room for it, so a long query does not run underneath.
	lv_obj_set_style_pad_right(search_field, SC(60), 0);

	// Four pills in one row, as wide as the panel allows: 140 px each where
	// there is room (a 480 px panel), a quarter of the width where there is not
	// (the AP80's 360 px), so the page never has anything to scroll sideways
	// to. A name too long for its pill scrolls inside it.
	static const char *const KINDS[] = {"search_tracks_2", "albums", "artists", "playlists"};
	const int pill_gap = 8;
	int pill_w = (cfg->screen_width - 2 * cfg->padding - 3 * pill_gap) / 4;
	if (pill_w > 140) {
		pill_w = 140;
	}
	const lv_font_t *pill_font = pill_w < 130 ? &font_ui_18 : &font_ui_20;
	for (int i = 0; i < 4; i++) {
		lv_obj_t *pill = lv_btn_create(search_screen);
		lv_obj_set_size(pill, pill_w, SC(52));
		lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_shadow_width(pill, 0, 0);
		lv_obj_set_style_border_width(pill, 0, 0);
		lv_obj_set_style_pad_hor(pill, SC(10), 0);
		lv_obj_align(pill, LV_ALIGN_TOP_LEFT, cfg->padding + i * (pill_w + pill_gap), top + 78);
		lv_obj_add_event_cb(pill, search_pill_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

		lv_obj_t *label = lv_label_create(pill);
		lv_label_set_text(label, ytm_tr(KINDS[i]));
		lv_obj_set_style_text_font(label, pill_font, 0);
		lv_obj_set_width(label, pill_w - 20);
		lv_obj_set_height(label, lv_font_get_line_height(pill_font));
		lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
		scrolltext_apply(label);
		lv_obj_center(label);
		search_pills[i] = pill;
	}
	lv_obj_set_scroll_dir(search_screen, LV_DIR_VER);
	paint_search_pills();

	search_keyboard = keyboard_create(search_screen, cfg->screen_width, SC(316), search_field, NULL, "ok",
									  search_accept_cb, NULL);
	switcher_attach_back_gesture(search_screen);
	theme_register_refresh(paint_search_pills);
}

// ---------------------------------------------------------------------------
// login
//
// Nothing is typed here: YouTube Music closed direct login for third-party programs,
// and what remains is the device-code flow (see ytm.h). The player asks for
// a code, shows it in large type, and the user enters it on a phone; meanwhile
// YouTube Music is polled every few seconds to see whether anyone has.
//
// The polls are made by the worker, one at a time, and paced by an LVGL timer
// on the GUI thread: a sleep-and-retry loop inside a single job would hold the
// worker for the whole life of the code, which is minutes.
//
// The polling stops when the page is left, or it would be one request every two
// seconds forever, and sooner or later a login succeeding by itself on a page
// nobody is looking at.
// ---------------------------------------------------------------------------

static lv_obj_t *login_hint;
// The login QR. 200 px on a 480 px screen: large enough for a camera to read
// it from half a metre, small enough to leave room for the written code below.
#define LOGIN_QR_SIZE SC(200)
// The quiet zone, the white border around it. The standard asks for four
// modules; here it is a fixed border, which works better at this size.
#define LOGIN_QR_QUIET SC(10)

static lv_obj_t *login_qr;
static lv_obj_t *login_url;
static lv_obj_t *login_code;
static lv_obj_t *login_spin;
static lv_obj_t *login_message;
static lv_obj_t *login_retry;

static lv_timer_t *login_timer;
static int login_elapsed;	// seconds since the code arrived
static bool login_active;	// the page is open and the flow is running
static bool login_polling;	// a poll is in flight: never two at once

static void login_set_visible(lv_obj_t *widget, bool visible) {
	if (!widget) {
		return;
	}
	if (visible) {
		lv_obj_set_hidden(widget, false);
	} else {
		lv_obj_set_hidden(widget, true);
	}
}

static void login_stop(void) {
	login_active = false;
	login_polling = false;
	if (login_timer) {
		lv_timer_delete(login_timer);
		login_timer = NULL;
	}
}

// The flow ended without signing in: say what happened and leave a way to
// retry. Without the button the only way out would be to go back and re-enter,
// which on an expired code is what nine users in ten want to do.
static void login_ended(const char *message) {
	login_stop();
	lv_label_set_text(login_hint, "");
	lv_label_set_text(login_message, message && message[0] ? message : ytm_tr("ytm_sign_in_failed"));
	login_set_visible(login_qr, false);
	login_set_visible(login_url, false);
	login_set_visible(login_code, false);
	login_set_visible(login_spin, false);
	login_set_visible(login_message, true);
	login_set_visible(login_retry, true);
}

static void login_failed(const char *why) {
	if (!login_active) {
		return; // the page is gone: nobody left here to tell
	}
	login_ended(why);
}

static void login_poll_result(void) {
	login_polling = false;
	// A successful answer counts even if the page stopped waiting meanwhile:
	// the tokens are already written and the user is signed in, and ignoring it
	// would show "code expired" to someone who typed the code in time.
	if (!login_active && login_result != YTM_LOGIN_OK) {
		return;
	}
	switch (login_result) {
	case YTM_LOGIN_PENDING:
		break; // nobody has typed it yet: keep polling
	case YTM_LOGIN_OK:
		login_stop();
		rebuild_home();
		if (lv_screen_active() == login_screen) {
			switch_screen(ytm_screen);
		}
		toast_success("Signed in");
		break;
	case YTM_LOGIN_EXPIRED:
		login_ended(ytm_tr("ytm_the_code_has_expired"));
		break;
	case YTM_LOGIN_ERROR:
	default:
		// Only reached when the worker could not say why: when it can, the
		// answer goes through result_error and login_failed().
		login_ended(NULL);
		break;
	}
}

static void login_tick_cb(lv_timer_t *timer) {
	(void)timer;
	if (!login_active) {
		return;
	}
	login_elapsed++;

	// The code has a lifetime after which YouTube Music stops recognising it; polling
	// past that point is pure traffic.
	if (login.expires_secs > 0 && login_elapsed >= login.expires_secs) {
		login_ended(ytm_tr("ytm_the_code_has_expired"));
		return;
	}

	int interval = login.interval_secs > 0 ? login.interval_secs : 2;
	if (login_elapsed % interval != 0) {
		return;
	}
	if (login_polling) {
		return; // the previous poll has not come back yet
	}

	login_polling = true;
	job_t job = {0};
	job.kind = JOB_LOGIN_POLL;
	run(&job, NULL);
}

// The code arrived: show it, and start the countdown from here.
static void login_code_arrived(void) {
	if (!login_active) {
		return;
	}
	lv_label_set_text(login_code, login.user_code);
	login_set_visible(login_code, true);

	// The QR first: if it generates, the written URL is unnecessary and the
	// wording changes accordingly -- scan, not type.
	bool qr_ok = login_qr && login.verification_url[0] &&
				 lv_qrcode_update(login_qr, login.verification_url, (uint32_t)strlen(login.verification_url)) ==
					 LV_RESULT_OK;

	login_set_visible(login_qr, qr_ok);
	login_set_visible(login_url, !qr_ok);
	if (qr_ok) {
		lv_label_set_text(login_hint, ytm_tr("ytm_login_qr_note"));
	} else {
		lv_label_set_text(login_hint, ytm_tr("ytm_login_address_note"));
		lv_label_set_text(login_url, login.verification_url);
	}
	login_set_visible(login_spin, true);
	login_set_visible(login_message, false);
	login_set_visible(login_retry, false);

	login_elapsed = 0;
	if (!login_timer) {
		login_timer = lv_timer_create(login_tick_cb, 1000, NULL);
	}
}

static void login_start(void) {
	login_stop();
	login_active = true;
	login_elapsed = 0;

	lv_label_set_text(login_hint, ytm_tr("ytm_asking_code"));
	lv_label_set_text(login_url, "");
	lv_label_set_text(login_code, "");
	login_set_visible(login_url, false);
	login_set_visible(login_code, false);
	login_set_visible(login_spin, true);
	login_set_visible(login_message, false);
	login_set_visible(login_retry, false);

	job_t job = {0};
	job.kind = JOB_LOGIN_BEGIN;
	run(&job, NULL);
}

static void login_retry_cb(lv_event_t *e) {
	(void)e;
	if (switcher_back_drag_active()) {
		return;
	}
	login_start();
}

// The page is leaving: the polling stops here, however it was left (chevron,
// gesture, or a successful login).
static void login_unloaded_cb(lv_event_t *e) {
	(void)e;
	login_stop();
}

static void paint_login(void) {
	if (!login_url) {
		return;
	}
	lv_obj_set_style_text_color(login_url, theme()->accent, 0);
	lv_obj_set_style_text_color(login_code, theme()->text_primary, 0);
	lv_obj_set_style_bg_color(login_retry, theme()->accent, 0);
	lv_obj_set_style_text_color(lv_obj_get_child(login_retry, 0), lv_color_white(), 0);
}

static void build_login_page(gui_config_t *cfg) {
	login_screen = own_screen();
	lv_obj_add_style(login_screen, &theme_style_screen, 0);

	settingsrow_title(login_screen, cfg, ytm_tr("ytm_sign_in_to_ytm"));
	int top = settingsrow_content_top(cfg);

	// A single centred column: there is nothing to touch here except the retry
	// button, and everything on it has to be readable from a distance with a
	// phone in hand.
	lv_obj_t *box = lv_obj_create(login_screen);
	lv_obj_set_size(box, cfg->screen_width - 2 * cfg->padding, LV_SIZE_CONTENT);
	lv_obj_align(box, LV_ALIGN_TOP_MID, 0, top + 20);
	lv_obj_set_style_bg_opa(box, 0, 0);
	lv_obj_set_style_border_width(box, 0, 0);
	lv_obj_set_style_pad_all(box, 0, 0);
	lv_obj_set_style_pad_row(box, SC(22), 0);
	lv_obj_set_scrollable(box, false);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

	login_hint = lv_label_create(box);
	lv_label_set_long_mode(login_hint, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(login_hint, lv_pct(100));
	lv_obj_set_style_text_align(login_hint, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(login_hint, &theme_style_text, 0);
	lv_obj_set_style_text_font(login_hint, &font_ui_20, 0);
	lv_label_set_text(login_hint, "");

	// The QR, which is the URL. It encodes verificationUriComplete, the one
	// that already carries the code, so the phone lands on the filled-in page
	// without anything being typed.
	//
	// Fixed black and white, not theme colours: a QR is an optical target, and
	// drawing it in the accent colour on a dark background gives a contrast a
	// camera may not resolve. The white border is not decoration: the quiet
	// zone is part of the standard, and without it many readers will not lock
	// onto the code.
	login_qr = lv_qrcode_create(box);
	lv_qrcode_set_size(login_qr, LOGIN_QR_SIZE);
	lv_qrcode_set_dark_color(login_qr, lv_color_black());
	lv_qrcode_set_light_color(login_qr, lv_color_white());
	lv_obj_set_style_border_color(login_qr, lv_color_white(), 0);
	lv_obj_set_style_border_width(login_qr, LOGIN_QR_QUIET, 0);
	lv_obj_set_style_bg_color(login_qr, lv_color_white(), 0);
	lv_obj_set_style_bg_opa(login_qr, LV_OPA_COVER, 0);

	// The written URL stays as a fallback, shown only when the QR could not be
	// generated. A login flow that cannot start because a library refused,
	// with no other way in, would be a dead end.
	login_url = lv_label_create(box);
	lv_label_set_long_mode(login_url, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(login_url, lv_pct(100));
	lv_obj_set_style_text_align(login_url, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_style_text_font(login_url, &font_ui_26, 0);
	lv_label_set_text(login_url, "");

	// The code below, bold and on one line: the fallback for anyone who cannot
	// scan the QR, read from a distance while typing on a phone. LONG_CLIP and
	// not WRAP -- five letters broken in half are worse than five small
	// letters -- and the extra letter spacing keeps adjacent characters from
	// being confused while copying.
	login_code = lv_label_create(box);
	lv_label_set_long_mode(login_code, LV_LABEL_LONG_CLIP);
	lv_obj_set_style_text_font(login_code, &font_ui_36_bold, 0);
	lv_obj_set_style_text_letter_space(login_code, SC(5), 0);
	lv_label_set_text(login_code, "");

	login_spin = spinner_create(box, &icon_loader_big);

	login_message = lv_label_create(box);
	lv_label_set_long_mode(login_message, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(login_message, lv_pct(100));
	lv_obj_set_style_text_align(login_message, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(login_message, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(login_message, &font_ui_20, 0);
	lv_label_set_text(login_message, "");

	login_retry = lv_btn_create(box);
	lv_obj_set_size(login_retry, LV_SIZE_CONTENT, SC(56));
	lv_obj_set_style_pad_hor(login_retry, SC(22), 0);
	lv_obj_set_style_radius(login_retry, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_shadow_width(login_retry, 0, 0);
	lv_obj_set_style_border_width(login_retry, 0, 0);
	lv_obj_add_event_cb(login_retry, login_retry_cb, LV_EVENT_CLICKED, NULL);

	lv_obj_t *retry_label = lv_label_create(login_retry);
	lv_label_set_text(retry_label, ytm_tr("ytm_ask_for_a_new_code"));
	lv_obj_set_style_text_font(retry_label, &font_ui_20, 0);
	lv_obj_center(retry_label);

	login_set_visible(login_url, false);
	login_set_visible(login_code, false);
	login_set_visible(login_spin, false);
	login_set_visible(login_message, false);
	login_set_visible(login_retry, false);

	lv_obj_t *note = lv_label_create(login_screen);
	lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(note, cfg->screen_width - 2 * cfg->padding);
	lv_obj_align(note, LV_ALIGN_BOTTOM_MID, 0, -cfg->padding - 10);
	lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(note, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(note, &font_ui_18, 0);
	lv_label_set_text(note, ytm_tr("ytm_login_privacy_note"));

	paint_login();
	theme_register_refresh(paint_login);
	lv_obj_add_event_cb(login_screen, login_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, NULL);
	switcher_attach_back_gesture(login_screen);
}

static void open_login_cb(lv_event_t *e) {
	(void)e;
	switch_screen(login_screen);
	login_start();
}

// ---------------------------------------------------------------------------
// the main page
// ---------------------------------------------------------------------------

static lv_obj_t *home_container;
static lv_obj_t *settings_btn;
static lv_obj_t *search_btn;

// The showcases YouTube Music offers, with the short name ytm.c expects.
static const char *const FEATURED_TYPES[3] = {"new", "top", "recommended"};
static const char *const FEATURED_NAMES[3] = {"new_releases", "ytm_most_streamed", "ytm_recommended_for_you"};

// The showcases this session found empty. A showcase that answered with
// nothing is not offered again: the endpoint behind it is the only one in all
// of ytm.c that no other program still uses, and a row that leads to the
// same nothing every time is worse than no row.
//
// Not permanent, though: this is cleared on every return to the main page. From
// here the difference between "YouTube Music retired this showcase" and "the Wi-Fi
// dropped a packet" is invisible, so a single bad moment must not cost a row
// until the player is restarted.
static bool featured_hidden[3];

#define QUALITY_COUNT 2
static const int QUALITY_VALUES[QUALITY_COUNT] = {YTM_QUALITY_OPUS160, YTM_QUALITY_AAC128};
static const char *const QUALITY_NAMES[QUALITY_COUNT] = {"ytm_opus_160", "ytm_aac_128"};

// The two corner buttons: the gear (YouTube Music settings) and the magnifier. Shown
// only when signed in, because otherwise there is nothing to configure and
// nothing to search.
static void update_corner_buttons(void) {
	bool visible = ytm_configured();
	lv_obj_t *const buttons[] = {settings_btn, search_btn};
	for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); i++) {
		if (!buttons[i]) {
			continue;
		}
		if (visible) {
			lv_obj_set_hidden(buttons[i], false);
		} else {
			lv_obj_set_hidden(buttons[i], true);
		}
	}
}

// Same shape as the Music page corner buttons: 56 px, transparent, aligned top
// right and stepped leftwards one by one.
static lv_obj_t *corner_button(gui_config_t *cfg, int slot, const lv_image_dsc_t *glyph, lv_event_cb_t cb) {
	lv_obj_t *button = lv_btn_create(ytm_screen);
	lv_obj_set_size(button, SC(56), SC(56));
	lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(button, 0, 0);
	lv_obj_set_style_shadow_width(button, 0, 0);
	lv_obj_set_style_pad_all(button, 0, 0);
	lv_obj_align(button, LV_ALIGN_TOP_RIGHT, -cfg->padding - slot * (56 + 6), cfg->padding + cfg->top_bar_height);

	lv_obj_t *icon = lv_image_create(button);
	lv_image_set_src(icon, glyph);
	lv_obj_add_style(icon, &theme_style_icon, 0);
	lv_obj_center(icon);

	lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, NULL);
	return button;
}

// ---------------------------------------------------------------------------
// YouTube Music settings
//
// The corner holds the gear (as on the Music page) and the magnifier; this
// page holds what is done once a year: quality as pills, like every other
// choice between alternatives in this interface, and sign-out as a row.
// ---------------------------------------------------------------------------

static lv_obj_t *quality_pills[QUALITY_COUNT];

static void quality_refresh(void) {
	int current = ytm_get_quality();
	for (int i = 0; i < QUALITY_COUNT; i++) {
		if (!quality_pills[i]) {
			continue;
		}
		bool on = QUALITY_VALUES[i] == current;
		lv_obj_set_style_bg_color(quality_pills[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(quality_pills[i], 0), on ? lv_color_white() : theme()->text_primary,
									0);
	}
}

static void quality_pick_cb(lv_event_t *e) {
	if (switcher_back_drag_active()) {
		return;
	}
	ytm_set_quality((int)(intptr_t)lv_event_get_user_data(e));
	quality_refresh();
}

static void do_logout(void *user) {
	(void)user;
	ytm_logout();
	// The remembered favourites and playlists belonged to that account; under
	// another user they would be lies.
	ytmsync_forget();
	// And the tracks downloaded for that account are of no use to anyone.
	ytmcache_clear();
	// Not the covers: that directory is shared with other services (see listart.h),
	// and clearing it here would force a service unrelated to this sign-out to
	// download its own again.
	rebuild_home();
	toast_success("Signed out");
}

static void logout_cb(lv_event_t *e) {
	(void)e;
	// Just the question. The downloaded tracks do go, but they are transient
	// files the user never put there and does not know they have: mentioning
	// it here would make them weigh a decision over something that is not
	// theirs.
	char message[160];
	snprintf(message, sizeof(message), ytm_tr("sign_out_confirm_note"), ytm_display_name());
	confirm_show(ytm_tr("ytm_sign_out_of_ytm"), message, "Sign out", do_logout, NULL);
}

static void open_settings_cb(lv_event_t *e) {
	(void)e;
	quality_refresh();
	switch_screen(tsettings_screen);
}

static void build_settings_page(gui_config_t *cfg) {
	tsettings_screen = own_screen();
	lv_obj_t *container = settingsrow_page(tsettings_screen, cfg, ytm_tr("ytm_settings"));

	// Quality: a card with the name on top and the four pills below, exactly
	// like "DSD output" or "Replay gain" on the Music page.
	lv_obj_t *card = lv_obj_create(container);
	lv_obj_set_width(card, lv_pct(100));
	lv_obj_set_height(card, LV_SIZE_CONTENT);
	lv_obj_add_style(card, &theme_style_card, 0);
	lv_obj_set_style_radius(card, SC(12), 0);
	lv_obj_set_style_border_width(card, 0, 0);
	lv_obj_set_style_shadow_width(card, 0, 0);
	lv_obj_set_style_pad_all(card, SC(20), 0);
	lv_obj_set_style_pad_row(card, SC(18), 0);
	lv_obj_set_scrollable(card, false);
	lv_obj_set_event_bubble(card, true);
	lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *name = lv_label_create(card);
	lv_label_set_text(name, ytm_tr("audio_quality"));
	lv_obj_add_style(name, &theme_style_text, 0);
	lv_obj_set_style_text_font(name, &font_ui_24, 0);

	lv_obj_t *pills = lv_obj_create(card);
	lv_obj_set_size(pills, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(pills, 0, 0);
	lv_obj_set_style_border_width(pills, 0, 0);
	lv_obj_set_style_pad_all(pills, 0, 0);
	lv_obj_set_style_pad_gap(pills, 12, 0);
	lv_obj_set_scrollable(pills, false);
	lv_obj_set_event_bubble(pills, true);
	lv_obj_set_flex_flow(pills, LV_FLEX_FLOW_ROW_WRAP);
	lv_obj_set_flex_align(pills, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);

	for (int i = 0; i < QUALITY_COUNT; i++) {
		lv_obj_t *btn = lv_btn_create(pills);
		lv_obj_set_size(btn, LV_SIZE_CONTENT, SC(56));
		lv_obj_set_style_pad_hor(btn, SC(22), 0);
		lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_shadow_width(btn, 0, 0);
		lv_obj_set_style_border_width(btn, 0, 0);
		lv_obj_add_event_cb(btn, quality_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)QUALITY_VALUES[i]);

		// These names go through ytm_tr(): half of each is a translatable word,
		// not an acronym.
		lv_obj_t *label = lv_label_create(btn);
		lv_label_set_text(label, ytm_tr(QUALITY_NAMES[i]));
		lv_obj_set_style_text_font(label, &font_ui_22, 0);
		lv_obj_center(label);

		quality_pills[i] = btn;
	}

	settingsrow_action(container, "Sign out", logout_cb, NULL);

	quality_refresh();
	theme_register_refresh(quality_refresh);
	switcher_attach_back_gesture(tsettings_screen);
}

static void simple_job_cb(lv_event_t *e) {
	job_t job = {0};
	job.kind = (job_kind_t)(intptr_t)lv_event_get_user_data(e);
	run(&job, "loading");
}

static void featured_job_cb(lv_event_t *e) {
	int slot = (int)(intptr_t)lv_event_get_user_data(e);
	if (slot < 0 || slot >= 3) {
		return;
	}
	job_t job = {0};
	job.kind = JOB_FEATURED;
	job.index = slot;
	snprintf(job.text2, sizeof(job.text2), "%s", FEATURED_TYPES[slot]);
	snprintf(job.text, sizeof(job.text), "%s", ytm_tr(FEATURED_NAMES[slot]));
	run(&job, "loading");
}

// Called on returning to the main page: every showcase is tried again. It
// costs three requests that almost always succeed, and removes the case where
// a row disappears forever because of a one-second disconnection.
static void featured_reset(void) {
	for (int i = 0; i < 3; i++) {
		featured_hidden[i] = false;
	}
}

static void featured_gone(int slot) {
	if (slot < 0 || slot >= 3) {
		return;
	}
	featured_hidden[slot] = true;
	rebuild_home();
	// The row disappears and nothing else happens: no warning, because the
	// showcases are a bonus and an apology screen where a row of covers should
	// be is worse than one row fewer. The next entry to the page retries; see
	// the comment on featured_hidden.
}

// The "Wi-Fi settings" row of the no-network notice, as on the transfer page:
// it leads where the problem is fixed.
static void open_wifi_settings_cb(lv_event_t *e) {
	(void)e;
	switch_screen(wifisettings_screen);
}

// Whether the network is really there. YouTube Music has nothing to show without it:
// every list comes from the server, and with no IP address each request ends
// in a generic error that does not tell the user what they need to know.
static bool wifi_is_connected(void) {
#ifdef HOST_BUILD
	// The simulator runs on a machine that has a network but no wlan0; without
	// this the page could not be tested.
	return true;
#else
	wifi_status_t status;
	wifi_get_status(&status);
	return status.state == WIFI_STATE_CONNECTED && status.ip[0] != '\0';
#endif
}

static void rebuild_home(void) {
	lv_obj_clean(home_container);

	if (!ytm_configured()) {
		update_corner_buttons();
		lv_obj_t *note = lv_label_create(home_container);
		lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
		lv_obj_set_width(note, lv_pct(100));
		lv_obj_add_style(note, &theme_style_text_dim, 0);
		lv_obj_set_style_text_font(note, &font_ui_20, 0);
		lv_label_set_text(note, ytm_tr("api_keys_unavailable"));
		return;
	}

	// The network comes before the login, and not the other way round: signing
	// in is a conversation with YouTube Music's servers, so with no network the "Sign
	// in" row could only fail. The notice says what is actually missing.
	if (!wifi_is_connected()) {
		update_corner_buttons();
		// The same notice as the Wi-Fi transfer page: centred message, with a
		// "Wi-Fi settings" row below that leads where it is fixed.
		lv_obj_t *note = lv_label_create(home_container);
		lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
		lv_obj_set_width(note, lv_pct(100));
		lv_obj_add_style(note, &theme_style_text, 0); // normal colour: it is an instruction
		lv_obj_set_style_text_font(note, &font_ui_22, 0);
		lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_style_pad_hor(note, SC(4), 0);
		lv_obj_set_style_pad_top(note, SC(14), 0);
		lv_label_set_text(note, ytm_tr("enable_wi_fi_first"));
		lv_obj_t *row = settingsrow_add(home_container, ytm_tr("wi_fi_settings"), NULL, open_wifi_settings_cb, NULL);
		lv_obj_set_style_margin_top(row, SC(16), 0);
		return;
	}

	// Unlike Tidal, YouTube Music answers searches without an account, so the
	// page is usable signed out: search (the magnifier) and new releases. The
	// account rows appear only once signed in, and signing in is offered only
	// when an OAuth client pair is in Addons/youtubemusic/settings.ini.
	settingsrow_add(home_container, ytm_tr("ytm_search_ytm"), NULL, open_search_cb, NULL);
	if (ytm_logged_in()) {
		settingsrow_add(home_container, ytm_tr("ytm_liked_songs"), NULL, simple_job_cb, (void *)(intptr_t)JOB_FAV_TRACKS);
		settingsrow_add(home_container, ytm_tr("favourite_albums"), NULL, simple_job_cb, (void *)(intptr_t)JOB_FAV_ALBUMS);
		settingsrow_add(home_container, ytm_tr("my_playlists"), NULL, simple_job_cb, (void *)(intptr_t)JOB_USER_PLAYLISTS);
	} else if (ytm_can_sign_in()) {
		settingsrow_add(home_container, "Sign in", NULL, open_login_cb, NULL);
	}
	for (int i = 0; i < 1; i++) { // only "new": see ytm_featured_albums()
		if (featured_hidden[i]) {
			continue;
		}
		settingsrow_add(home_container, ytm_tr(FEATURED_NAMES[i]), NULL, featured_job_cb, (void *)(intptr_t)i);
	}

	update_corner_buttons();
}

// "Show album" in the player, for a YouTube Music track: opens the album's track list
// as if reached from search. The job is the usual JOB_ALBUM_TRACKS.
bool ytmpage_open_album(const char *album_id, const char *title) {
	if (!album_id || !album_id[0]) {
		return false;
	}
	job_t job = {0};
	job.kind = JOB_ALBUM_TRACKS;
	snprintf(job.id_text, sizeof(job.id_text), "%s", album_id);
	snprintf(job.text, sizeof(job.text), "%s", title && title[0] ? title : ytm_tr("ytm"));
	run(&job, "loading");
	return true;
}

// The service table's "Show album" hook: opens the album's track list and
// returns the screen back should lead to (ytmpage.h's ytmpage_open_album only
// reports whether the job was submitted). The history starts fresh because the
// player opened this from outside the page.
static void *ytmpage_service_open_album(const char *album_id, const char *title) {
	if (!album_id || !album_id[0] || !list_screen || page_stopping) {
		return NULL;
	}
	list_history_len = 0;
	have_current_list = false;
	if (!ytmpage_open_album(album_id, title)) {
		return NULL;
	}
	switch_screen(list_screen);
	return list_screen;
}

static void home_loaded_cb(lv_event_t *e) {
	(void)e;
	// The card may have been inserted or removed since the page was built, and
	// without a card there is nowhere to download to.
	if (page_addon_dir && page_addon_dir[0]) {
		ytmcache_set_root(page_addon_dir);
	}
	listart_set_root(storage_sd_root());

	// Every showcase is tried again: the one that did not answer last time may
	// well have been a one-second disconnection.
	featured_reset();

	// The page is rebuilt on every open, not once at startup. Everything it
	// depends on can have changed while elsewhere: the network, the keys, and
	// -- more so than on Qobuz -- the login, because a YouTube Music token lasts a
	// week and the automatic refresh may have failed.
	rebuild_home();
}

// ---------------------------------------------------------------------------

static void build_list_page(gui_config_t *cfg) {
	list_screen = own_screen();
	lv_obj_add_event_cb(list_screen, list_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	lv_obj_add_event_cb(list_screen, list_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, NULL);
	list_container = settingsrow_page(list_screen, cfg, ytm_tr("ytm"));
	list_title = settingsrow_page_title(list_screen);

	list_empty = lv_label_create(list_screen);
	lv_label_set_text(list_empty, ytm_tr("no_results"));
	lv_obj_set_style_text_align(list_empty, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(list_empty, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(list_empty, &font_ui_24, 0);
	lv_obj_align(list_empty, LV_ALIGN_TOP_MID, 0, settingsrow_content_top(cfg) + 100);
	lv_obj_set_hidden(list_empty, true);

	lv_obj_add_event_cb(list_container, list_scrolled_cb, LV_EVENT_SCROLL, NULL);
	switcher_attach_back_gesture(list_screen);
	switcher_set_back_guard(list_screen, list_back_guard);
	switcher_set_back_guard_peek(list_screen, list_back_has_step);
	// The leftward drag that pulls in the player, as on every other browsable
	// page.
	player_sheet_attach_drag(list_screen, true);
	player_sheet_attach_drag(list_container, true);
}

void ytmpage_init(gui_config_t *cfg, const char *addon_id, const char *addon_dir) {
	page_owner = addon_id;
	page_addon_dir = addon_dir;
	page_stopping = false;
	worker_started = false;
	prefetch_started = false;
	prefetch_want_id = 0;
	prefetch_failed_id = 0;
	prefetch_failed_ms = 0;
	prefetch_failed_count = 0;
	prefetch_urgent_id = 0;
	waiting_for_track = false;
	have_pending = false;
	result_pending = false;
	queued_count = 0;
	list_history_len = 0;
	have_current_list = false;
	menu_index = -1;

	ytm_screen = own_screen();
	home_container = settingsrow_page(ytm_screen, cfg, "YouTube Music");

	// Two buttons top right, like the Music page gear. The title has to be
	// told the corner is taken, or its text runs underneath them.
	settingsrow_title_corner_slots(settingsrow_page_title(ytm_screen), cfg, 2);
	settings_btn = corner_button(cfg, 0, &icon_music_settings, open_settings_cb);
	search_btn = corner_button(cfg, 1, &icon_search, open_search_cb);

	build_list_page(cfg);
	build_search_page(cfg);
	build_settings_page(cfg);
	build_login_page(cfg);
	build_busy_layer(cfg);
	ytmcache_set_slow_start_cb(on_slow_start);

	// "Can this file play right now?". Added, not set: device_state keeps a
	// list of these precisely because there are two services, so the Qobuz one
	// sits alongside without either overriding the other. A path that is not
	// a YouTube Music one returns true immediately.
	device_state_add_prepare_cb(ytmpage_prepare_track);
	hooks_installed = true;
	// "Show album" from the player's track menu; the badge stays NULL.
	ytmservice_attach_open_album(ytmpage_service_open_album);

	// The queue watchdog: tells the prefetch thread how far the ready tracks
	// reach. One second is enough -- these are tracks, not frames.
	queue_watch_timer = lv_timer_create(queue_watch_cb, 1000, NULL);
	power_slow_in_standby(queue_watch_timer, 5000);
	// Created paused: the first cover request resumes it.
	art_timer = lv_timer_create(art_poll_cb, 120, NULL);
	lv_timer_pause(art_timer);
	art_drop_timer = lv_timer_create(art_drop_cb, ART_DROP_DELAY_MS, NULL);
	lv_timer_pause(art_drop_timer);
	listart_set_root(storage_sd_root());

	if (page_addon_dir && page_addon_dir[0]) {
		ytmcache_set_root(page_addon_dir);
	}
	rebuild_home();

	lv_obj_add_event_cb(ytm_screen, home_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(ytm_screen);
	player_sheet_attach_drag(ytm_screen, true);
	player_sheet_attach_drag(home_container, true);
}

// ---------------------------------------------------------------------------
// stopping the page
//
// See addon.h, "Unloading": GUI thread, once. Returns false when a bounded wait
// found a worker still inside the library -- the shell then keeps the mapping
// rather than dlclose() it under a running thread.
// ---------------------------------------------------------------------------

bool ytmpage_stop(void) {
	// 1. Both workers wake and leave, and entry points that could submit one
	// more job refuse from here on.
	pthread_mutex_lock(&job_lock);
	page_stopping = true;
	have_pending = false;
	pthread_cond_broadcast(&job_ready);
	pthread_mutex_unlock(&job_lock);

	pthread_mutex_lock(&prefetch_lock);
	prefetch_want_id = 0;
	pthread_cond_broadcast(&prefetch_ready);
	pthread_mutex_unlock(&prefetch_lock);

	// 2. The timers, before anything that could still be running their
	// callbacks.
	if (queue_watch_timer) {
		power_forget_timer(queue_watch_timer);
		lv_timer_delete(queue_watch_timer);
		queue_watch_timer = NULL;
	}
	if (art_timer) {
		lv_timer_delete(art_timer);
		art_timer = NULL;
	}
	if (art_drop_timer) {
		lv_timer_delete(art_drop_timer);
		art_drop_timer = NULL;
	}
	login_stop();

	// 3. Hooks this library put into the player, and open dialogs whose
	// callbacks point into it.
	if (hooks_installed) {
		theme_unregister_refresh(paint_search_pills);
		theme_unregister_refresh(paint_login);
		theme_unregister_refresh(quality_refresh);
		device_state_remove_prepare_cb(ytmpage_prepare_track);
		hooks_installed = false;
	}
	ytmcache_set_slow_start_cb(NULL);
	ytmservice_clear_gui();
	popover_close();
	confirm_close();

	// 4. The transfers before the threads that wait for them; the prefetch
	// thread is parked in the shared download turn and only an abandoned
	// download lets it out.
	bool cache_ok = ytmcache_stop();

	// 5. Bounded wait for the two page workers.
	int left = ytm_threads_wait(&page_threads, YTM_STOP_WAIT_MS);
	if (left > 0) {
		fprintf(stderr, "ytm: %d worker%s still running at stop\n", left, left == 1 ? "" : "s");
	}

	// 6. Every record the player keeps of the pages built here.
	switcher_forget_screen(list_screen);
	switcher_forget_screen(search_screen);
	switcher_forget_screen(login_screen);
	switcher_forget_screen(tsettings_screen);
	player_forget_screen(list_screen);
	player_forget_screen(search_screen);
	player_forget_screen(login_screen);
	player_forget_screen(tsettings_screen);

	// 7. What the widgets held that is ours: cover slots of the shared loader
	// and the veil on the system layer.
	art_drop_pictures();
	busy_hide();
	if (busy_layer) {
		lv_obj_delete(busy_layer);
		busy_layer = NULL;
	}

	// 7b. The four screens opened beside the one init() returns; the shell
	// deletes them too, but deleting now takes their widgets down while the
	// code that owns them is still in place. ytm_screen is the shell's.
	lv_obj_delete(list_screen);
	lv_obj_delete(search_screen);
	lv_obj_delete(login_screen);
	lv_obj_delete(tsettings_screen);

	// 8. init() has to work a second time in the same process.
	list_screen = NULL;
	search_screen = NULL;
	login_screen = NULL;
	tsettings_screen = NULL;
	home_container = NULL;
	settings_btn = NULL;
	search_btn = NULL;
	list_container = NULL;
	list_title = NULL;
	list_empty = NULL;
	search_field = NULL;
	search_clear_btn = NULL;
	search_keyboard = NULL;
	login_hint = NULL;
	login_qr = NULL;
	login_url = NULL;
	login_code = NULL;
	login_spin = NULL;
	login_message = NULL;
	login_retry = NULL;
	for (int i = 0; i < 4; i++) {
		search_pills[i] = NULL;
	}
	for (int i = 0; i < QUALITY_COUNT; i++) {
		quality_pills[i] = NULL;
	}
	ytm_screen = NULL;

	result_count = 0;
	result_from = 0;
	result_kind = JOB_NONE;
	result_title[0] = '\0';
	result_error[0] = '\0';
	list_kind = JOB_NONE;
	page_more = false;
	page_loading = false;
	menu_index = -1;
	sync_message[0] = '\0';
	list_history_len = 0;
	have_current_list = false;
	memset(&current_list_job, 0, sizeof(current_list_job));
	queued_count = 0;
	waiting_for_track = false;
	job_serial = 0;
	worker_started = false;
	prefetch_started = false;
	prefetch_want_id = 0;
	prefetch_failed_id = 0;
	prefetch_failed_ms = 0;
	prefetch_failed_count = 0;
	prefetch_urgent_id = 0;
	login_active = false;
	login_polling = false;
	art_forget_rows();
	if (left == 0) {
		page_stopping = false;
	}
	return left == 0 && cache_ok;
}

#ifdef HOST_BUILD
// Simulator only: the search page without tapping to it (SONIX_TEST_SCREEN).
void ytmpage_test_open_search(void) { open_search_cb(NULL); }
#endif

bool ytmpage_play_search(const char *query) {
	if (!query || !query[0] || !ytm_configured()) {
		return false;
	}
	job_t job = {0};
	job.kind = JOB_PLAY_SEARCH;
	snprintf(job.text, sizeof(job.text), "%s", query);
	run(&job, NULL);
	return true;
}
