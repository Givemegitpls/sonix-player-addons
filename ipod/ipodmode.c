#include "ipodmode.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gui/fonts/fonts.h"
#include "src/gui/nowplaying/player.h"
#include "src/gui/nowplaying/coverloader.h"
#include "src/gui/shell/corners.h"
#include "src/gui/shell/icons.h"
#include "src/gui/shell/switcher.h"
#include "src/gui/shell/theme.h"
#include "src/gui/shell/topbar.h"
#include "src/system/core/lang.h"
#include "src/system/library/library.h"
#include "src/system/library/playlists.h"
#include "src/system/device/power.h"
#include "src/system/playback/device_state.h"
#include "src/system/playback/playlist.h"

#include "src/addon/addon.h"
#include "common/store.h"

// Cover Flow's sleeves come from the player's coverloader, which addresses them
// by slot. Rage-os grew the pool with a dedicated range
// (COVERLOADER_IPOD_BASE 208, COVERLOADER_IPOD_COUNT 9, COVERLOADER_SLOTS 229);
// this fork keeps the player's 108 slots, so the flow borrows the album
// carousel's own range (84..89). The two are never on screen together: the
// carousel belongs to Now Playing, this page is a screen of its own. Six slots:
// the centre sleeve plus up to three fanned to each side.
#define COVERLOADER_IPOD_BASE COVERLOADER_COVERFLOW_BASE
#define COVERLOADER_IPOD_COUNT 6

#define DESIGN_W 480
#define DESIGN_H 800
#define WHEEL_SIZE 300
#define WHEEL_HUB 104
#define WHEEL_TAP_SLOP 12
#define WHEEL_STEP_RADIANS .13125f
#define PI 3.14159265359f
#define VOLUME_SHOW_MS 1300
#define DISPLAY_POLL_MS 200
#define LCD_HEADER_H 34
#define LCD_H 350
#define SLEEVE_SIZE 176
#define SLEEVE_FAR_HEIGHT 148
#define REFLECTION_H 42
#define SLEEVE_IMAGE_H (SLEEVE_SIZE + REFLECTION_H)
#define BAR_W 302
#define BAR_H 22
#define WHEEL_INK 0xe7eef4

static lv_obj_t *screen, *wheel;
static lv_obj_t *cover, *placeholder, *status_icon, *mode_icon, *battery_fill;
static lv_obj_t *position, *title, *artist, *album, *elapsed, *remaining, *bar_fill;
static lv_obj_t *lcd_heading, *now_content, *browse_content, *flow_content, *flow_image, *flow_caption, *flow_artist;
static lv_obj_t *menu_rows[6], *menu_labels[6], *menu_arrows[6];
static lv_timer_t *flow_timer;
static lv_timer_t *display_timer;
static int scale_w;
static bool volume_shown;
static uint32_t volume_at;
static uint32_t displayed_art_fp;
static store_t settings;   // <addon dir>/settings.ini: the theme choice
static int theme_choice;   // 0 = follow the player, 1 = dark, 2 = light
static int wheel_speed;    // 0 = slow, 1 = normal, 2 = fast
static char ipod_track[1024];
static uint16_t sleeve_pixels[SLEEVE_SIZE * SLEEVE_IMAGE_H];
static const lv_image_dsc_t sleeve_image = {
	.header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
			   .w = SLEEVE_SIZE, .h = SLEEVE_IMAGE_H, .stride = SLEEVE_SIZE * 2},
	.data_size = sizeof(sleeve_pixels),
	.data = (const uint8_t *)sleeve_pixels,
};

static struct {
	bool active, moved, have_angle;
	lv_point_t start;
	float angle, travel;
} touch;

// The LCD colours, from the player's theme: a light iPod screen on the light
// theme, a dark one on the dark and AMOLED themes. Read once when the page is
// built; an addon with "unload": "leave" is rebuilt on every entry, so a theme
// switch in Settings is picked up the next time the tile is opened.
typedef struct {
	uint32_t bg, ink, header_top, header_bottom, header_rule, status;
	uint32_t battery_body, battery_edge, battery_fill, placeholder, note;
	uint32_t track, bar_top, bar_hi, bar_waist, bar_bottom, blank;
} ipod_palette_t;

static ipod_palette_t pal;

static void palette_load(void) {
	bool dark = theme_choice == 1 ? true : theme_choice == 2 ? false : theme_is_dark();
	if (dark) {
		pal = (ipod_palette_t){
			.bg = 0x1c1d1b, .ink = 0xe8e8e6,
			.header_top = 0x2b2c2a, .header_bottom = 0x141514, .header_rule = 0x3a3b39,
			.status = 0x6fb8d8, .battery_body = 0x3a3d38, .battery_edge = 0x8a8f86,
			.battery_fill = 0x6ca450, .placeholder = 0x2a2b29, .note = 0x9aa098,
			.track = 0x33352f, .bar_top = 0x3a3d3a, .bar_hi = 0x4a4d4a,
			.bar_waist = 0x353835, .bar_bottom = 0x2e312e, .blank = 0x2a2b29,
		};
	} else {
		pal = (ipod_palette_t){
			.bg = 0xf5f5f3, .ink = 0x1c1d1b,
			.header_top = 0xf2f4f5, .header_bottom = 0xa8afb1, .header_rule = 0x81827b,
			.status = 0x217c9d, .battery_body = 0x9da596, .battery_edge = 0x65735e,
			.battery_fill = 0x6ca450, .placeholder = 0xe0e1df, .note = 0x777c75,
			.track = 0xe6e8e9, .bar_top = 0xc1c7ca, .bar_hi = 0xf2f3f4,
			.bar_waist = 0xe2e5e7, .bar_bottom = 0xd4d8da, .blank = 0xd9dcdd,
		};
	}
}

// The addon's own settings, on the card beside addon.so. Only the theme is kept.
static void settings_load(const char *dir) {
	char path[STORE_PATH_MAX];
	snprintf(path, sizeof(path), "%s/settings.ini", dir);
	store_init(&settings, path);
	store_load(&settings);
	theme_choice = store_get_int(&settings, "theme", 0);
	if (theme_choice < 0 || theme_choice > 2) {
		theme_choice = 0;
	}
	wheel_speed = store_get_int(&settings, "wheel", 1);
	if (wheel_speed < 0 || wheel_speed > 2) {
		wheel_speed = 1;
	}
}

static int scale(int value) { return (value * scale_w + DESIGN_W / 2) / DESIGN_W; }

static void place(lv_obj_t *obj, int x, int y, int w, int h) {
	lv_obj_set_pos(obj, scale(x), scale(y));
	lv_obj_set_size(obj, scale(w), scale(h));
}

static lv_obj_t *panel(lv_obj_t *parent, uint32_t color) {
	lv_obj_t *obj = lv_obj_create(parent);
	lv_obj_remove_style_all(obj);
	lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_set_clickable(obj, false);
	lv_obj_set_scrollable(obj, false);
	return obj;
}

static void gradient_to(lv_obj_t *obj, lv_grad_dir_t direction, uint32_t color) {
	lv_obj_set_style_bg_grad_dir(obj, direction, 0);
	lv_obj_set_style_bg_grad_color(obj, lv_color_hex(color), 0);
}

static lv_obj_t *lcd_label(lv_obj_t *parent, int x, int y, int w, const lv_font_t *font, lv_text_align_t align) {
	lv_obj_t *label = lv_label_create(parent);
	lv_obj_set_style_text_font(label, font, 0);
	lv_obj_set_style_text_color(label, lv_color_hex(pal.ink), 0);
	lv_obj_set_style_text_align(label, align, 0);
	lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
	lv_obj_set_pos(label, scale(x), scale(y));
	lv_obj_set_width(label, scale(w));
	lv_obj_set_height(label, lv_font_get_line_height(font));
	return label;
}

static lv_obj_t *glyph(lv_obj_t *parent, const lv_image_dsc_t *src, int size, uint32_t ink) {
	lv_obj_t *image = lv_image_create(parent);
	lv_obj_set_size(image, scale(size), scale(size));
	lv_image_set_inner_align(image, LV_IMAGE_ALIGN_CONTAIN);
	lv_image_set_src(image, src);
	lv_obj_set_style_image_recolor(image, lv_color_hex(ink), 0);
	lv_obj_set_style_image_recolor_opa(image, LV_OPA_COVER, 0);
	return image;
}

static void skip_glyph_cb(lv_event_t *e) {
	bool previous = lv_event_get_user_data(e) != NULL;
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t area;
	lv_obj_get_coords(lv_event_get_target(e), &area);
	int direction = previous ? -1 : 1;
	int origin = previous ? area.x2 : area.x1;
	int middle = (area.y1 + area.y2) / 2;
	lv_color_t ink = lv_color_hex(WHEEL_INK);
	for (int i = 0; i < 2; i++) {
		int base = origin + direction * scale(2 + 11 * i);
		int tip = base + direction * scale(11);
		lv_draw_triangle_dsc_t draw;
		lv_draw_triangle_dsc_init(&draw);
		draw.color = ink;
		draw.opa = LV_OPA_COVER;
		draw.p[0] = (lv_point_precise_t){base, area.y1};
		draw.p[1] = (lv_point_precise_t){base, area.y2};
		draw.p[2] = (lv_point_precise_t){tip, middle};
		lv_draw_triangle(layer, &draw);
	}
	lv_draw_rect_dsc_t stop;
	lv_draw_rect_dsc_init(&stop);
	stop.bg_color = ink;
	stop.bg_opa = LV_OPA_COVER;
	lv_area_t bar = area;
	if (previous) {
		bar.x2 = bar.x1 + scale(3) - 1;
	} else {
		bar.x1 = bar.x2 - scale(3) + 1;
	}
	lv_draw_rect(layer, &stop, &bar);
}

static void set_label(lv_obj_t *label, const char *value) {
	if (strcmp(lv_label_get_text(label), value)) {
		lv_label_set_text(label, value);
	}
}

static void set_clock(lv_obj_t *label, unsigned seconds, bool negative) {
	char time[24];
	const char *sign = negative ? "-" : "";
	if (seconds >= 3600) {
		snprintf(time, sizeof(time), "%s%u:%02u:%02u", sign, seconds / 3600, seconds / 60 % 60, seconds % 60);
	} else {
		snprintf(time, sizeof(time), "%s%u:%02u", sign, seconds / 60, seconds % 60);
	}
	set_label(label, time);
}

void ipod_page_release_art(void) {
	if (displayed_art_fp) {
		displayed_art_fp = 0;
		lv_obj_set_hidden(cover, true);
		lv_obj_set_hidden(placeholder, false);
	}
}

// Project the sleeve as a plane turned away on the right. The reflection
// shares its vanishing point and starts at the foot of each column.
static bool render_sleeve(const lv_image_dsc_t *art) {
	if (!art || !art->data || art->header.cf != LV_COLOR_FORMAT_RGB565 ||
		!art->header.w || !art->header.h || art->header.stride < art->header.w * 2) {
		return false;
	}
	int width = art->header.w, height = art->header.h;
	int edge = LV_MAX(width, height);
	int w = LV_MAX(1, width * SLEEVE_SIZE / edge);
	int h = LV_MAX(1, height * SLEEVE_SIZE / edge);
	int left = (SLEEVE_SIZE - w) / 2;
	uint16_t paper = lv_color_to_u16(lv_color_hex(pal.bg));
	const uint16_t *source = (const uint16_t *)art->data;
	int stride = art->header.stride / 2;
	for (size_t i = 0; i < sizeof(sleeve_pixels) / sizeof(*sleeve_pixels); i++) {
		sleeve_pixels[i] = paper;
	}
	int span = SLEEVE_SIZE - 1;
	int full_scale = SLEEVE_SIZE * span;
	for (int x = 0; x < SLEEVE_SIZE; x++) {
		int depth = full_scale - (SLEEVE_SIZE - SLEEVE_FAR_HEIGHT) * x;
		int plane_x = (x * SLEEVE_FAR_HEIGHT * span + depth / 2) / depth;
		if (plane_x < left || plane_x >= left + w) {
			continue;
		}
		int column_h = LV_MAX(1, (h * depth + full_scale / 2) / full_scale);
		int top = (SLEEVE_SIZE - column_h) / 2;
		int sx = (plane_x - left) * width / w;
		for (int y = 0; y < column_h; y++) {
			sleeve_pixels[(top + y) * SLEEVE_SIZE + x] = source[(y * height / column_h) * stride + sx];
		}
		int reflection_top = top + column_h;
		int fade_h = (REFLECTION_H * depth + full_scale / 2) / full_scale;
		for (int y = 0; y < LV_MIN(fade_h, column_h); y++) {
			uint8_t opacity = 84 * (fade_h - 1 - y) / (fade_h - 1);
			int src_y = (column_h - 1 - y) * height / column_h;
			uint16_t color = source[src_y * stride + sx];
			sleeve_pixels[(reflection_top + y) * SLEEVE_SIZE + x] = lv_color_16_16_mix(color, paper, opacity);
		}
	}
	return true;
}

// player_cover_image() hands back &current_cover.dsc -- the same address for
// the whole run -- so comparing pointers never sees a track change (the trap
// cassette/cpage.c documents). Fingerprint the pixels instead: w/h/stride and
// every ~nth byte is enough to tell one sleeve from another.
static uint32_t art_fingerprint(const lv_image_dsc_t *art) {
	if (!art || !art->data || !art->data_size) {
		return 0;
	}
	uint32_t hash = 2166136261u;
	hash = (hash ^ art->header.w) * 16777619u;
	hash = (hash ^ art->header.h) * 16777619u;
	hash = (hash ^ art->header.stride) * 16777619u;
	uint32_t step = art->data_size / 2048;
	if (step < 1) {
		step = 1;
	}
	const uint8_t *bytes = art->data;
	for (uint32_t i = 0; i < art->data_size; i += step) {
		hash = (hash ^ bytes[i]) * 16777619u;
	}
	return hash ? hash : 1;
}

#define MENU_ROWS 6
#define MENU_ROW_H 52
#define MENU_DEPTH 8
#define FLOW_W 480
#define FLOW_H 250
#define FLOW_ART_SIZE 184
#define FLOW_SIDE_COVERS (COVERLOADER_IPOD_COUNT / 2)

typedef enum { IPOD_MAIN, IPOD_MUSIC, IPOD_LIBRARY, IPOD_PLAYLISTS, IPOD_NOW, IPOD_FLOW, IPOD_SETTINGS } ipod_page_t;

typedef struct {
	ipod_page_t page;
	library_index_t *index;
	library_list_t kind;
	library_filter_t filter;
	char value[256], heading[256];
	int selected, top, count;
	char **playlists;
} ipod_menu_t;

static ipod_menu_t menus[MENU_DEPTH];
static int menu_depth;
static bool menus_active;

typedef struct {
	int index;
	bool pending;
	cover_image_t art;
} ipod_flow_card_t;

static ipod_flow_card_t flow_cards[COVERLOADER_IPOD_COUNT];
static uint16_t *flow_pixels;
static lv_image_dsc_t flow_picture;
static float flow_position;
static bool flow_dirty;

static void update_display(lv_timer_t *timer);
static void menu_render(void);
static void menu_select(void);
static void rebuild_for_theme(void);
static void rebuild_post(void *user);

static ipod_menu_t *current_menu(void) { return &menus[menu_depth]; }

static void flow_clear(void) {
	for (int i = 0; i < COVERLOADER_IPOD_COUNT; i++) {
		coverloader_release(COVERLOADER_IPOD_BASE + i);
		cover_free(&flow_cards[i].art);
		flow_cards[i].index = -1;
		flow_cards[i].pending = false;
	}
	if (flow_image) lv_image_set_src(flow_image, NULL);
	free(flow_pixels);
	flow_pixels = NULL;
	if (flow_timer) lv_timer_pause(flow_timer);
}

static void menu_close(ipod_menu_t *menu) {
	library_index_close(menu->index);
	for (int i = 0; i < menu->count && menu->playlists; i++) free(menu->playlists[i]);
	free(menu->playlists);
	memset(menu, 0, sizeof(*menu));
}

static void menus_close(void) {
	flow_clear();
	for (int i = 0; i < MENU_DEPTH; i++) menu_close(&menus[i]);
	menu_depth = 0;
	menus_active = false;
}

typedef struct { char name[256], path[1024], artist[256]; bool found; } ipod_row_t;

static bool menu_read_row(const char *name, const char *path, const char *artist_name, void *user) {
	ipod_row_t *row = user;
	snprintf(row->name, sizeof(row->name), "%s", name ? name : "");
	snprintf(row->path, sizeof(row->path), "%s", path ? path : "");
	snprintf(row->artist, sizeof(row->artist), "%s", artist_name ? artist_name : "");
	row->found = true;
	return false;
}

static bool menu_row(ipod_menu_t *menu, int index, ipod_row_t *row) {
	memset(row, 0, sizeof(*row));
	if (index < 0 || index >= menu->count) return false;
	if (menu->page == IPOD_MAIN) {
		static const char *const names[] = {"Music", "Now Playing", "Cover Flow", "Settings"};
		snprintf(row->name, sizeof(row->name), "%s", names[index]);
	} else if (menu->page == IPOD_SETTINGS) {
		static const char *const themes[] = {"System", "Dark", "Light"};
		static const char *const speeds[] = {"Slow", "Normal", "Fast"};
		if (index == 0) {
			snprintf(row->name, sizeof(row->name), "Theme: %s", themes[theme_choice]);
		} else {
			snprintf(row->name, sizeof(row->name), "Wheel: %s", speeds[wheel_speed]);
		}
	} else if (menu->page == IPOD_MUSIC) {
		static const char *const names[] = {"Artists", "Albums", "Songs", "Genres", "Playlists"};
		snprintf(row->name, sizeof(row->name), "%s", names[index]);
	} else if (menu->page == IPOD_PLAYLISTS) {
		snprintf(row->name, sizeof(row->name), "%s", menu->playlists[index]);
	} else {
		library_index_window(menu->index, index, 1, menu_read_row, row);
		return row->found;
	}
	return true;
}

static bool menu_playlist_name(const char *name, void *user) {
	ipod_menu_t *menu = user;
	char *copy = strdup(name);
	if (!copy) return false;
	char **grown = realloc(menu->playlists, (size_t)(menu->count + 1) * sizeof(*grown));
	if (!grown) {
		free(copy);
		return false;
	}
	menu->playlists = grown;
	menu->playlists[menu->count++] = copy;
	return true;
}

static void menu_reopen(ipod_menu_t *menu) {
	library_index_close(menu->index);
	menu->index = NULL;
	if (library_is_open()) {
		menu->index = library_index_open(menu->kind, menu->filter, menu->value[0] ? menu->value : NULL,
										 LIBRARY_ORDER_DEFAULT, false);
	}
	menu->count = library_index_count(menu->index);
	menu->selected = LV_CLAMP(0, menu->selected, LV_MAX(0, menu->count - 1));
	menu->top = LV_MIN(menu->top, menu->selected);
}

static void menu_open(ipod_page_t page, const char *heading, library_list_t kind,
					  library_filter_t filter, const char *value) {
	if (menu_depth + 1 >= MENU_DEPTH) return;
	if (current_menu()->page == IPOD_FLOW) flow_clear();
	ipod_menu_t *menu = &menus[++menu_depth];
	memset(menu, 0, sizeof(*menu));
	menu->page = page;
	menu->kind = kind;
	menu->filter = filter;
	snprintf(menu->heading, sizeof(menu->heading), "%s", heading);
	snprintf(menu->value, sizeof(menu->value), "%s", value ? value : "");
	if (page == IPOD_MUSIC) menu->count = 5;
	if (page == IPOD_SETTINGS) {
		menu->count = 2;
	}
	if (page == IPOD_PLAYLISTS && library_is_open()) playlists_for_each(menu_playlist_name, menu);
	if (page == IPOD_LIBRARY || page == IPOD_FLOW) menu_reopen(menu);
	flow_position = menu->selected;
	menu_render();
}

static void menu_back(void) {
	if (!menu_depth) return;
	if (current_menu()->page == IPOD_FLOW) flow_clear();
	menu_close(current_menu());
	menu_depth--;
	flow_position = current_menu()->selected;
	menu_render();
}

static void menu_move(int steps) {
	ipod_menu_t *menu = current_menu();
	menu->selected = LV_CLAMP(0, menu->selected + steps, LV_MAX(0, menu->count - 1));
	if (menu->page == IPOD_FLOW) {
		flow_dirty = true;
		return;
	}
	menu_render();
}

static void menu_select(void) {
	ipod_menu_t *menu = current_menu();
	if (menu->index && library_index_stale(menu->index)) {
		if (menu->page == IPOD_FLOW) flow_clear();
		menu_reopen(menu);
		flow_position = menu->selected;
		menu_render();
		return;
	}
	ipod_row_t row;
	if (!menu_row(menu, menu->selected, &row)) return;
	if (menu->page == IPOD_SETTINGS) {
		if (menu->selected == 0) {
			theme_choice = (theme_choice + 1) % 3;
			store_set_int(&settings, "theme", theme_choice);
			store_save(&settings);
			// Deleting the wheel from inside its own event would be a use-after-
			// free; rebuild once the event has returned.
			gui_post(rebuild_post, NULL);
		} else {
			wheel_speed = (wheel_speed + 1) % 3;
			store_set_int(&settings, "wheel", wheel_speed);
			store_save(&settings);
			menu_render();
		}
		return;
	}
	if (menu->page == IPOD_MAIN) {
		switch (menu->selected) {
		case 0: menu_open(IPOD_MUSIC, "Music", 0, 0, NULL); break;
		case 1: menu_open(IPOD_NOW, "Now Playing", 0, 0, NULL); break;
		case 2: menu_open(IPOD_FLOW, "Cover Flow", LIBRARY_LIST_ALBUMS, LIBRARY_FILTER_NONE, NULL); break;
		case 3: menu_open(IPOD_SETTINGS, "Settings", 0, 0, NULL); break;
		}
	} else if (menu->page == IPOD_MUSIC) {
		static const library_list_t kinds[] = {LIBRARY_LIST_ARTISTS, LIBRARY_LIST_ALBUMS, LIBRARY_LIST_TRACKS,
											   LIBRARY_LIST_GENRES};
		if (menu->selected == 4) menu_open(IPOD_PLAYLISTS, row.name, 0, 0, NULL);
		else menu_open(IPOD_LIBRARY, row.name, kinds[menu->selected], LIBRARY_FILTER_NONE, NULL);
	} else if (menu->page == IPOD_PLAYLISTS) {
		menu_open(IPOD_LIBRARY, row.name, LIBRARY_LIST_PLAYLIST, LIBRARY_FILTER_NONE, row.name);
	} else if (menu->kind == LIBRARY_LIST_ALBUMS) {
		char shown[256];
		library_album_title(row.name, shown, sizeof(shown));
		menu_open(IPOD_LIBRARY, shown, LIBRARY_LIST_TRACKS, LIBRARY_FILTER_ALBUM, row.name);
	} else if (menu->kind == LIBRARY_LIST_ARTISTS || menu->kind == LIBRARY_LIST_GENRES) {
		menu_open(IPOD_LIBRARY, row.name, LIBRARY_LIST_ALBUMS,
				  menu->kind == LIBRARY_LIST_ARTISTS ? LIBRARY_FILTER_ARTIST : LIBRARY_FILTER_GENRE, row.name);
	} else if (row.path[0] && device_state_play_index(library_index_clone(menu->index), menu->selected)) {
		player_refresh_now_playing();
		menu_open(IPOD_NOW, "Now Playing", 0, 0, NULL);
	}
}

static void lcd_exit(lv_event_t *e) {
	(void)e;
	player_refresh_now_playing();
	back_btn_cb(NULL);
}

// Render a fixed window of cached sleeves. Column heights form a perspective plane,
// with a reflection attached to each column, as on the Now Playing sleeve.
static void flow_draw_card(const cover_image_t *art, float offset) {
	float tilt = fminf(1, fabsf(offset));
	int w = (int)(184 - 88 * tilt);
	int h = (int)(184 - 18 * tilt);
	// Neighbours overlap the central sleeve and each other. Beyond the first
	// neighbour the fan advances in narrower steps, continuing off both edges.
	float distance = fabsf(offset);
	float shift = 110 * fminf(1, distance) + 34 * fmaxf(0, distance - 1);
	if (offset < 0) shift = -shift;
	int left = (int)(FLOW_W / 2 + shift - w / 2);
	const uint16_t *src = (const uint16_t *)art->pixels;
	uint16_t paper = lv_color_to_u16(lv_color_hex(pal.bg));
	uint16_t blank = lv_color_to_u16(lv_color_hex(pal.blank));
	for (int x = 0; x < w; x++) {
		int dx = left + x;
		if (dx < 0 || dx >= FLOW_W) continue;
		float across = (float)x / LV_MAX(1, w - 1);
		float far = offset < 0 ? across : 1 - across;
		float depth = 1 - .30f * tilt * far;
		int column_h = (int)(h * depth);
		int top = 14 + (184 - column_h) / 2;
		float projection = across * (offset < 0 ? 1 - .30f * tilt : 1) / depth;
		int source_x = src ? LV_MIN((int)(projection * (art->dsc.header.w - 1)),
									art->dsc.header.w - 1) : 0;
		for (int y = 0; y < column_h + 35; y++) {
			int dy = top + y;
			if (dy >= FLOW_H) break;
			int sy = y < column_h ? y : 2 * column_h - 1 - y;
			uint16_t ink = blank;
			if (src) {
				int source_y = LV_CLAMP(0, sy * art->dsc.header.h / column_h, art->dsc.header.h - 1);
				ink = src[source_y * (art->dsc.header.stride / 2) + source_x];
			}
			if (y >= column_h) ink = lv_color_16_16_mix(ink, paper, 75 * (34 - (y - column_h)) / 34);
			flow_pixels[dy * FLOW_W + dx] = ink;
		}
	}
}

static void flow_tick(lv_timer_t *timer) {
	(void)timer;
	if (!menus_active || current_menu()->page != IPOD_FLOW || !flow_pixels) return;
	ipod_menu_t *menu = current_menu();
	if (fabsf(flow_position - menu->selected) > .002f) {
		flow_position += (menu->selected - flow_position) * .27f;
		if (fabsf(flow_position - menu->selected) < .01f) flow_position = menu->selected;
		flow_dirty = true;
	}
	int centre = (int)roundf(flow_position);
	int first = LV_MAX(0, centre - FLOW_SIDE_COVERS), last = LV_MIN(menu->count, centre + FLOW_SIDE_COVERS + 1);
	for (int i = 0; i < COVERLOADER_IPOD_COUNT; i++) {
		ipod_flow_card_t *card = &flow_cards[i];
		if (card->index >= first && card->index < last) continue;
		coverloader_release(COVERLOADER_IPOD_BASE + i);
		cover_free(&card->art);
		card->index = -1;
		card->pending = false;
	}
	// The centre gets first request and explicit worker priority.
	for (int i = 0; i < COVERLOADER_IPOD_COUNT; i++) {
		int offset = (i + 1) / 2;
		if (i % 2) offset = -offset;
		int index = centre + offset;
		if (index < first || index >= last) continue;
		int slot = index % COVERLOADER_IPOD_COUNT;
		ipod_flow_card_t *card = &flow_cards[slot];
		if (card->index != index) {
			ipod_row_t row;
			if (!menu_row(menu, index, &row)) continue;
			card->index = index;
			if (row.path[0]) {
				coverloader_request(COVERLOADER_IPOD_BASE + slot, row.path, FLOW_ART_SIZE);
				card->pending = true;
			}
			flow_dirty = true;
		}
		if (card->pending) {
			bool finished = false;
			if (coverloader_take(COVERLOADER_IPOD_BASE + slot, &card->art, &finished)) flow_dirty = true;
			card->pending = !finished;
		}
	}
	if (!flow_dirty) return;
	flow_dirty = false;
	uint16_t paper = lv_color_to_u16(lv_color_hex(pal.bg));
	for (int i = 0; i < FLOW_W * FLOW_H; i++) flow_pixels[i] = paper;
	// Far sleeves first so the centre always draws on top.
	for (int i = COVERLOADER_IPOD_COUNT - 1; i >= 0; i--) {
		int offset = (i + 1) / 2;
		if (i % 2) offset = -offset;
		int index = centre + offset;
		if (index < first || index >= last) continue;
		ipod_flow_card_t *card = &flow_cards[index % COVERLOADER_IPOD_COUNT];
		if (card->index == index) flow_draw_card(&card->art, index - flow_position);
	}
	ipod_row_t row;
	char shown[256] = "";
	if (menu_row(menu, menu->selected, &row)) library_album_title(row.name, shown, sizeof(shown));
	set_label(flow_caption, menu->count ? shown : "No albums");
	set_label(flow_artist, row.artist);
	lv_obj_invalidate(flow_image);
}

static void menu_render(void) {
	ipod_menu_t *menu = current_menu();
	lv_obj_set_hidden(now_content, menu->page != IPOD_NOW);
	lv_obj_set_hidden(browse_content, menu->page == IPOD_NOW || menu->page == IPOD_FLOW);
	lv_obj_set_hidden(flow_content, menu->page != IPOD_FLOW);
	set_label(lcd_heading, menu->heading);
	if (menu->page == IPOD_NOW) {
		lv_timer_pause(flow_timer);
		update_display(NULL);
		return;
	}
	if (menu->page == IPOD_FLOW) {
		if (!flow_pixels) {
			flow_pixels = malloc(FLOW_W * FLOW_H * sizeof(*flow_pixels));
			if (!flow_pixels) {
				menu_back();
				gui_notify_popup("Not enough memory for Cover Flow");
				return;
			}
			flow_picture = (lv_image_dsc_t){
				.header = {.magic=LV_IMAGE_HEADER_MAGIC, .cf=LV_COLOR_FORMAT_RGB565,
						   .w=FLOW_W, .h=FLOW_H, .stride=FLOW_W*2},
				.data_size=FLOW_W*FLOW_H*2, .data=(const uint8_t *)flow_pixels
			};
			lv_image_set_src(flow_image, &flow_picture);
		}
		flow_dirty = true;
		flow_tick(NULL);
		lv_timer_resume(flow_timer);
		return;
	}
	lv_timer_pause(flow_timer);
	if (menu->selected < menu->top) menu->top = menu->selected;
	if (menu->selected >= menu->top + MENU_ROWS) menu->top = menu->selected - MENU_ROWS + 1;
	for (int i = 0; i < MENU_ROWS; i++) {
		ipod_row_t row;
		int index = menu->top + i;
		bool exists = menu_row(menu, index, &row);
		lv_obj_set_hidden(menu_rows[i], !exists && (i > 0 || menu->count > 0));
		bool selected = exists && index == menu->selected;
		lv_obj_set_style_bg_color(menu_rows[i], lv_color_hex(selected ? 0x2489d3 : pal.bg), 0);
		lv_obj_set_style_bg_grad_color(menu_rows[i], lv_color_hex(selected ? 0x1365b4 : pal.bg), 0);
		lv_obj_set_style_text_color(menu_labels[i], selected ? lv_color_white() : lv_color_hex(pal.ink), 0);
		lv_obj_set_style_image_recolor(menu_arrows[i], selected ? lv_color_white() : lv_color_hex(pal.ink), 0);
		char shown[256];
		library_album_title(row.name, shown, sizeof(shown));
		lv_label_set_text(menu_labels[i], exists ? shown : library_is_open() ? "No items" : "Insert microSD card");
	}
}

static void update_display(lv_timer_t *timer) {
	(void)timer;
	if (menus_active) {
		ipod_menu_t *menu = current_menu();
		if ((menu->page == IPOD_LIBRARY || menu->page == IPOD_FLOW) &&
			(library_index_stale(menu->index) || (!menu->index && library_is_open()))) {
			if (menu->page == IPOD_FLOW) flow_clear();
			menu_reopen(menu);
			flow_position = menu->selected;
			menu_render();
		}
	}
	device_state_t state;
	device_state_get(&state);
	if (strcmp(ipod_track, state.current_file) != 0) {
		snprintf(ipod_track, sizeof(ipod_track), "%s", state.current_file);
		player_refresh_now_playing();
	}
	const char *track = state.metadata.title;
	if (!track[0] && state.current_file[0]) {
		const char *slash = strrchr(state.current_file, '/');
		track = slash ? slash + 1 : state.current_file;
	}
	set_label(title, track[0] ? track : tr("player_no_track_loaded"));
	set_label(artist, metadata_shown_artist(&state.metadata));
	set_label(album, state.metadata.album);

	const lv_image_dsc_t *art = player_cover_image();
	uint32_t art_fp = art_fingerprint(art);
	if (art_fp != displayed_art_fp) {
		displayed_art_fp = art_fp;
		bool drawn = render_sleeve(art);
		lv_obj_set_hidden(placeholder, drawn);
		lv_obj_set_hidden(cover, !drawn);
		lv_obj_invalidate(cover);
	}

	const lv_image_dsc_t *status = state.status == AUDIO_STATUS_PLAYING ? &icon_play : &icon_pause;
	if (lv_image_get_src(status_icon) != status) {
		lv_image_set_src(status_icon, status);
	}
	const lv_image_dsc_t *mode = NULL;
	switch (playlist_get_mode()) {
	case PLAYBACK_MODE_SHUFFLE:
	case PLAYBACK_MODE_SHUFFLE_REPEAT: mode = &icon_shuffle; break;
	case PLAYBACK_MODE_REPEAT_ONE: mode = &icon_repeat_one; break;
	case PLAYBACK_MODE_REPEAT_ALL: mode = &icon_repeat_all; break;
	default: break;
	}
	if (lv_image_get_src(mode_icon) != mode) {
		lv_image_set_src(mode_icon, mode);
	}
	lv_obj_set_hidden(mode_icon, mode == NULL);

	char *end;
	long percent = strtol(state.battery_percent, &end, 10);
	int battery_w = 0;
	int battery_inner = scale(28) - 2;
	if (end != state.battery_percent && percent > 0 && percent <= 100) {
		battery_w = LV_MAX(1, battery_inner * (int)percent / 100);
	}
	lv_obj_set_width(battery_fill, battery_w);
	lv_obj_set_hidden(battery_fill, battery_w == 0);

	double total = fmax(0, state.progress_total_secs);
	double current = total > 0 ? fmin(total, fmax(0, state.progress_current_secs)) : 0;
	set_clock(elapsed, (unsigned)current, false);
	set_clock(remaining, (unsigned)ceil(total - current), true);

	char count_text[32] = "";
	int position_number, queue_count;
	int value = total > 0 ? (int)(current * 1000 / total) : 0;
	volume_shown = volume_shown && lv_tick_elaps(volume_at) < VOLUME_SHOW_MS;
	if (volume_shown) {
		snprintf(count_text, sizeof(count_text), "%s %ld%%", tr("volume"), state.volume);
		value = (int)state.volume * 10;
	} else if (player_queue_position(&position_number, &queue_count)) {
		snprintf(count_text, sizeof(count_text), tr("%d of %d"), position_number, queue_count);
	} else if (state.current_file[0] && !state.live) {
		snprintf(count_text, sizeof(count_text), tr("%d of %d"), 1, 1);
	}
	set_label(position, count_text);
	int fill = scale(BAR_W) * LV_CLAMP(0, value, 1000) / 1000;
	lv_obj_set_width(bar_fill, fill);
	lv_obj_set_hidden(bar_fill, fill == 0);
}

typedef enum { WHEEL_NONE, WHEEL_MENU, WHEEL_PREV, WHEEL_NEXT, WHEEL_PLAY_PAUSE, WHEEL_SELECT } wheel_action_t;

static bool in_ring(int x, int y) {
	int distance = x * x + y * y;
	int inner = scale(WHEEL_HUB / 2), outer = scale(WHEEL_SIZE / 2);
	return distance >= inner * inner && distance <= outer * outer;
}

static wheel_action_t wheel_action(int x, int y) {
	int inner = scale(WHEEL_HUB / 2);
	if (x * x + y * y < inner * inner) return WHEEL_SELECT;
	if (!in_ring(x, y)) return WHEEL_NONE;
	if (abs(x) > abs(y)) return x < 0 ? WHEEL_PREV : WHEEL_NEXT;
	return y < 0 ? WHEEL_MENU : WHEEL_PLAY_PAUSE;
}

static int wheel_steps(float angle) {
	float delta = angle - touch.angle;
	touch.angle = angle;
	if (delta > PI) delta -= 2 * PI;
	if (delta < -PI) delta += 2 * PI;
	touch.travel += delta;
	// One detent is a fixed arc on a real wheel; the setting scales how much of
	// the arc counts as one step, so "fast" moves the list further per turn.
	float step = WHEEL_STEP_RADIANS * (wheel_speed == 0 ? 1.6f : wheel_speed == 2 ? 0.62f : 1.0f);
	int steps = (int)(touch.travel / step);
	touch.travel -= steps * step;
	return steps;
}

static bool moved_from_start(lv_point_t point) {
	int dx = point.x - touch.start.x, dy = point.y - touch.start.y;
	int slop = scale(WHEEL_TAP_SLOP);
	return dx * dx + dy * dy >= slop * slop;
}

static void wheel_event(lv_event_t *e) {
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_PRESS_LOST) {
		touch.active = false;
		return;
	}
	lv_indev_t *indev = lv_indev_active();
	if (!indev) return;
	lv_point_t p;
	lv_indev_get_point(indev, &p);
	lv_area_t area;
	lv_obj_get_coords(wheel, &area);
	p.x -= area.x1 + lv_obj_get_width(wheel) / 2;
	p.y -= area.y1 + lv_obj_get_height(wheel) / 2;
	bool ring = in_ring(p.x, p.y);

	if (code == LV_EVENT_PRESSED) {
		touch.active = wheel_action(p.x, p.y) != WHEEL_NONE;
		touch.have_angle = ring;
		touch.moved = false;
		touch.start = p;
		touch.angle = ring ? atan2f(p.y, p.x) : 0;
		touch.travel = 0;
	} else if (touch.active && code == LV_EVENT_PRESSING) {
		if (wheel_action(touch.start.x, touch.start.y) == WHEEL_SELECT) {
			if (moved_from_start(p)) touch.moved = true;
			return;
		}
		if (!ring) {
			// Lifting off the ring and re-entering must never jump the volume.
			touch.have_angle = false;
			touch.moved = true;
			touch.travel = 0;
			return;
		}
		if (!touch.moved && !moved_from_start(p)) return;
		touch.moved = true;
		float angle = atan2f(p.y, p.x);
		int steps = touch.have_angle ? wheel_steps(angle) : 0;
		touch.angle = angle;
		touch.have_angle = true;
		if (steps) {
			if (current_menu()->page == IPOD_NOW) {
				device_state_change_volume_percent(steps);
				topbar_refresh_volume(device_state_get_volume_percent());
				volume_at = lv_tick_get();
				volume_shown = true;
				update_display(NULL);
			} else {
				menu_move(steps);
			}
		}
	} else if (touch.active && code == LV_EVENT_RELEASED) {
		touch.active = false;
		wheel_action_t action = wheel_action(p.x, p.y);
		if (touch.moved || moved_from_start(p) || action != wheel_action(touch.start.x, touch.start.y)) return;
		switch (action) {
		case WHEEL_MENU: menu_back(); return;
		case WHEEL_SELECT:
			if (current_menu()->page == IPOD_NOW) player_key_play_pause();
			else menu_select();
			break;
		case WHEEL_PREV: player_screen_prev(); break;
		case WHEEL_NEXT: player_screen_next(); break;
		case WHEEL_PLAY_PAUSE: player_key_play_pause(); break;
		default: return;
		}
		volume_shown = false;
		lv_timer_ready(display_timer);
	}
}

static void bar_bands(lv_obj_t *bar, uint32_t top, uint32_t highlight, uint32_t waist, uint32_t bottom) {
	lv_obj_t *upper = panel(bar, top);
	lv_obj_set_size(upper, lv_pct(100), scale(10));
	gradient_to(upper, LV_GRAD_DIR_VER, highlight);
	lv_obj_t *lower = panel(bar, waist);
	lv_obj_set_y(lower, scale(10));
	lv_obj_set_size(lower, lv_pct(100), scale(BAR_H) - scale(10));
	gradient_to(lower, LV_GRAD_DIR_VER, bottom);
}

static void build_lcd(void) {
	lv_obj_t *lcd = panel(screen, pal.bg);
	lv_obj_set_size(lcd, lv_pct(100), scale(LCD_H));
	lv_obj_t *header = panel(lcd, pal.header_top);
	lv_obj_set_clickable(header, true);
	lv_obj_add_event_cb(header, lcd_exit, LV_EVENT_CLICKED, NULL);
	lv_obj_set_size(header, lv_pct(100), scale(LCD_HEADER_H));
	gradient_to(header, LV_GRAD_DIR_VER, pal.header_bottom);
	lv_obj_t *rule = panel(header, pal.header_rule);
	lv_obj_set_size(rule, lv_pct(100), 1);
	lv_obj_align(rule, LV_ALIGN_BOTTOM_MID, 0, 0);

	lcd_heading = lcd_label(header, 14, 4, 350, &font_ui_20, LV_TEXT_ALIGN_LEFT);
	lv_label_set_text(lcd_heading, "iPod");
	status_icon = glyph(header, &icon_pause, 16, pal.status);
	lv_obj_align(status_icon, LV_ALIGN_TOP_RIGHT, -scale(45), scale(9));
	lv_obj_t *battery = panel(header, pal.battery_body);
	lv_obj_set_size(battery, scale(28), scale(15));
	lv_obj_align(battery, LV_ALIGN_TOP_RIGHT, -scale(14), scale(9));
	lv_obj_set_style_border_width(battery, 1, 0);
	lv_obj_set_style_border_opa(battery, LV_OPA_COVER, 0);
	lv_obj_set_style_border_color(battery, lv_color_hex(pal.battery_edge), 0);
	lv_obj_t *terminal = panel(header, pal.battery_edge);
	lv_obj_set_size(terminal, scale(3), scale(7));
	lv_obj_align(terminal, LV_ALIGN_TOP_RIGHT, -scale(11), scale(13));
	battery_fill = panel(battery, pal.battery_fill);
	lv_obj_set_pos(battery_fill, 0, 0);
	lv_obj_set_size(battery_fill, 0, scale(15) - 2);

	lv_obj_t *content = panel(lcd, pal.bg);
	now_content = content;
	lv_obj_set_size(content, scale_w, scale(LCD_H - LCD_HEADER_H));
	lv_obj_align(content, LV_ALIGN_TOP_MID, 0, scale(LCD_HEADER_H));
	mode_icon = glyph(content, NULL, 21, pal.ink);
	lv_obj_align(mode_icon, LV_ALIGN_TOP_RIGHT, -scale(18), scale(8));
	lv_obj_set_hidden(mode_icon, true);

	placeholder = panel(content, pal.placeholder);
	place(placeholder, 24, 26, SLEEVE_SIZE, SLEEVE_SIZE);
	lv_obj_center(glyph(placeholder, &icon_music_note, 50, pal.note));
	cover = lv_image_create(content);
	place(cover, 24, 26, SLEEVE_SIZE, SLEEVE_IMAGE_H);
	lv_image_set_inner_align(cover, LV_IMAGE_ALIGN_STRETCH);
	lv_image_set_src(cover, &sleeve_image);
	lv_obj_set_hidden(cover, true);

	title = lcd_label(content, 224, 66, 236, &font_ui_24, LV_TEXT_ALIGN_LEFT);
	artist = lcd_label(content, 224, 101, 236, &font_ui_20, LV_TEXT_ALIGN_LEFT);
	album = lcd_label(content, 224, 128, 236, &font_ui_20, LV_TEXT_ALIGN_LEFT);
	position = lcd_label(content, 224, 179, 236, &font_ui_20, LV_TEXT_ALIGN_LEFT);

	lv_obj_t *track = panel(content, pal.track);
	place(track, 88, 274, BAR_W, BAR_H);
	bar_bands(track, pal.bar_top, pal.bar_hi, pal.bar_waist, pal.bar_bottom);
	bar_fill = panel(track, 0x75b3e9);
	lv_obj_set_size(bar_fill, 0, lv_pct(100));
	bar_bands(bar_fill, 0x9bc1f0, 0x5087ce, 0x3d95d3, 0x62d4f6);
	lv_obj_set_hidden(bar_fill, true);
	elapsed = lcd_label(content, 13, 274, 70, &font_ui_18, LV_TEXT_ALIGN_LEFT);
	remaining = lcd_label(content, 395, 274, 70, &font_ui_18, LV_TEXT_ALIGN_RIGHT);

	browse_content = panel(lcd, pal.bg);
	place(browse_content, 0, LCD_HEADER_H, DESIGN_W, LCD_H - LCD_HEADER_H);
	for (int i = 0; i < MENU_ROWS; i++) {
		menu_rows[i] = panel(browse_content, pal.bg);
		place(menu_rows[i], 0, i * MENU_ROW_H, DESIGN_W, MENU_ROW_H);
		gradient_to(menu_rows[i], LV_GRAD_DIR_VER, pal.bg);
		menu_labels[i] = lcd_label(menu_rows[i], 16, 12, 422, &font_ui_24, LV_TEXT_ALIGN_LEFT);
		menu_arrows[i] = glyph(menu_rows[i], &icon_chevron_right, 18, pal.ink);
		lv_obj_align(menu_arrows[i], LV_ALIGN_RIGHT_MID, -scale(14), 0);
	}
	flow_content = panel(lcd, pal.bg);
	place(flow_content, 0, LCD_HEADER_H, DESIGN_W, LCD_H - LCD_HEADER_H);
	flow_image = lv_image_create(flow_content);
	place(flow_image, 0, 0, FLOW_W, FLOW_H);
	lv_image_set_inner_align(flow_image, LV_IMAGE_ALIGN_STRETCH);
	flow_caption = lcd_label(flow_content, 18, 256, 444, &font_ui_20, LV_TEXT_ALIGN_CENTER);
	flow_artist = lcd_label(flow_content, 18, 284, 444, &font_ui_18, LV_TEXT_ALIGN_CENTER);
	lv_obj_set_hidden(flow_content, true);

	// The LCD is a display and an exit target. Navigation belongs to the wheel.
	lv_obj_t *exit_target = panel(lcd, pal.bg);
	lv_obj_set_size(exit_target, lv_pct(100), lv_pct(100));
	lv_obj_set_style_bg_opa(exit_target, LV_OPA_TRANSP, 0);
	lv_obj_set_clickable(exit_target, true);
	lv_obj_add_event_cb(exit_target, lcd_exit, LV_EVENT_CLICKED, NULL);
}

static void build_wheel(void) {
	wheel = panel(screen, 0x242424);
	lv_obj_set_size(wheel, scale(WHEEL_SIZE), scale(WHEEL_SIZE));
	// Keep the click wheel entirely below the LCD area on every supported size.
	lv_obj_align(wheel, LV_ALIGN_TOP_MID, 0, scale(LCD_H + 24));
	lv_obj_set_style_radius(wheel, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_clickable(wheel, true);
	lv_obj_set_press_lock(wheel, true);
	lv_obj_add_event_cb(wheel, wheel_event, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(wheel, wheel_event, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(wheel, wheel_event, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(wheel, wheel_event, LV_EVENT_PRESS_LOST, NULL);

	lv_obj_t *hub = panel(wheel, 0x111111);
	lv_obj_set_size(hub, scale(WHEEL_HUB), scale(WHEEL_HUB));
	lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, 0);
	lv_obj_center(hub);
	lv_obj_t *menu = lv_label_create(wheel);
	lv_label_set_text(menu, "MENU");
	lv_obj_set_style_text_color(menu, lv_color_hex(WHEEL_INK), 0);
	lv_obj_set_style_text_font(menu, &font_ui_20, 0);
	lv_obj_set_style_text_letter_space(menu, 1, 0);
	lv_obj_align(menu, LV_ALIGN_TOP_MID, 0, scale(13));

	lv_obj_t *prev = panel(wheel, 0);
	lv_obj_t *next = panel(wheel, 0);
	lv_obj_set_style_bg_opa(prev, LV_OPA_TRANSP, 0);
	lv_obj_set_style_bg_opa(next, LV_OPA_TRANSP, 0);
	lv_obj_set_size(prev, scale(29), scale(16));
	lv_obj_set_size(next, scale(29), scale(16));
	lv_obj_align(prev, LV_ALIGN_LEFT_MID, scale(18), 0);
	lv_obj_align(next, LV_ALIGN_RIGHT_MID, -scale(18), 0);
	lv_obj_add_event_cb(prev, skip_glyph_cb, LV_EVENT_DRAW_MAIN, prev);
	lv_obj_add_event_cb(next, skip_glyph_cb, LV_EVENT_DRAW_MAIN, NULL);
	lv_obj_t *play = glyph(wheel, &icon_play, 21, WHEEL_INK);
	lv_obj_t *pause = glyph(wheel, &icon_pause, 21, WHEEL_INK);
	lv_obj_align(play, LV_ALIGN_BOTTOM_MID, -scale(11), -scale(19));
	lv_obj_align(pause, LV_ALIGN_BOTTOM_MID, scale(11), -scale(19));
}

// A theme choice changed: repaint the whole page with the new palette. The
// screen belongs to the shell; only its children are rebuilt, and the page goes
// back into the Settings list so the choice can be changed again without
// leaving the addon.
static void rebuild_for_theme(void) {
	menus_close();
	displayed_art_fp = 0;
	palette_load();
	lv_obj_clean(screen);
	build_lcd();
	build_wheel();
	ipod_page_enter();
	topbar_set_hidden(true);
	menu_open(IPOD_SETTINGS, "Settings", 0, 0, NULL);
	menu_render();
	update_display(NULL);
}

static void rebuild_post(void *user) {
	(void)user;
	rebuild_for_theme();
}

static void loaded(lv_event_t *e) {
	(void)e;
	ipod_page_enter();
	topbar_set_hidden(true);
	update_display(NULL);
	if (display_timer) lv_timer_resume(display_timer);
}

static void unloaded(lv_event_t *e) {
	(void)e;
	touch.active = false;
	volume_shown = false;
	if (display_timer) lv_timer_pause(display_timer);
	menus_close();
	ipod_page_release_art();
	if (screen) back_btn_hide_on_screen(screen, false);
}

void ipod_page_enter(void) {
	menus_close();
	menus_active = true;
	menus[0].page = IPOD_MAIN;
	menus[0].count = 4;
	snprintf(menus[0].heading, sizeof(menus[0].heading), "iPod");
	menu_render();
	player_sheet_close(false);
	if (screen) back_btn_hide_on_screen(screen, true);
}

lv_obj_t *ipod_page_build(const sonix_addon_host_t *host) {
	if (screen) {
		return screen;
	}
	// Map the 480-wide design onto the whole panel. Rage-os kept the aspect
	// ratio (min(width, height*480/800)) and left a strip on the right on a
	// 320x480 screen; this fork's panel is 2:3 against the design's 3:5, and the
	// content only reaches ~674 of the 800 design rows, so scaling by width
	// fills the screen and still fits vertically.
	scale_w = (int)host->cfg->screen_width;
	settings_load(host->dir);
	palette_load();
	screen = lv_obj_create(NULL);
	lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(screen, false);
	build_lcd();
	build_wheel();
	flow_timer = lv_timer_create(flow_tick, 33, NULL);
	power_pause_in_standby(flow_timer);
	lv_timer_pause(flow_timer);
	display_timer = lv_timer_create(update_display, DISPLAY_POLL_MS, NULL);
	power_pause_in_standby(display_timer);
	lv_timer_pause(display_timer);
	lv_obj_add_event_cb(screen, loaded, LV_EVENT_SCREEN_LOADED, NULL);
	lv_obj_add_event_cb(screen, unloaded, LV_EVENT_SCREEN_UNLOADED, NULL);
	return screen;
}

bool ipod_page_stop(void) {
	menus_close();
	ipod_page_release_art();
	free(flow_pixels);
	flow_pixels = NULL;
	if (flow_timer) {
		power_forget_timer(flow_timer);
		lv_timer_delete(flow_timer);
		flow_timer = NULL;
	}
	if (display_timer) {
		power_forget_timer(display_timer);
		lv_timer_delete(display_timer);
		display_timer = NULL;
	}
	// Every pointer into the screen the shell is about to delete, forgotten:
	// init() must work again on a fresh library.
	displayed_art_fp = 0;
	screen = wheel = cover = placeholder = status_icon = mode_icon = battery_fill = NULL;
	position = title = artist = album = elapsed = remaining = bar_fill = NULL;
	lcd_heading = now_content = browse_content = flow_content = flow_image = NULL;
	flow_caption = flow_artist = NULL;
	for (int i = 0; i < MENU_ROWS; i++) {
		menu_rows[i] = menu_labels[i] = menu_arrows[i] = NULL;
	}
	menus_active = false;
	return true;
}
