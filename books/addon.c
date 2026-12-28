// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// addon wrapper written for this repository.
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "src/addon/addon.h"
#include "src/gui/ebook/ebookcovers.h"
#include "src/gui/ebook/ebookmarkspage.h"
#include "src/gui/ebook/ebookpage.h"
#include "src/gui/ebook/ebookreader.h"
#include "src/gui/ebook/ebooksettings.h"
#include "src/system/ebook/bookstore.h"
#include "src/system/ebook/ebook.h"
#include "src/system/ebook/ebook_native.h"

// Books: the ebook reader addon.
//
// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit
// 3b450a4a35. The reader pages and ebook library/native layers are taken from
// that branch, adapted to the addon interface: settings live in this addon's
// folder, screens are registered with the shell, and the native reader helper
// is shipped under assets/bin.
//
// The tile icon is a byte-for-byte copy of the player's old reader icon,
// sonix-player/assets/icons/ebook.png.

static lv_obj_t *books_screen;

static bool ensure_dir(const char *path) {
	if (mkdir(path, 0755) == 0 || access(path, F_OK) == 0) return true;
	return false;
}

static lv_obj_t *books_init(const sonix_addon_host_t *host) {
	if (!host || !host->dir || !host->cfg) return NULL;
	books_set_addon_dir(host->dir);
	char path[800];
	snprintf(path, sizeof(path), "%s/state.ini", host->dir);
	config_store_init(config_ebook_store(), path);

	char cache[800];
	snprintf(cache, sizeof(cache), "%s/cache", host->dir);
	ensure_dir(cache);
	snprintf(cache, sizeof(cache), "%s/cache/mobi", host->dir);
	ensure_dir(cache);
	snprintf(cache, sizeof(cache), "%s/cache/ebook-meta", host->dir);
	ensure_dir(cache);
	ebook_native_set_dir(host->dir);

	ebookreader_init(host->cfg);
	ebookmarkspage_init(host->cfg);
	ebooksettings_init(host->cfg);
	ebookpage_init(host->cfg);
	books_screen = ebookpage_screen;

	sonix_addon_own_screen(host->id, ebookreader_screen);
	sonix_addon_own_screen(host->id, ebookmarkspage_screen);
	sonix_addon_own_screen(host->id, ebookmarkbookpage_screen);
	sonix_addon_own_screen(host->id, ebooksettings_screen);
	sonix_addon_own_screen(host->id, ebookpage_screen);
	return books_screen;
}

static bool books_stop(void) {
	ebookreader_stop();
	ebookpage_stop();
	ebooksettings_stop();
	ebookcovers_shutdown();
	books_screen = NULL;
	return true;
}

static const sonix_addon_t books = {
	.api = SONIX_ADDON_API,
	.title = "Books",
	.init = books_init,
};

const sonix_addon_t *sonix_addon_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &books : NULL;
}

static const sonix_addon_stop_t books_stop_table = {
	.api = SONIX_ADDON_API,
	.stop = books_stop,
};

const sonix_addon_stop_t *sonix_addon_stop_entry(uint32_t api) {
	return api == SONIX_ADDON_API ? &books_stop_table : NULL;
}
