// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35
// (settingsrow_heading) plus addon-local strings for keys newer than this player.
#include "src/gui/ebook/books_extra.h"

#include <string.h>

#include "src/gui/fonts/fonts.h"
#include "src/gui/shell/theme.h"
#include "src/system/core/lang.h"

// Source: lilblock1/Sonix-Books, codex/common-book-formats, 3b450a4a35
// (sonix-player/src/gui/shell/settingsrow.c settingsrow_heading), copied into
// the addon because the current player's settingsrow no longer exports it.

lv_obj_t *settingsrow_heading(lv_obj_t *parent, const char *title) {
	lv_obj_t *heading = lv_label_create(parent);
	lv_label_set_text(heading, tr(title));
	lv_label_set_long_mode(heading, LV_LABEL_LONG_WRAP);
	lv_obj_set_width(heading, lv_pct(100));
	lv_obj_add_style(heading, &theme_style_text_dim, 0);
	lv_obj_set_style_text_font(heading, &font_ui_20, 0);
	lv_obj_set_style_pad_top(heading, SC(14), 0);
	lv_obj_set_style_pad_hor(heading, SC(6), 0);
	return heading;
}

// Two strings the branch added to the player language files after the player
// in this repository was cut; keep the addon usable in English and Russian.
const char *books_text(const char *key) {
	const char *lang = lang_current();
	bool ru = lang && strstr(lang, "ussian") != NULL;
	if (!strcmp(key, "books_card_unavailable")) {
		return ru ? "Карта отсутствует или занята USB-подключением."
			: "The card is missing or in use over USB.";
	}
	if (!strcmp(key, "books_reader_controls")) {
		return ru ? "Во время чтения: краткое Previous/Next листает страницы. Краткое Play/Pause открывает или закрывает меню чтения."
			: "While reading: short-press Previous/Next to turn pages. Short-press Play/Pause to open or close the reading menu.";
	}
	return key;
}
