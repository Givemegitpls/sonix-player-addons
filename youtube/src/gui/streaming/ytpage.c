// Source: adapted for the youtube addon from
// addons/youtubemusic/src/gui/streaming/ytmpage.c (trianayulianto/sonix-ap80
// main be54bfd15e356512c387aefed83d00f074f52f0a, GPL-3.0); the row worker,
// prefetch/queue plumbing, listart slot handling, SC() layout and stop()
// ordering come from that port. InnerTube shapes follow NewPipeExtractor
// (GPL-3.0, commit 894ae973d29b7c26502c72834bad636a72e345ca).
#include "ytpage.h"

#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "common/listrow.h"
#include "common/oneline.h"

#include "src/addon/addon.h"
#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/shell/confirm.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/keyboard.h"
#include "src/gui/shell/popover.h"
#include "src/gui/shell/scrolltext.h"
#include "src/gui/shell/settingsrow.h"
#include "src/gui/shell/spinner.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/toast.h"
#include "src/gui/streaming/listart.h"
#include "src/system/core/lang.h"
#include "src/system/core/utils.h"
#include "src/system/decode/growfile.h"
#include "src/system/device/power.h"
#include "src/system/device/system.h"
#include "src/system/net/http.h"
#include "src/system/playback/device_state.h"
#include "src/system/playback/playlist.h"
#include "src/system/streaming/streamturn.h"
#include "src/system/streaming/yt.h"
#include "src/system/streaming/ytcache.h"
#include "src/system/streaming/ytconf.h"
#include "src/system/streaming/ythistory.h"
#include "src/system/streaming/ytthreads.h"

#define YT_PAGE_LIMIT 30
#define YT_MAX_HELD (3 * YT_PAGE_LIMIT)
#define ROW_THUMB SC(60)
#define PREFETCH_AHEAD 2
#define PREFETCH_RETRY_MS 4000
#define PREFETCH_RETRY_MAX_MS 60000

lv_obj_t *yt_screen;

static gui_config_t *page_cfg;
static const char *page_owner;
static const char *page_addon_dir;

static lv_obj_t *list_screen;
static lv_obj_t *search_screen;
static lv_obj_t *settings_screen;
static lv_obj_t *details_screen;
static lv_obj_t *played_screen;
static lv_obj_t *played_container;
static lv_obj_t *played_empty;
static lv_obj_t *clear_played_btn;
static lv_obj_t *search_history_screen;
static lv_obj_t *search_history_container;
static lv_obj_t *search_history_empty;
static lv_obj_t *clear_search_btn;
static lv_obj_t *home_container;
static lv_obj_t *settings_btn;
static lv_obj_t *search_btn;
static lv_obj_t *list_container;
static lv_obj_t *list_title;
static lv_obj_t *list_empty;
static lv_obj_t *search_field;
static lv_obj_t *search_clear_btn;
static keyboard_t *search_keyboard;
static lv_obj_t *search_pills[3];
static int search_kind_index;
static lv_obj_t *quality_pills[3];
static lv_obj_t *proxy_value_label;
static lv_obj_t *busy_layer;

// details widgets
static lv_obj_t *details_image;
static lv_obj_t *details_title_label;
static lv_obj_t *details_meta_label;
static lv_obj_t *details_desc_label;
static lv_obj_t *details_play_row;
static int details_index = -1;
static bool details_from_history;
static yt_video_t details_history_video;
// Snapshot of what the two history screens are showing, so a tap opens the
// row the user saw even if background playback/auto-advance changed the store.
static yt_history_played_t played_view[YT_HISTORY_MAX];
static int played_view_count;
static char search_view[YT_HISTORY_MAX][YT_HISTORY_QUERY_MAX];
static int search_view_count;

// cover owners (only addresses matter)
static const char list_art_owner;
static const char details_art_owner;
static const char played_art_owner;

// Last queue path seen by the queue watchdog, so auto-advance into the next
// YouTube track of the queue can be recorded once in the listening history.
static char last_seen_play_path[512];

static bool page_stopping;
static yt_threads_t page_threads = YT_THREADS_INIT;
static bool hooks_installed;
static lv_timer_t *queue_watch_timer;

static void busy_screen_unloaded_cb(lv_event_t *e);

static lv_obj_t *own_screen(void) {
	lv_obj_t *screen = lv_obj_create(NULL);
	lv_obj_add_style(screen, &theme_style_screen, 0);
	sonix_addon_own_screen(page_owner, screen);
	lv_obj_add_event_cb(screen, busy_screen_unloaded_cb, LV_EVENT_SCREEN_UNLOADED, NULL);
	return screen;
}

static lv_obj_t *corner_button_on(lv_obj_t *screen, int slot, const lv_image_dsc_t *glyph, lv_event_cb_t cb) {
	lv_obj_t *button = lv_btn_create(screen);
	lv_obj_set_size(button, SC(56), SC(56));
	lv_obj_set_style_bg_opa(button, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(button, 0, 0);
	lv_obj_set_style_shadow_width(button, 0, 0);
	lv_obj_set_style_pad_all(button, 0, 0);
	lv_obj_align(button, LV_ALIGN_TOP_RIGHT, -page_cfg->padding - slot * (SC(56) + SC(6)),
				 page_cfg->padding + page_cfg->top_bar_height);

	lv_obj_t *icon = lv_image_create(button);
	lv_image_set_src(icon, glyph);
	lv_obj_add_style(icon, &theme_style_icon, 0);
	lv_obj_center(icon);

	lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, NULL);
	return button;
}

// ---------------------------------------------------------------------------
// the worker
// ---------------------------------------------------------------------------

typedef enum {
	JOB_NONE = 0,
	JOB_SEARCH_VIDEOS,
	JOB_SEARCH_CHANNELS,
	JOB_SEARCH_PLAYLISTS,
	JOB_HOME,
	JOB_TRENDING,
	JOB_CHANNEL_VIDEOS,
	JOB_PLAYLIST_VIDEOS,
	JOB_DETAILS,
	JOB_DETAILS_HISTORY,
	JOB_PLAY,
	JOB_PLAY_HISTORY,
} job_kind_t;

typedef struct {
	job_kind_t kind;
	char text[256];
	char id[YT_ID_MAX];
	int index;
	int offset;
} job_t;

static pthread_mutex_t job_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_ready = PTHREAD_COND_INITIALIZER;
static job_t pending;
static bool have_pending;
static bool worker_started;

// The result just delivered has not been read yet. The result_* buffers are a
// single slot written by the worker and read by the GUI inside the async, so
// the worker waits for the result to be taken before picking up the next job.
static bool result_pending;
static pthread_cond_t result_taken = PTHREAD_COND_INITIALIZER;

static yt_video_t result_videos[YT_MAX_HELD];
static yt_channel_t result_channels[YT_MAX_HELD];
static yt_playlist_t result_playlists[YT_MAX_HELD];
static yt_details_t result_details;
static int result_count;
static int result_from;
static int result_index;
static job_kind_t result_kind;
static bool result_more;
static char result_error[256];
static char result_title[160];

static job_kind_t list_kind;
static bool page_more;
static bool page_loading;

static void submit(const job_t *job) {
	pthread_mutex_lock(&job_lock);
	if (!page_stopping) {
		pending = *job;
		have_pending = true;
		pthread_cond_signal(&job_ready);
	}
	pthread_mutex_unlock(&job_lock);
}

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
// list rendering
// ---------------------------------------------------------------------------

static void row_clicked_cb(lv_event_t *e);
static void maybe_load_more(void);
static void run(const job_t *job, const char *waiting_text);
static void rebuild_home(void);
static void update_list_visible(void);
static void list_nav_commit(void);
static void list_nav_drop(void);
static bool list_back_guard(void);
static bool list_back_has_step(void);
static void submit_search(const char *raw);
static void played_row_clicked_cb(lv_event_t *e);
static void search_history_row_clicked_cb(lv_event_t *e);
static void clear_played_cb(lv_event_t *e);
static void clear_search_history_cb(lv_event_t *e);
static void played_scrolled_cb(lv_event_t *e);
static void rebuild_played_screen(void);
static void rebuild_search_history_screen(void);
static lv_obj_t *corner_button_on(lv_obj_t *screen, int slot, const lv_image_dsc_t *glyph, lv_event_cb_t cb);
static lv_obj_t *make_row_in(lv_obj_t *parent, void *art_owner, lv_event_cb_t click_cb, const char *name,
							 const char *detail, const char *cover_url, int index, bool with_menu);

static void duration_text(int seconds, char *out, size_t size) {
	if (seconds <= 0) {
		out[0] = '\0';
		return;
	}
	snprintf(out, size, "%d:%02d", seconds / 60, seconds % 60);
}

static bool video_list_kind(job_kind_t kind) {
	return kind == JOB_SEARCH_VIDEOS || kind == JOB_HOME || kind == JOB_TRENDING ||
		   kind == JOB_CHANNEL_VIDEOS || kind == JOB_PLAYLIST_VIDEOS;
}

static int menu_index = -1;

static void do_row_details(void *user) {
	(void)user;
	if (menu_index < 0 || menu_index >= result_count || !video_list_kind(list_kind)) {
		return;
	}
	job_t job = {0};
	job.kind = JOB_DETAILS;
	job.index = menu_index;
	run(&job, "loading");
}

static void row_menu_cb(lv_event_t *e) {
	lv_event_stop_bubbling(e);
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (index < 0 || index >= result_count) {
		return;
	}
	menu_index = index;
	popover_item_t items[1];
	memset(items, 0, sizeof(items));
	items[0].label = "Details";
	items[0].action = do_row_details;
	popover_show(lv_event_get_current_target(e), items, 1);
}

static lv_obj_t *make_row_in(lv_obj_t *parent, void *art_owner, lv_event_cb_t click_cb, const char *name,
							 const char *detail, const char *cover_url, int index, bool with_menu) {
	lv_obj_t *row = lv_btn_create(parent);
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
	lv_obj_set_event_bubble(row, true);
	lv_obj_add_event_cb(row, click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);

	if (cover_url && cover_url[0] && art_owner) {
		lv_obj_t *thumb = lv_image_create(row);
		lv_obj_set_size(thumb, ROW_THUMB, ROW_THUMB);
		lv_image_set_inner_align(thumb, LV_IMAGE_ALIGN_CENTER);
		lv_image_set_src(thumb, &icon_music2);
		lv_obj_add_style(thumb, &theme_style_icon, 0);
		lv_obj_set_style_image_recolor_opa(thumb, LV_OPA_COVER, 0);
		lv_obj_set_event_bubble(thumb, true);
		listrow_bind(art_owner, thumb, index, cover_url);
	}

	lv_obj_t *texts = lv_obj_create(row);
	lv_obj_set_flex_grow(texts, 1);
	lv_obj_set_height(texts, LV_SIZE_CONTENT);
	lv_obj_set_style_bg_opa(texts, 0, 0);
	lv_obj_set_style_border_width(texts, 0, 0);
	lv_obj_set_style_pad_all(texts, 0, 0);
	lv_obj_set_style_pad_row(texts, SC(6), 0);
	lv_obj_set_scrollable(texts, false);
	lv_obj_set_event_bubble(texts, true);
	lv_obj_set_flex_flow(texts, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(texts, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

	lv_obj_t *label = lv_label_create(texts);
	lv_label_set_text(label, name && name[0] ? name : "(untitled)");
	scrolltext_apply(label);
	lv_obj_set_width(label, lv_pct(100));
	lv_obj_set_height(label, lv_font_get_line_height(&font_ui_22));
	lv_obj_add_style(label, &theme_style_text, 0);
	lv_obj_set_style_text_font(label, &font_ui_22, 0);

	if (detail && detail[0]) {
		lv_obj_t *sub = lv_label_create(texts);
		lv_label_set_text(sub, detail);
		scrolltext_apply(sub);
		lv_obj_set_width(sub, lv_pct(100));
		lv_obj_set_height(sub, lv_font_get_line_height(&font_ui_18));
		lv_obj_add_style(sub, &theme_style_text_dim, 0);
		lv_obj_set_style_text_font(sub, &font_ui_18, 0);
	}

	if (with_menu) {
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
		lv_obj_set_style_image_recolor_opa(dots, LV_OPA_70, 0);
		lv_obj_center(dots);
	}
	return row;
}
static void fill_list(int from) {
	if (from == 0) {
		listrow_reset((void *)&list_art_owner);
		lv_obj_clean(list_container);
	}
	list_kind = result_kind;

	for (int i = from; i < result_count; i++) {
		char detail[360] = "";
		if (video_list_kind(list_kind)) {
			const yt_video_t *v = &result_videos[i];
			char dur[16];
			duration_text(v->duration, dur, sizeof(dur));
			if (v->channel[0] && v->views[0]) {
				snprintf(detail, sizeof(detail), "%s \xC2\xB7 %s%s%s", v->channel, v->views, dur[0] ? " \xC2\xB7 " : "",
						 dur);
			} else if (v->channel[0]) {
				snprintf(detail, sizeof(detail), "%s%s%s", v->channel, dur[0] ? " \xC2\xB7 " : "", dur);
			} else if (v->views[0]) {
				snprintf(detail, sizeof(detail), "%s%s%s", v->views, dur[0] ? " \xC2\xB7 " : "", dur);
			} else {
				snprintf(detail, sizeof(detail), "%s", dur);
			}
			make_row_in(list_container, (void *)&list_art_owner, row_clicked_cb, v->title, detail, v->cover, i, true);
		} else if (list_kind == JOB_SEARCH_CHANNELS) {
			const yt_channel_t *c = &result_channels[i];
			if (c->handle[0] && c->subscribers[0] && strcmp(c->handle, c->subscribers) != 0) {
				snprintf(detail, sizeof(detail), "%s \xC2\xB7 %s", c->handle, c->subscribers);
			} else {
				snprintf(detail, sizeof(detail), "%s", c->subscribers[0] ? c->subscribers : c->handle);
			}
			make_row_in(list_container, (void *)&list_art_owner, row_clicked_cb, c->name, detail, c->cover, i, false);
		} else if (list_kind == JOB_SEARCH_PLAYLISTS) {
			const yt_playlist_t *p = &result_playlists[i];
			if (p->owner[0] && p->video_count > 0) {
				snprintf(detail, sizeof(detail), "%s \xC2\xB7 %d videos", p->owner, p->video_count);
			} else if (p->owner[0]) {
				snprintf(detail, sizeof(detail), "%s", p->owner);
			} else if (p->video_count > 0) {
				snprintf(detail, sizeof(detail), "%d videos", p->video_count);
			}
			make_row_in(list_container, (void *)&list_art_owner, row_clicked_cb, p->title, detail, p->cover, i, false);
		}
	}

	lv_obj_update_layout(list_container);
	update_list_visible();

	if (result_count == 0) {
		lv_obj_set_hidden(list_empty, false);
		lv_label_set_text(list_empty, "No results.");
	} else {
		lv_obj_set_hidden(list_empty, true);
	}
	lv_label_set_text(list_title, result_title[0] ? result_title : "YouTube");
}

static void update_list_visible(void) {
	if (!list_container) {
		return;
	}
	int32_t view_top = lv_obj_get_scroll_y(list_container);
	int32_t view_height = lv_obj_get_height(list_container);
	if (view_height <= 0) {
		lv_obj_update_layout(list_container);
		view_height = lv_obj_get_height(list_container);
	}
	int32_t margin = view_height > 0 ? view_height / 2 : 100;
	uint32_t children = lv_obj_get_child_count(list_container);
	int first = -1, last = -1;
	for (uint32_t c = 0; c < children; c++) {
		lv_obj_t *widget = lv_obj_get_child(list_container, (int32_t)c);
		int32_t y = lv_obj_get_y(widget);
		int32_t h = lv_obj_get_height(widget);
		if (y + h < view_top - margin || y > view_top + view_height + margin) {
			continue;
		}
		int row = (int)c;
		if (first < 0) {
			first = row;
		}
		last = row;
	}
	if (first < 0) {
		listrow_visible((void *)&list_art_owner, 0, -1);
	} else {
		listrow_visible((void *)&list_art_owner, first, last);
	}
}

static void list_scrolled_cb(lv_event_t *e) {
	(void)e;
	update_list_visible();
	maybe_load_more();
}

static void list_loaded_cb(lv_event_t *e) {
	(void)e;
	listart_set_root(storage_sd_root());
	if (page_addon_dir && page_addon_dir[0]) {
		ytcache_set_root(page_addon_dir);
	}
	lv_obj_update_layout(list_container);
	update_list_visible();
}

static void details_loaded_cb(lv_event_t *e) {
	(void)e;
	listrow_visible((void *)&details_art_owner, 0, 0);
}

// ---------------------------------------------------------------------------
// result delivery / navigation
// ---------------------------------------------------------------------------

static void job_result_taken(void) {
	pthread_mutex_lock(&job_lock);
	result_pending = false;
	pthread_cond_broadcast(&result_taken);
	pthread_mutex_unlock(&job_lock);
}

static bool job_is_list(job_kind_t kind) {
	return kind == JOB_SEARCH_VIDEOS || kind == JOB_SEARCH_CHANNELS || kind == JOB_SEARCH_PLAYLISTS ||
		   kind == JOB_HOME || kind == JOB_TRENDING || kind == JOB_CHANNEL_VIDEOS ||
		   kind == JOB_PLAYLIST_VIDEOS;
}

static bool job_keeps_list(job_kind_t kind) {
	return kind == JOB_PLAY || kind == JOB_DETAILS || kind == JOB_PLAY_HISTORY || kind == JOB_DETAILS_HISTORY;
}

#define LIST_HISTORY_DEPTH 8
static job_t list_history[LIST_HISTORY_DEPTH];
static int list_history_len;
static job_t current_list_job;
static bool have_current_list;
static job_t inflight_job;
static bool inflight_valid;
static bool inflight_is_back;

static void list_nav_drop(void) { inflight_valid = false; }

static void list_nav_commit(void) {
	if (!inflight_valid) {
		return;
	}
	inflight_valid = false;
	if (inflight_is_back) {
		if (list_history_len > 0) {
			list_history_len--;
		}
	} else {
		bool same = have_current_list && current_list_job.kind == inflight_job.kind &&
					current_list_job.index == inflight_job.index &&
					strcmp(current_list_job.id, inflight_job.id) == 0 &&
					strcmp(current_list_job.text, inflight_job.text) == 0;
		if (have_current_list && !same && lv_screen_active() == list_screen &&
			list_history_len < LIST_HISTORY_DEPTH) {
			list_history[list_history_len++] = current_list_job;
		} else if (lv_screen_active() != list_screen) {
			list_history_len = 0;
		}
	}
	current_list_job = inflight_job;
	have_current_list = true;
}

static bool list_back_has_step(void) { return list_history_len > 0; }

static bool list_back_guard(void) {
	if (list_history_len == 0) {
		have_current_list = false;
		return false;
	}
	job_t previous = list_history[list_history_len - 1];
	inflight_job = previous;
	inflight_valid = true;
	inflight_is_back = true;
	page_more = false;
	page_loading = false;
	run(&previous, "loading");
	return true;
}

static void update_details_screen(void) {
	if (!details_screen) {
		return;
	}
	details_index = result_index;
	lv_label_set_text(details_title_label, result_details.title[0] ? result_details.title : "(untitled)");
	char meta[400] = "";
	char dur[24] = "";
	duration_text(result_details.duration, dur, sizeof(dur));
	snprintf(meta, sizeof(meta), "%s%s%s%s%s", result_details.channel[0] ? result_details.channel : "Unknown channel",
			 dur[0] ? " \xC2\xB7 " : "", dur, result_details.views[0] ? " \xC2\xB7 " : "", result_details.views);
	lv_label_set_text(details_meta_label, meta);
	lv_label_set_text(details_desc_label,
					  result_details.description[0] ? result_details.description : "No description.");
	listrow_reset((void *)&details_art_owner);
	listrow_bind((void *)&details_art_owner, details_image, 0, result_details.cover);
	listrow_visible((void *)&details_art_owner, 0, 0);
	if (details_play_row) {
		bool can_play = details_from_history
							? result_details.id[0] != '\0'
							: (details_index >= 0 && details_index < result_count &&
							   video_list_kind(list_kind) && result_videos[details_index].streamable);
		lv_obj_set_hidden(details_play_row, !can_play);
	}
}

static bool yt_page_active(void) {
	lv_obj_t *active = lv_screen_active();
	return active == yt_screen || active == list_screen || active == search_screen || active == settings_screen ||
		   active == details_screen || active == played_screen || active == search_history_screen;
}

static void job_done_cb(void *user) {
	(void)user;
	busy_hide();
	if (result_error[0]) {
		if (job_is_list(result_kind)) {
			list_nav_drop();
		}
		if (yt_page_active()) {
			gui_notify_popup(result_error);
		}
		page_loading = false;
		job_result_taken();
		return;
	}
	switch (result_kind) {
	case JOB_PLAY:
	case JOB_PLAY_HISTORY:
		break;
	case JOB_DETAILS:
		details_from_history = false;
		update_details_screen();
		if (yt_page_active() && lv_screen_active() != details_screen) {
			switch_screen(details_screen);
		}
		break;
	case JOB_DETAILS_HISTORY:
		details_from_history = true;
		memset(&details_history_video, 0, sizeof(details_history_video));
		snprintf(details_history_video.id, sizeof(details_history_video.id), "%s", result_details.id);
		snprintf(details_history_video.title, sizeof(details_history_video.title), "%s", result_details.title);
		snprintf(details_history_video.channel, sizeof(details_history_video.channel), "%s", result_details.channel);
		snprintf(details_history_video.channel_id, sizeof(details_history_video.channel_id), "%s",
				 result_details.channel_id);
		snprintf(details_history_video.cover, sizeof(details_history_video.cover), "%s", result_details.cover);
		details_history_video.duration = result_details.duration;
		details_history_video.streamable = true;
		details_index = -1;
		update_details_screen();
		if (yt_page_active() && lv_screen_active() != details_screen) {
			switch_screen(details_screen);
		}
		break;
	default:
		if (job_is_list(result_kind)) {
			fill_list(result_from);
			page_loading = false;
			page_more = ((result_count - result_from == YT_PAGE_LIMIT) || result_more) &&
						result_count < YT_MAX_HELD;
			list_nav_commit();
			if (yt_page_active() && lv_screen_active() != list_screen && result_from == 0) {
				switch_screen(list_screen);
			}
		}
		break;
	}
	job_result_taken();
}

// ---------------------------------------------------------------------------
// playback: cache download queue
// ---------------------------------------------------------------------------

static bool waiting_for_track;
static void requeue_with_path(int index, const char *real);
static bool track_is_playable(const char *path);
static void prefetch_urgent(const char *wanted_path);

static void slow_start_async(void *user) {
	int seconds = (int)(intptr_t)user;
	char message[128];
	snprintf(message, sizeof(message), "Slow connection: starts in about %d s", seconds);
	gui_notify_popup(message);
}

static void on_slow_start(int seconds) { gui_post(slow_start_async, (void *)(intptr_t)seconds); }

static bool path_is_growing_opus(const char *path) {
	if (!path) {
		return false;
	}
	const char *dot = strrchr(path, '.');
	return dot && strcmp(dot, ".opus") == 0;
}

static bool resolve_real_path(const char *path, char *out, size_t size) {
	long id = ytcache_track_id(path);
	if (id == 0) {
		return false;
	}
	if (ytcache_find(id, out, size)) {
		return true;
	}
	char growing[512];
	if (ytcache_downloading_path(growing, sizeof(growing)) && ytcache_track_id(growing) == id &&
		path_is_growing_opus(growing) && growfile_is_growing(growing)) {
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
	int index = playlist_current_index();
	char path[512];
	if (index < 0 || !playlist_path_at(index, path, sizeof(path))) {
		return;
	}
	char real[512];
	bool resolved = resolve_real_path(path, real, sizeof(real));
	if (!resolved) {
		if (ytcache_owns(path)) {
			return;
		}
	} else {
		if (ytcache_owns(real) && !track_is_playable(real)) {
			return;
		}
		if (strcmp(real, path) != 0) {
			waiting_for_track = false;
			requeue_with_path(index, real);
			return;
		}
	}
	waiting_for_track = false;
	device_state_play_queue_index(index);
	player_refresh_now_playing();
}

static bool track_is_playable(const char *path) {
	long id = ytcache_track_id(path);
	if (ytcache_find(id, NULL, 0)) {
		return true;
	}
	if (!path_is_growing_opus(path)) {
		return false; // AAC waits for the complete cache file
	}
	bool growing = growfile_is_growing(path);
	bool downloading = id != 0 && ytcache_downloading_id() == id;
	return growing || downloading;
}

static void downloading_note_async(void *user) {
	(void)user;
	gui_notify_popup("Downloading...");
}

static bool ytpage_prepare_track(const char *path) {
	if (!ytcache_owns(path)) {
		waiting_for_track = false;
		return true;
	}
	char real[512];
	if (resolve_real_path(path, real, sizeof(real))) {
		if (strcmp(real, path) == 0) {
			waiting_for_track = false;
			return true;
		}
		fprintf(stderr, "youtube: queue path '%s' -> '%s' (requeueing)\n", path, real);
		waiting_for_track = true;
		gui_post(resume_if_waiting_async, NULL);
		return false;
	}
	fprintf(stderr, "youtube: '%s' not ready; requesting it\n", path);
	ytcache_set_network_wanted(true);
	waiting_for_track = true;
	device_state_stop();
	prefetch_urgent(path);
	gui_post(downloading_note_async, NULL);
	return false;
}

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

static pthread_mutex_t prefetch_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t prefetch_ready = PTHREAD_COND_INITIALIZER;
static long prefetch_want_id;
static bool prefetch_started;
static long prefetch_failed_id;
static uint32_t prefetch_failed_ms;
static int prefetch_failed_count;
// Set by prefetch_urgent() under prefetch_lock: an explicit play request
// bypasses the failure backoff once, so pressing play again never waits out
// the watchdog's pause.
static long prefetch_urgent_id;
static void *prefetch_main(void *arg);

// Repeated failures of the same track (a dead tunnel, no network) back off
// from 4 s up to a minute instead of retrying every few seconds forever.
static int prefetch_retry_delay_ms(void) {
	int shift = prefetch_failed_count <= 1 ? 0 : prefetch_failed_count - 1;
	if (shift > 4) {
		shift = 4;
	}
	int delay = PREFETCH_RETRY_MS << shift;
	return delay > PREFETCH_RETRY_MAX_MS ? PREFETCH_RETRY_MAX_MS : delay;
}

static void note_prefetch_failure(long want) {
	if (prefetch_failed_id == want && prefetch_failed_count > 0) {
		if (prefetch_failed_count < 100) {
			prefetch_failed_count++;
		}
	} else {
		prefetch_failed_id = want;
		prefetch_failed_count = 1;
	}
	prefetch_failed_ms = lv_tick_get();
}

static yt_video_t queued_tracks[YT_MAX_HELD];
static char queued_paths[YT_MAX_HELD][512];
static const char *queued_path_ptr[YT_MAX_HELD];
static int queued_count;

static void prefetch_submit(void) {
	pthread_mutex_lock(&prefetch_lock);
	if (!prefetch_started && !page_stopping) {
		pthread_t thread;
		yt_threads_add(&page_threads);
		if (pthread_create(&thread, NULL, prefetch_main, NULL) == 0) {
			pthread_detach(thread);
			prefetch_started = true;
		} else {
			yt_threads_done(&page_threads);
		}
	}
	pthread_cond_broadcast(&prefetch_ready);
	pthread_mutex_unlock(&prefetch_lock);
}

static void prefetch_urgent(const char *wanted_path) {
	long wanted = ytcache_track_id(wanted_path ? wanted_path : "");
	if (wanted == 0) {
		return;
	}
	char stem[512];
	snprintf(stem, sizeof(stem), "%s", wanted_path ? wanted_path : "");
	char *dot = strrchr(stem, '.');
	if (dot) {
		*(dot + 1) = '\0';
	}
	bool already_ours = (stem[0] && growfile_prefix_is_growing(stem)) || ytcache_downloading_id() == wanted;
	if (!already_ours) {
		streamturn_abandon_all();
	}
	ytcache_set_network_wanted(true);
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
// refuses the media URL with HTTP 403/429) and starts its cache download;
// the audio request always goes first, then the tags sidecar is written.
// Cover download happens later (after playback starts / prefetch audio begins).
// Returns the stream on success (caller frees) or NULL with `err` filled.
static yt_stream_t *stream_and_cache(const yt_video_t *track, long id, char *path, size_t path_size, char *err,
									 size_t err_size) {
	char excluded[256] = "";
	bool cache_dropped = false;
	for (int attempt = 0; attempt < STREAM_ATTEMPTS_MAX; attempt++) {
		yt_stream_t *stream = calloc(1, sizeof(*stream));
		if (!stream) {
			snprintf(err, err_size, "Out of memory");
			return NULL;
		}
		if (!yt_video_stream_excluding(track->id, stream, excluded[0] ? excluded : NULL)) {
			const char *why = yt_last_error();
			if (excluded[0] && why && strstr(why, "No player client left")) {
				// All configured clients were refused for media; retry the
				// list once more with fresh player responses (a new response
				// can land on a different googlevideo backend/URL).
				excluded[0] = '\0';
				free(stream);
				continue;
			}
			snprintf(err, err_size, "%s", why && why[0] ? why : "Download failed");
			free(stream);
			return NULL;
		}
		int duration = track->duration > 0 ? track->duration : stream->duration_secs;
		if (!cache_dropped) {
			ytcache_drop_page_cache();
			cache_dropped = true;
		}
		if (ytcache_start(id, stream, duration, path, path_size)) {
			// Audio first: the media request is already running (and, for Opus,
			// prebuffered) before the tags sidecar is written. The cover is
			// fetched later, once playback has started.
			const char *title = stream->title[0] ? stream->title : track->title;
			const char *channel = stream->channel[0] ? stream->channel : track->channel;
			ytcache_write_sidecars(id, stream->mime, title, channel, "YouTube", 1, NULL, duration);
			return stream;
		}
		int status = ytcache_last_http_status();
		if ((status == 403 || status == 429) && stream->client[0]) {
			fprintf(stderr, "youtube: media %s refused via %s (HTTP %d); trying another player client\n",
					track->id, stream->client, status);
			client_add_excluded(excluded, sizeof(excluded), stream->client);
			free(stream);
			continue;
		}
		const char *why = ytcache_last_error();
		snprintf(err, err_size, "%s", why && why[0] ? why : "Download failed");
		free(stream);
		return NULL;
	}
	snprintf(err, err_size, "YouTube refused playback (bot check)");
	return NULL;
}

static bool prepare_track(const yt_video_t *track, char *path, size_t size) {
	long id = ytcache_id_for(track->id);
	pthread_mutex_lock(&prefetch_lock);
	bool superseded = prefetch_want_id != 0 && prefetch_want_id != id;
	pthread_mutex_unlock(&prefetch_lock);
	if (superseded) {
		return false;
	}
	char err[192] = "";
	yt_stream_t *stream = stream_and_cache(track, id, path, size, err, sizeof(err));
	if (!stream) {
		if (err[0]) {
			fprintf(stderr, "youtube: %ld not downloaded: %s\n", id, err);
		}
		return false;
	}
	// stream_and_cache() already started the audio download and wrote tags;
	// fetch the cover now, after the audio is under way.
	const char *title = stream->title[0] ? stream->title : track->title;
	const char *channel = stream->channel[0] ? stream->channel : track->channel;
	const char *cover = stream->cover[0] ? stream->cover : track->cover;
	int duration = track->duration > 0 ? track->duration : stream->duration_secs;
	ytcache_write_sidecars(id, stream->mime, title, channel, "YouTube", 1, cover, duration);
	free(stream);
	ytcache_note_played(path);
	char *owned = strdup(path);
	if (owned) {
		gui_post(cover_ready_async, owned);
	}
	return true;
}

static void do_play_list(const yt_video_t *tracks, int count, int index) {
	if (index < 0 || index >= count) {
		return;
	}
	const yt_video_t *track = &tracks[index];
	if (!track->streamable || !track->id[0]) {
		snprintf(result_error, sizeof(result_error), "This video is not playable");
		return;
	}
	streamturn_abandon_all();

	long id = ytcache_id_for(track->id);
	char path[512];
	char err[192] = "";
	yt_stream_t *stream = stream_and_cache(track, id, path, sizeof(path), err, sizeof(err));
	if (!stream) {
		snprintf(result_error, sizeof(result_error), "%s", err[0] ? err : "Download failed");
		return;
	}
	char mime[sizeof(stream->mime)];
	char title[YT_TITLE_MAX], channel[YT_NAME_MAX], cover[YT_COVER_MAX];
	snprintf(mime, sizeof(mime), "%s", stream->mime);
	const char *src_title = stream->title[0] ? stream->title : track->title;
	const char *src_channel = stream->channel[0] ? stream->channel : track->channel;
	const char *src_cover = stream->cover[0] ? stream->cover : track->cover;
	snprintf(title, sizeof(title), "%.*s", (int)sizeof(title) - 1, src_title);
	snprintf(channel, sizeof(channel), "%.*s", (int)sizeof(channel) - 1, src_channel);
	snprintf(cover, sizeof(cover), "%.*s", (int)sizeof(cover) - 1, src_cover);
	int duration = track->duration > 0 ? track->duration : stream->duration_secs;
	free(stream);

	ytcache_note_played(path);
	// stream_and_cache() already wrote tags and downloaded the cover before
	// starting the audio cache; keep the tags' queue index current.
	ytcache_write_sidecars(id, mime, title, channel, "YouTube", index + 1, NULL, duration);

	const char *expected = yt_expected_mime();
	queued_count = 0;
	int start = 0;
	for (int i = 0; i < count && queued_count < YT_MAX_HELD; i++) {
		if (!tracks[i].streamable || !tracks[i].id[0]) {
			continue;
		}
		if (i == index) {
			start = queued_count;
			snprintf(queued_paths[queued_count], sizeof(queued_paths[0]), "%s", path);
		} else if (!ytcache_find(ytcache_id_for(tracks[i].id), queued_paths[queued_count],
								 sizeof(queued_paths[0]))) {
			ytcache_path(ytcache_id_for(tracks[i].id), expected, queued_paths[queued_count],
						 sizeof(queued_paths[0]));
		}
		queued_path_ptr[queued_count] = queued_paths[queued_count];
		queued_tracks[queued_count] = tracks[i];
		queued_count++;
	}
	if (queued_count == 0) {
		return;
	}
	for (int i = 0; i < queued_count; i++) {
		if (i == start) {
			continue;
		}
		const yt_video_t *t = &queued_tracks[i];
		ytcache_write_sidecars(ytcache_id_for(t->id), expected, t->title, t->channel, "YouTube", i + 1, NULL, t->duration);
	}
	// Seed the watchdog path before the queue starts so its next tick does
	// not record this same track as an auto-advance.
	snprintf(last_seen_play_path, sizeof(last_seen_play_path), "%s", path);
	device_state_play_list(queued_path_ptr, queued_count, start);
	// Playback actually starts here (download already complete): record the
	// selected track in the listening history once.
	ythistory_add_played(track->id, title, channel, duration);
	gui_post(play_started_async, NULL);

	// The cover is downloaded after playback has started, so its network
	// request never delays the music.
	ytcache_write_sidecars(id, mime, title, channel, "YouTube", index + 1, cover, duration);
	char *cover_owned = strdup(path);
	if (cover_owned) {
		gui_post(cover_ready_async, cover_owned);
	}
	prefetch_submit();
}

static void do_play(int index) { do_play_list(result_videos, result_count, index); }

static void requeue_with_path(int index, const char *real) {
	if (index < 0 || index >= queued_count) {
		return;
	}
	if (real && real[0] && strcmp(queued_paths[index], real) != 0) {
		snprintf(queued_paths[index], sizeof(queued_paths[index]), "%s", real);
		fprintf(stderr, "youtube: queue path '%s' -> '%s'\n", queued_path_ptr[index], real);
	}
	device_state_play_list(queued_path_ptr, queued_count, index);
	player_refresh_now_playing();
}

static void queue_watch_cb(lv_timer_t *timer) {
	(void)timer;
	if (page_stopping) {
		return;
	}
	// Auto-advance (or a player next/prev into another queued YouTube track):
	// the queue moved to a different cache path, so record that track's
	// metadata once without involving the network. do_play_list() has already
	// recorded the initially selected track and seeded last_seen_play_path.
	{
		char playing[512];
		int cur = playlist_current_index();
		if (cur < 0 || !playlist_path_at(cur, playing, sizeof(playing))) {
			last_seen_play_path[0] = '\0';
		} else if (strcmp(playing, last_seen_play_path) != 0) {
			snprintf(last_seen_play_path, sizeof(last_seen_play_path), "%s", playing);
			if (ytcache_owns(playing) && !playlist_is_library_backed() && queued_count > 0) {
				long pid = ytcache_track_id(playing);
				for (int qi = 0; pid > 0 && qi < queued_count; qi++) {
					if (queued_tracks[qi].id[0] && ytcache_id_for(queued_tracks[qi].id) == pid) {
						ythistory_add_played(queued_tracks[qi].id, queued_tracks[qi].title,
											 queued_tracks[qi].channel, queued_tracks[qi].duration);
						break;
					}
				}
			}
		}
	}
	bool library_queue = playlist_is_library_backed();
	if (library_queue) {
		ytcache_set_protected(NULL, 0);
		waiting_for_track = false;
	}
	int count = playlist_count();
	int current = playlist_current_index();
	static char queued[YTCACHE_PROTECTED_MAX][512];
	static const char *queued_ptr[YTCACHE_PROTECTED_MAX];
	int protect = 0;
	for (int i = current; !library_queue && i >= 0 && i < count && protect < YTCACHE_PROTECTED_MAX; i++) {
		if (playlist_path_at(i, queued[protect], sizeof(queued[0]))) {
			queued_ptr[protect] = queued[protect];
			protect++;
		}
	}
	if (!library_queue) {
		ytcache_set_protected(queued_ptr, protect);
	}
	long want_id = 0;
	if (!library_queue && current >= 0 && queued_count > 0) {
		for (int i = current; i <= current + PREFETCH_AHEAD && i < count && want_id == 0; i++) {
			char path[512];
			if (!playlist_path_at(i, path, sizeof(path)) || !ytcache_owns(path)) {
				continue;
			}
			long id = ytcache_track_id(path);
			if (id != 0 && !ytcache_find(id, NULL, 0)) {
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

	if (waiting_for_track) {
		int index = playlist_current_index();
		char wanted[512];
		if (index >= 0 && playlist_path_at(index, wanted, sizeof(wanted)) && !ytcache_owns(wanted)) {
			waiting_for_track = false;
		}
	}
	ytcache_set_network_wanted(want_id != 0 || waiting_for_track);
}

static void *prefetch_main(void *arg) {
	(void)arg;
	thread_be_background("yt prefetch");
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
		long want = prefetch_want_id;
		// An explicit play request gets its turn at once, without the failure
		// pause the watchdog obeys.
		bool urgent = prefetch_urgent_id == want;
		if (urgent) {
			prefetch_urgent_id = 0;
		}
		pthread_mutex_unlock(&prefetch_lock);
		if (urgent) {
			prefetch_failed_id = 0;
			prefetch_failed_count = 0;
			prefetch_failed_ms = 0;
		}

		if (want == prefetch_failed_id &&
			lv_tick_get() - prefetch_failed_ms < (uint32_t)prefetch_retry_delay_ms()) {
			usleep(300 * 1000);
			continue;
		}
		int index = -1;
		for (int i = 0; i < queued_count && index < 0; i++) {
			if (ytcache_id_for(queued_tracks[i].id) == want) {
				index = i;
			}
		}
		if (index < 0) {
			note_prefetch_failure(want);
			pthread_mutex_lock(&prefetch_lock);
			if (prefetch_want_id == want) {
				prefetch_want_id = 0;
			}
			pthread_mutex_unlock(&prefetch_lock);
			continue;
		}
		yt_video_t track = queued_tracks[index];
		ytcache_wait_idle();
		if (page_stopping) {
			break;
		}
		pthread_mutex_lock(&prefetch_lock);
		bool moved_on = prefetch_want_id != want;
		pthread_mutex_unlock(&prefetch_lock);
		if (moved_on) {
			continue;
		}
		char next_path[512];
		bool ok = prepare_track(&track, next_path, sizeof(next_path));
		if (!ok) {
			fprintf(stderr, "youtube: %ld does not download: %s\n", want, ytcache_last_error());
			note_prefetch_failure(want);
		} else if (prefetch_failed_id == want) {
			prefetch_failed_id = 0;
			prefetch_failed_count = 0;
		}
		pthread_mutex_lock(&prefetch_lock);
		if (prefetch_want_id == want) {
			prefetch_want_id = 0;
		}
		bool superseded = prefetch_want_id != 0 && prefetch_want_id != want;
		pthread_mutex_unlock(&prefetch_lock);
		if (ok && superseded && ytcache_downloading_id() == want) {
			ytcache_abandon_all();
		}
		if (ok && !superseded) {
			gui_post(resume_if_waiting_async, NULL);
		}
	}
	yt_threads_done(&page_threads);
	return NULL;
}

// ---------------------------------------------------------------------------
// worker thread
// ---------------------------------------------------------------------------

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
		if (result_pending) {
			struct timespec until;
			clock_gettime(CLOCK_REALTIME, &until);
			until.tv_sec += 2;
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
		result_index = job.index;
		result_more = false;

		int kept_count = result_count;
		char kept_title[sizeof(result_title)];
		snprintf(kept_title, sizeof(kept_title), "%s", result_title);

		int off = job.offset;
		if (off < 0 || off >= YT_MAX_HELD) {
			off = 0;
		}
		int want = YT_MAX_HELD - off;
		if (want > YT_PAGE_LIMIT) {
			want = YT_PAGE_LIMIT;
		}
		if (!job_keeps_list(job.kind) && off == 0) {
			result_count = 0;
			result_title[0] = '\0';
		}

		int n = 0;
		char title[160] = "";
		switch (job.kind) {
		case JOB_SEARCH_VIDEOS:
			n = yt_search_videos(job.text, off, result_videos + off, want);
			snprintf(title, sizeof(title), "%.150s", job.text);
			result_more = yt_more_pages();
			break;
		case JOB_SEARCH_CHANNELS:
			n = yt_search_channels(job.text, off, result_channels + off, want);
			snprintf(title, sizeof(title), "%.150s", job.text);
			result_more = yt_more_pages();
			break;
		case JOB_SEARCH_PLAYLISTS:
			n = yt_search_playlists(job.text, off, result_playlists + off, want);
			snprintf(title, sizeof(title), "%.150s", job.text);
			result_more = yt_more_pages();
			break;
		case JOB_HOME:
			n = yt_home(off, result_videos + off, want);
			snprintf(title, sizeof(title), "Home");
			result_more = yt_more_pages();
			break;
		case JOB_TRENDING:
			n = yt_trending(off, result_videos + off, want);
			snprintf(title, sizeof(title), "Trending");
			result_more = yt_more_pages();
			break;
		case JOB_CHANNEL_VIDEOS:
			n = yt_channel_videos(job.id, off, result_videos + off, want);
			snprintf(title, sizeof(title), "%.150s", job.text);
			result_more = yt_more_pages();
			break;
		case JOB_PLAYLIST_VIDEOS:
			n = yt_playlist_videos(job.id, off, result_videos + off, want);
			snprintf(title, sizeof(title), "%.150s", job.text);
			result_more = yt_more_pages();
			break;
		case JOB_PLAY:
			do_play(job.index);
			break;
		case JOB_DETAILS:
			if (job.index < 0 || job.index >= result_count || !video_list_kind(list_kind)) {
				snprintf(result_error, sizeof(result_error), "This video is no longer in the list");
			} else if (!yt_video_details(result_videos[job.index].id, &result_details)) {
				snprintf(result_error, sizeof(result_error), "%s", yt_last_error());
			}
			break;
		case JOB_PLAY_HISTORY:
			do_play_list(&details_history_video, 1, 0);
			break;
		case JOB_DETAILS_HISTORY:
			if (!job.id[0]) {
				snprintf(result_error, sizeof(result_error), "This video has no identifier");
			} else if (!yt_video_details(job.id, &result_details)) {
				snprintf(result_error, sizeof(result_error), "%s", yt_last_error());
			}
			break;
		default:
			break;
		}

		if (job_is_list(job.kind)) {
			if (n < 0) {
				snprintf(result_error, sizeof(result_error), "%s", yt_last_error());
				n = 0;
			}
			if (result_error[0]) {
				result_count = kept_count;
				snprintf(result_title, sizeof(result_title), "%s", kept_title);
			} else {
				result_from = off;
				result_count = off + n;
				snprintf(result_title, sizeof(result_title), "%s", title);
			}
		}

		pthread_mutex_lock(&job_lock);
		result_pending = true;
		pthread_mutex_unlock(&job_lock);
		gui_post(job_done_cb, NULL);
	}
	yt_threads_done(&page_threads);
	return NULL;
}

static void start_worker(void) {
	if (worker_started || page_stopping) {
		return;
	}
	pthread_t thread;
	yt_threads_add(&page_threads);
	if (pthread_create(&thread, NULL, worker_main, NULL) == 0) {
		pthread_detach(thread);
		worker_started = true;
	} else {
		yt_threads_done(&page_threads);
	}
}

static void run(const job_t *job, const char *waiting_text) {
	if (page_stopping) {
		return;
	}
	if (job_is_list(job->kind)) {
		inflight_job = *job;
		inflight_valid = true;
		inflight_is_back = false;
		page_more = false;
		page_loading = false;
	}
	start_worker();
	if (job_is_list(job->kind) || job->kind == JOB_DETAILS || job->kind == JOB_DETAILS_HISTORY ||
		job->kind == JOB_PLAY || job->kind == JOB_PLAY_HISTORY) {
		busy_show(waiting_text);
	}
	submit(job);
}

static void maybe_load_more(void) {
	if (page_loading || !page_more) {
		return;
	}
	if (lv_screen_active() != list_screen || !have_current_list || !job_is_list(current_list_job.kind)) {
		return;
	}
	if (player_sheet_drag_active() || switcher_back_drag_active()) {
		return;
	}
	if (lv_obj_get_scroll_bottom(list_container) > lv_obj_get_height(list_container)) {
		return;
	}
	page_loading = true;
	job_t job = current_list_job;
	job.offset = result_count;
	start_worker();
	submit(&job);
}

static void row_clicked_cb(lv_event_t *e) {
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (index < 0 || index >= result_count) {
		return;
	}
	job_t job = {0};
	if (video_list_kind(list_kind)) {
		job.kind = JOB_PLAY;
		job.index = index;
		run(&job, NULL);
		return;
	}
	if (list_kind == JOB_SEARCH_CHANNELS) {
		job.kind = JOB_CHANNEL_VIDEOS;
		snprintf(job.id, sizeof(job.id), "%s", result_channels[index].id);
		snprintf(job.text, sizeof(job.text), "%s", result_channels[index].name);
		run(&job, "loading");
		return;
	}
	if (list_kind == JOB_SEARCH_PLAYLISTS) {
		job.kind = JOB_PLAYLIST_VIDEOS;
		snprintf(job.id, sizeof(job.id), "%s", result_playlists[index].id);
		snprintf(job.text, sizeof(job.text), "%s", result_playlists[index].title);
		run(&job, "loading");
	}
}

// ---------------------------------------------------------------------------
// search page
// ---------------------------------------------------------------------------

static void paint_search_pills(void) {
	for (int i = 0; i < 3; i++) {
		if (!search_pills[i]) {
			continue;
		}
		bool on = i == search_kind_index;
		lv_obj_set_style_bg_color(search_pills[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(search_pills[i], 0),
									on ? lv_color_white() : theme()->text_primary, 0);
	}
}

static void search_pill_cb(lv_event_t *e) {
	search_kind_index = (int)(intptr_t)lv_event_get_user_data(e);
	paint_search_pills();
}

static void refresh_search_clear(void) {
	if (!search_clear_btn) {
		return;
	}
	const char *text = lv_textarea_get_text(search_field);
	lv_obj_set_hidden(search_clear_btn, !(text && text[0]));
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

static void submit_search(const char *raw) {
	char query[YT_HISTORY_QUERY_MAX];
	ythistory_trim_query(raw, query, sizeof(query));
	if (!query[0]) {
		return;
	}
	// Record once per executed search (not on keystrokes); duplicates bump.
	ythistory_add_search(query);
	job_t job = {0};
	if (search_kind_index == 1) {
		job.kind = JOB_SEARCH_CHANNELS;
	} else if (search_kind_index == 2) {
		job.kind = JOB_SEARCH_PLAYLISTS;
	} else {
		job.kind = JOB_SEARCH_VIDEOS;
	}
	snprintf(job.text, sizeof(job.text), "%s", query);
	run(&job, "Searching...");
}

static void search_accept_cb(lv_event_t *e) {
	(void)e;
	submit_search(lv_textarea_get_text(search_field));
}

static void open_search_cb(lv_event_t *e) {
	(void)e;
	if (!search_field) {
		return;
	}
	lv_textarea_set_text(search_field, "");
	keyboard_reset(search_keyboard);
	lv_obj_add_state(search_field, LV_STATE_FOCUSED);
	lv_obj_send_event(search_field, LV_EVENT_FOCUSED, NULL);
	refresh_search_clear();
	switch_screen(search_screen);
}

static void build_search_page(void) {
	search_screen = own_screen();
	settingsrow_title(search_screen, page_cfg, "Search YouTube");
	int top = settingsrow_content_top(page_cfg);

	search_field = lv_textarea_create(search_screen);
	lv_textarea_set_one_line(search_field, true);
	lv_textarea_set_placeholder_text(search_field, "Search YouTube");
	lv_obj_set_size(search_field, page_cfg->screen_width - 2 * page_cfg->padding, SC(62));
	lv_obj_set_scrollbar_mode(search_field, LV_SCROLLBAR_MODE_OFF);
	lv_obj_align(search_field, LV_ALIGN_TOP_LEFT, page_cfg->padding, top);
	lv_obj_add_style(search_field, &theme_style_card, 0);
	lv_obj_set_style_radius(search_field, SC(12), 0);
	lv_obj_set_style_border_width(search_field, 0, 0);
	lv_obj_set_style_shadow_width(search_field, 0, 0);
	lv_obj_set_style_pad_all(search_field, SC(14), 0);
	lv_obj_set_style_text_font(search_field, &font_ui_24, 0);
	keyboard_style_caret(search_field);
	lv_obj_add_event_cb(search_field, search_field_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

	search_clear_btn = lv_btn_create(search_screen);
	lv_obj_set_size(search_clear_btn, SC(56), SC(56));
	lv_obj_align(search_clear_btn, LV_ALIGN_TOP_RIGHT, -page_cfg->padding - 4, top + (62 - 56) / 2);
	lv_obj_set_style_bg_opa(search_clear_btn, LV_OPA_TRANSP, 0);
	lv_obj_set_style_shadow_width(search_clear_btn, 0, 0);
	lv_obj_set_style_border_width(search_clear_btn, 0, 0);
	lv_obj_set_style_pad_all(search_clear_btn, 0, 0);
	lv_obj_set_hidden(search_clear_btn, true);
	lv_obj_add_event_cb(search_clear_btn, search_clear_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_t *clear_icon = lv_image_create(search_clear_btn);
	lv_image_set_src(clear_icon, &icon_clear);
	lv_obj_add_style(clear_icon, &theme_style_icon, 0);
	lv_obj_set_style_image_opa(clear_icon, LV_OPA_70, 0);
	lv_obj_center(clear_icon);
	lv_obj_set_style_pad_right(search_field, SC(60), 0);

	static const char *const KINDS[] = {"Videos", "Channels", "Playlists"};
	const int pill_gap = 8;
	int pill_w = (page_cfg->screen_width - 2 * page_cfg->padding - 2 * pill_gap) / 3;
	if (pill_w > 140) {
		pill_w = 140;
	}
	const lv_font_t *pill_font = pill_w < 100 ? &font_ui_18 : &font_ui_20;
	for (int i = 0; i < 3; i++) {
		lv_obj_t *pill = lv_btn_create(search_screen);
		lv_obj_set_size(pill, pill_w, SC(52));
		lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_shadow_width(pill, 0, 0);
		lv_obj_set_style_border_width(pill, 0, 0);
		lv_obj_set_style_pad_hor(pill, SC(8), 0);
		lv_obj_align(pill, LV_ALIGN_TOP_LEFT, page_cfg->padding + i * (pill_w + pill_gap), top + 78);
		lv_obj_add_event_cb(pill, search_pill_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
		lv_obj_t *label = lv_label_create(pill);
		lv_label_set_text(label, KINDS[i]);
		lv_obj_set_style_text_font(label, pill_font, 0);
		lv_obj_set_width(label, pill_w - 16);
		lv_obj_set_height(label, lv_font_get_line_height(pill_font));
		lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
		scrolltext_apply(label);
		lv_obj_center(label);
		search_pills[i] = pill;
	}
	lv_obj_set_scroll_dir(search_screen, LV_DIR_VER);
	paint_search_pills();

	search_keyboard = keyboard_create(search_screen, page_cfg->screen_width, SC(316), search_field, NULL, "ok",
									  search_accept_cb, NULL);
	switcher_attach_back_gesture(search_screen);
	theme_register_refresh(paint_search_pills);
}

// ---------------------------------------------------------------------------
// histories: Recently played and Search history
// ---------------------------------------------------------------------------

static void history_update_visible(lv_obj_t *container, void *owner) {
	if (!container || !owner) {
		return;
	}
	int32_t view_top = lv_obj_get_scroll_y(container);
	int32_t view_height = lv_obj_get_height(container);
	if (view_height <= 0) {
		lv_obj_update_layout(container);
		view_height = lv_obj_get_height(container);
	}
	int32_t margin = view_height > 0 ? view_height / 2 : 100;
	uint32_t children = lv_obj_get_child_count(container);
	int first = -1, last = -1;
	for (uint32_t c = 0; c < children; c++) {
		lv_obj_t *widget = lv_obj_get_child(container, (int32_t)c);
		int32_t y = lv_obj_get_y(widget);
		int32_t h = lv_obj_get_height(widget);
		if (y + h < view_top - margin || y > view_top + view_height + margin) {
			continue;
		}
		int row = (int)c;
		if (first < 0) {
			first = row;
		}
		last = row;
	}
	if (first < 0) {
		listrow_visible(owner, 0, -1);
	} else {
		listrow_visible(owner, first, last);
	}
}

static void played_scrolled_cb(lv_event_t *e) {
	(void)e;
	history_update_visible(played_container, (void *)&played_art_owner);
}

static void rebuild_played_screen(void) {
	if (!played_container) {
		return;
	}
	listrow_reset((void *)&played_art_owner);
	lv_obj_clean(played_container);
	played_view_count = 0;
	int count = ythistory_played_count();
	for (int i = 0; i < count && played_view_count < YT_HISTORY_MAX; i++) {
		yt_history_played_t entry;
		if (!ythistory_played_get(i, &entry)) {
			continue;
		}
		int view_index = played_view_count;
		played_view[played_view_count++] = entry;
		char detail[YT_NAME_MAX + 40] = "";
		char dur[24] = "";
		duration_text(entry.duration, dur, sizeof(dur));
		if (entry.channel[0] && dur[0]) {
			snprintf(detail, sizeof(detail), "%s \xC2\xB7 %s", entry.channel, dur);
		} else if (entry.channel[0]) {
			snprintf(detail, sizeof(detail), "%s", entry.channel);
		} else if (dur[0]) {
			snprintf(detail, sizeof(detail), "%s", dur);
		}
		char cover[YT_COVER_MAX];
		yt_cover_for_video(entry.id, cover, sizeof(cover));
		make_row_in(played_container, (void *)&played_art_owner, played_row_clicked_cb,
					entry.title[0] ? entry.title : "(untitled)", detail, cover, view_index, false);
	}
	lv_obj_update_layout(played_container);
	history_update_visible(played_container, (void *)&played_art_owner);
	if (played_empty) {
		lv_obj_set_hidden(played_empty, count > 0);
	}
	if (clear_played_btn) {
		lv_obj_set_hidden(clear_played_btn, count == 0);
	}
}

static void played_loaded_cb(lv_event_t *e) {
	(void)e;
	listart_set_root(storage_sd_root());
	rebuild_played_screen();
}

static void clear_played_cb(lv_event_t *e) {
	(void)e;
	if (switcher_back_drag_active()) {
		return;
	}
	ythistory_clear_played();
	rebuild_played_screen();
	toast_success("Recently played cleared");
}

static void played_row_clicked_cb(lv_event_t *e) {
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (index < 0 || index >= played_view_count) {
		return;
	}
	yt_history_played_t entry = played_view[index];
	// Reopened from history: bump to the top immediately; Details then loads
	// the full metadata (network) and its Play action records/starts playback.
	ythistory_add_played(entry.id, entry.title, entry.channel, entry.duration);
	job_t job = {0};
	job.kind = JOB_DETAILS_HISTORY;
	job.index = -1;
	snprintf(job.id, sizeof(job.id), "%s", entry.id);
	run(&job, "loading");
}

static void rebuild_search_history_screen(void) {
	if (!search_history_container) {
		return;
	}
	lv_obj_clean(search_history_container);
	search_view_count = 0;
	int count = ythistory_search_count();
	for (int i = 0; i < count && search_view_count < YT_HISTORY_MAX; i++) {
		char query[YT_HISTORY_QUERY_MAX];
		if (!ythistory_search_get(i, query, sizeof(query))) {
			continue;
		}
		int view_index = search_view_count;
		snprintf(search_view[search_view_count++], sizeof(search_view[0]), "%s", query);
		make_row_in(search_history_container, NULL, search_history_row_clicked_cb, query, NULL, NULL, view_index,
					false);
	}
	lv_obj_update_layout(search_history_container);
	if (search_history_empty) {
		lv_obj_set_hidden(search_history_empty, count > 0);
	}
	if (clear_search_btn) {
		lv_obj_set_hidden(clear_search_btn, count == 0);
	}
}

static void search_history_loaded_cb(lv_event_t *e) {
	(void)e;
	rebuild_search_history_screen();
}

static void clear_search_history_cb(lv_event_t *e) {
	(void)e;
	if (switcher_back_drag_active()) {
		return;
	}
	ythistory_clear_search();
	rebuild_search_history_screen();
	toast_success("Search history cleared");
}

static void search_history_row_clicked_cb(lv_event_t *e) {
	if (switcher_back_drag_active() || player_sheet_drag_active()) {
		return;
	}
	int index = (int)(intptr_t)lv_event_get_user_data(e);
	if (index < 0 || index >= search_view_count) {
		return;
	}
	char query[YT_HISTORY_QUERY_MAX];
	snprintf(query, sizeof(query), "%s", search_view[index]);
	if (search_field) {
		lv_textarea_set_text(search_field, query);
		keyboard_reset(search_keyboard);
		refresh_search_clear();
	}
	switch_screen(search_screen);
	submit_search(query);
}

static void open_played_cb(lv_event_t *e) {
	(void)e;
	switch_screen(played_screen);
}

static void open_search_history_cb(lv_event_t *e) {
	(void)e;
	switch_screen(search_history_screen);
}

static void build_played_page(void) {
	played_screen = own_screen();
	played_container = settingsrow_page(played_screen, page_cfg, "Recently played");
	lv_obj_set_scrollable(played_container, true);
	lv_obj_set_scroll_dir(played_container, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(played_container, LV_SCROLLBAR_MODE_AUTO);
	lv_obj_add_event_cb(played_container, played_scrolled_cb, LV_EVENT_SCROLL, NULL);

	lv_obj_t *title = settingsrow_page_title(played_screen);
	settingsrow_title_corner_slots(title, page_cfg, 1);
	clear_played_btn = corner_button_on(played_screen, 0, &icon_trash, clear_played_cb);
	lv_obj_set_hidden(clear_played_btn, true);

	played_empty = lv_label_create(played_screen);
	lv_label_set_text(played_empty, "No recently played videos.");
	lv_obj_set_width(played_empty, page_cfg->screen_width - 2 * page_cfg->padding);
	lv_obj_set_style_text_align(played_empty, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(played_empty, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(played_empty, &font_ui_24, 0);
	lv_obj_align(played_empty, LV_ALIGN_TOP_MID, 0, settingsrow_content_top(page_cfg) + 100);
	lv_obj_set_hidden(played_empty, true);

	lv_obj_add_event_cb(played_screen, played_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(played_screen);
}

static void build_search_history_page(void) {
	search_history_screen = own_screen();
	search_history_container = settingsrow_page(search_history_screen, page_cfg, "Search history");
	lv_obj_set_scrollable(search_history_container, true);
	lv_obj_set_scroll_dir(search_history_container, LV_DIR_VER);
	lv_obj_set_scrollbar_mode(search_history_container, LV_SCROLLBAR_MODE_AUTO);

	lv_obj_t *title = settingsrow_page_title(search_history_screen);
	settingsrow_title_corner_slots(title, page_cfg, 1);
	clear_search_btn = corner_button_on(search_history_screen, 0, &icon_trash, clear_search_history_cb);
	lv_obj_set_hidden(clear_search_btn, true);

	search_history_empty = lv_label_create(search_history_screen);
	lv_label_set_text(search_history_empty, "No search history.");
	lv_obj_set_width(search_history_empty, page_cfg->screen_width - 2 * page_cfg->padding);
	lv_obj_set_style_text_align(search_history_empty, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(search_history_empty, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(search_history_empty, &font_ui_24, 0);
	lv_obj_align(search_history_empty, LV_ALIGN_TOP_MID, 0, settingsrow_content_top(page_cfg) + 100);
	lv_obj_set_hidden(search_history_empty, true);

	lv_obj_add_event_cb(search_history_screen, search_history_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(search_history_screen);
}

// ---------------------------------------------------------------------------
// settings page
// ---------------------------------------------------------------------------

static void quality_refresh(void) {
	const int values[3] = {YT_QUALITY_OPUS70, YT_QUALITY_OPUS160, YT_QUALITY_AAC128};
	int current = yt_get_quality();
	for (int i = 0; i < 3; i++) {
		if (!quality_pills[i]) {
			continue;
		}
		bool on = values[i] == current;
		lv_obj_set_style_bg_color(quality_pills[i], on ? theme()->accent : theme()->surface_pressed, 0);
		lv_obj_set_style_text_color(lv_obj_get_child(quality_pills[i], 0),
									on ? lv_color_white() : theme()->text_primary, 0);
	}
}

static void quality_pick_cb(lv_event_t *e) {
	if (switcher_back_drag_active()) {
		return;
	}
	yt_set_quality((int)(intptr_t)lv_event_get_user_data(e));
	quality_refresh();
}

static void open_settings_cb(lv_event_t *e) {
	(void)e;
	quality_refresh();
	switch_screen(settings_screen);
}

static void build_settings_page(void) {
	settings_screen = own_screen();
	lv_obj_t *container = settingsrow_page(settings_screen, page_cfg, "YouTube settings");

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
	lv_label_set_text(name, "Audio quality");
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

	const int values[3] = {YT_QUALITY_OPUS70, YT_QUALITY_OPUS160, YT_QUALITY_AAC128};
	static const char *const labels[3] = {"Opus 70 kbps", "Opus 160 kbps", "AAC 128 kbps"};
	for (int i = 0; i < 3; i++) {
		lv_obj_t *btn = lv_btn_create(pills);
		lv_obj_set_size(btn, LV_SIZE_CONTENT, SC(56));
		lv_obj_set_style_pad_hor(btn, SC(22), 0);
		lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_shadow_width(btn, 0, 0);
		lv_obj_set_style_border_width(btn, 0, 0);
		lv_obj_add_event_cb(btn, quality_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)values[i]);
		lv_obj_t *label = lv_label_create(btn);
		lv_label_set_text(label, labels[i]);
		lv_obj_set_style_text_font(label, &font_ui_20, 0);
		lv_obj_center(label);
		quality_pills[i] = btn;
	}

	settingsrow_add(container, "Proxy", &proxy_value_label, NULL, NULL);
	lv_label_set_text(proxy_value_label, "Proxy if active, else direct");

	quality_refresh();
	theme_register_refresh(quality_refresh);
	switcher_attach_back_gesture(settings_screen);
}

// ---------------------------------------------------------------------------
// details page
// ---------------------------------------------------------------------------

static void details_play_cb(lv_event_t *e) {
	(void)e;
	job_t job = {0};
	if (details_from_history) {
		if (!details_history_video.id[0]) {
			return;
		}
		job.kind = JOB_PLAY_HISTORY;
		run(&job, NULL);
		return;
	}
	if (details_index < 0 || details_index >= result_count || !video_list_kind(list_kind)) {
		return;
	}
	job.kind = JOB_PLAY;
	job.index = details_index;
	run(&job, NULL);
}

static void build_details_page(void) {
	details_screen = own_screen();
	lv_obj_t *container = settingsrow_page(details_screen, page_cfg, "Video details");

	lv_obj_t *card = lv_obj_create(container);
	lv_obj_set_width(card, lv_pct(100));
	lv_obj_set_height(card, LV_SIZE_CONTENT);
	lv_obj_add_style(card, &theme_style_card, 0);
	lv_obj_set_style_radius(card, SC(12), 0);
	lv_obj_set_style_border_width(card, 0, 0);
	lv_obj_set_style_shadow_width(card, 0, 0);
	lv_obj_set_style_pad_all(card, SC(16), 0);
	lv_obj_set_style_pad_row(card, SC(10), 0);
	lv_obj_set_scrollable(card, false);
	lv_obj_set_event_bubble(card, true);
	lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

	details_image = lv_image_create(card);
	lv_obj_set_size(details_image, SC(180), SC(101));
	lv_image_set_inner_align(details_image, LV_IMAGE_ALIGN_CENTER);
	lv_image_set_src(details_image, &icon_music2);
	lv_obj_add_style(details_image, &theme_style_icon, 0);
	lv_obj_set_style_image_recolor_opa(details_image, LV_OPA_COVER, 0);

	details_title_label = lv_label_create(card);
	lv_label_set_long_mode(details_title_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(details_title_label, lv_pct(100));
	lv_obj_add_style(details_title_label, &theme_style_text, 0);
	lv_obj_set_style_text_font(details_title_label, &font_ui_22, 0);
	lv_label_set_text(details_title_label, "");

	details_meta_label = lv_label_create(card);
	lv_label_set_long_mode(details_meta_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(details_meta_label, lv_pct(100));
	lv_obj_add_style(details_meta_label, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(details_meta_label, &font_ui_18, 0);
	lv_label_set_text(details_meta_label, "");

	details_desc_label = lv_label_create(card);
	lv_label_set_long_mode(details_desc_label, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(details_desc_label, lv_pct(100));
	lv_obj_add_style(details_desc_label, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(details_desc_label, &font_ui_18, 0);
	lv_label_set_text(details_desc_label, "");

	details_play_row = settingsrow_action(container, "Play audio", details_play_cb, NULL);
	lv_obj_set_hidden(details_play_row, true);

	lv_obj_add_event_cb(details_screen, details_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(details_screen);
}

// ---------------------------------------------------------------------------
// main page
// ---------------------------------------------------------------------------

static void simple_job_cb(lv_event_t *e) {
	job_t job = {0};
	job.kind = (job_kind_t)(intptr_t)lv_event_get_user_data(e);
	run(&job, "loading");
}

static void rebuild_home(void) {
	lv_obj_clean(home_container);
	settingsrow_add(home_container, "Search YouTube", NULL, open_search_cb, NULL);
	settingsrow_add(home_container, "Recently played", NULL, open_played_cb, NULL);
	settingsrow_add(home_container, "Search history", NULL, open_search_history_cb, NULL);
	settingsrow_add(home_container, "Home", NULL, simple_job_cb, (void *)(intptr_t)JOB_HOME);
	settingsrow_add(home_container, "Trending", NULL, simple_job_cb, (void *)(intptr_t)JOB_TRENDING);
	settingsrow_add(home_container, "Settings", NULL, open_settings_cb, NULL);
}

static void home_loaded_cb(lv_event_t *e) {
	(void)e;
	if (page_addon_dir && page_addon_dir[0]) {
		ytcache_set_root(page_addon_dir);
	}
	listart_set_root(storage_sd_root());
	rebuild_home();
}

static void build_list_page(void) {
	list_screen = own_screen();
	lv_obj_add_event_cb(list_screen, list_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	list_container = settingsrow_page(list_screen, page_cfg, "YouTube");
	list_title = settingsrow_page_title(list_screen);

	list_empty = lv_label_create(list_screen);
	lv_label_set_text(list_empty, "No results.");
	lv_obj_set_style_text_align(list_empty, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_add_style(list_empty, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(list_empty, &font_ui_24, 0);
	lv_obj_align(list_empty, LV_ALIGN_TOP_MID, 0, settingsrow_content_top(page_cfg) + 100);
	lv_obj_set_hidden(list_empty, true);

	lv_obj_add_event_cb(list_container, list_scrolled_cb, LV_EVENT_SCROLL, NULL);
	switcher_attach_back_gesture(list_screen);
	switcher_set_back_guard(list_screen, list_back_guard);
	switcher_set_back_guard_peek(list_screen, list_back_has_step);
	player_sheet_attach_drag(list_screen, true);
	player_sheet_attach_drag(list_container, true);
}

void ytpage_init(gui_config_t *cfg, const char *addon_id, const char *addon_dir) {
	page_cfg = cfg;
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
	details_index = -1;
	details_from_history = false;
	memset(&details_history_video, 0, sizeof(details_history_video));
	played_view_count = 0;
	search_view_count = 0;
	last_seen_play_path[0] = '\0';
	search_kind_index = 0;

	yt_screen = own_screen();
	home_container = settingsrow_page(yt_screen, cfg, "YouTube");
	settingsrow_title_corner_slots(settingsrow_page_title(yt_screen), cfg, 2);
	settings_btn = corner_button_on(yt_screen, 0, &icon_music_settings, open_settings_cb);
	search_btn = corner_button_on(yt_screen, 1, &icon_search, open_search_cb);

	build_list_page();
	build_search_page();
	build_played_page();
	build_search_history_page();
	build_settings_page();
	build_details_page();
	build_busy_layer(cfg);
	ytcache_set_slow_start_cb(on_slow_start);

	device_state_add_prepare_cb(ytpage_prepare_track);
	hooks_installed = true;

	queue_watch_timer = lv_timer_create(queue_watch_cb, 1000, NULL);
	power_slow_in_standby(queue_watch_timer, 5000);
	listart_set_root(storage_sd_root());
	if (page_addon_dir && page_addon_dir[0]) {
		ytcache_set_root(page_addon_dir);
	}
	rebuild_home();

	lv_obj_add_event_cb(yt_screen, home_loaded_cb, LV_EVENT_SCREEN_LOADED, NULL);
	switcher_attach_back_gesture(yt_screen);
	player_sheet_attach_drag(yt_screen, true);
	player_sheet_attach_drag(home_container, true);
}

bool ytpage_stop(void) {
	pthread_mutex_lock(&job_lock);
	page_stopping = true;
	have_pending = false;
	pthread_cond_broadcast(&job_ready);
	pthread_mutex_unlock(&job_lock);

	pthread_mutex_lock(&prefetch_lock);
	prefetch_want_id = 0;
	pthread_cond_broadcast(&prefetch_ready);
	pthread_mutex_unlock(&prefetch_lock);

	if (queue_watch_timer) {
		power_forget_timer(queue_watch_timer);
		lv_timer_delete(queue_watch_timer);
		queue_watch_timer = NULL;
	}

	if (hooks_installed) {
		theme_unregister_refresh(paint_search_pills);
		theme_unregister_refresh(quality_refresh);
		device_state_remove_prepare_cb(ytpage_prepare_track);
		hooks_installed = false;
	}
	ytcache_set_slow_start_cb(NULL);
	popover_close();
	confirm_close();

	bool cache_ok = ytcache_stop();

	int left = yt_threads_wait(&page_threads, YT_STOP_WAIT_MS);
	if (left > 0) {
		fprintf(stderr, "youtube: %d worker%s still running at stop\n", left, left == 1 ? "" : "s");
	}

	switcher_forget_screen(list_screen);
	switcher_forget_screen(search_screen);
	switcher_forget_screen(settings_screen);
	switcher_forget_screen(details_screen);
	switcher_forget_screen(played_screen);
	switcher_forget_screen(search_history_screen);
	player_forget_screen(list_screen);
	player_forget_screen(search_screen);
	player_forget_screen(settings_screen);
	player_forget_screen(details_screen);
	player_forget_screen(played_screen);
	player_forget_screen(search_history_screen);

	listrow_reset((void *)&list_art_owner);
	listrow_reset((void *)&details_art_owner);
	listrow_reset((void *)&played_art_owner);
	listrow_stop();

	busy_hide();
	if (busy_layer) {
		lv_obj_delete(busy_layer);
		busy_layer = NULL;
	}
	if (list_screen) {
		lv_obj_delete(list_screen);
	}
	if (search_screen) {
		lv_obj_delete(search_screen);
	}
	if (settings_screen) {
		lv_obj_delete(settings_screen);
	}
	if (details_screen) {
		lv_obj_delete(details_screen);
	}
	if (played_screen) {
		lv_obj_delete(played_screen);
	}
	if (search_history_screen) {
		lv_obj_delete(search_history_screen);
	}

	home_container = NULL;
	settings_btn = NULL;
	search_btn = NULL;
	list_container = NULL;
	list_title = NULL;
	list_empty = NULL;
	search_field = NULL;
	search_clear_btn = NULL;
	search_keyboard = NULL;
	quality_pills[0] = quality_pills[1] = quality_pills[2] = NULL;
	proxy_value_label = NULL;
	details_image = NULL;
	details_title_label = NULL;
	details_meta_label = NULL;
	details_desc_label = NULL;
	details_play_row = NULL;
	played_container = NULL;
	played_empty = NULL;
	clear_played_btn = NULL;
	search_history_container = NULL;
	search_history_empty = NULL;
	clear_search_btn = NULL;
	for (int i = 0; i < 3; i++) {
		search_pills[i] = NULL;
	}
	list_screen = NULL;
	search_screen = NULL;
	settings_screen = NULL;
	details_screen = NULL;
	played_screen = NULL;
	search_history_screen = NULL;
	yt_screen = NULL;

	result_count = 0;
	result_from = 0;
	result_kind = JOB_NONE;
	result_title[0] = '\0';
	result_error[0] = '\0';
	list_kind = JOB_NONE;
	page_more = false;
	page_loading = false;
	menu_index = -1;
	details_index = -1;
	details_from_history = false;
	memset(&details_history_video, 0, sizeof(details_history_video));
	played_view_count = 0;
	search_view_count = 0;
	last_seen_play_path[0] = '\0';
	list_history_len = 0;
	have_current_list = false;
	memset(&current_list_job, 0, sizeof(current_list_job));
	queued_count = 0;
	waiting_for_track = false;
	worker_started = false;
	prefetch_started = false;
	prefetch_want_id = 0;
	prefetch_failed_id = 0;
	prefetch_failed_ms = 0;
	prefetch_failed_count = 0;
	prefetch_urgent_id = 0;
	if (left == 0 && cache_ok) {
		page_stopping = false;
	}
	return left == 0 && cache_ok;
}
