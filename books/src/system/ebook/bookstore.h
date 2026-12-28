// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// bookstore API adapted for the books addon (state.ini under the addon folder).
#ifndef BOOKSTORE_H
#define BOOKSTORE_H

#include <stdbool.h>
#include <stddef.h>

// The book addon's own settings, bookmarks, reading positions and history.
//
// This is the small slice of the player's config_store interface the reader
// sources use, kept in one file under <card>/Addons/books/ instead of the
// player's device_config.ini. See docs/ADDONS.md, "Where an addon keeps its
// settings".

// The player executable also exports a config_store_* API; a shared library's
// calls would resolve to those instead of this addon's own store. Prefix the
// symbols so the reader really keeps its state in Addons/books/state.ini.
#define config_ebook_store books_config_ebook_store
#define config_store_init books_config_store_init
#define config_store_path books_config_store_path
#define config_store_get books_config_store_get
#define config_store_get_int books_config_store_get_int
#define config_store_set books_config_store_set
#define config_store_set_int books_config_store_set_int
#define config_store_save books_config_store_save
#define config_store_apply books_config_store_apply

typedef struct config_store config_store_t;

config_store_t *config_ebook_store(void);

extern void books_set_addon_dir(const char *dir);
extern const char *books_addon_dir(void);

bool config_store_init(config_store_t *store, const char *path);
const char *config_store_path(const config_store_t *store);

const char *config_store_get(config_store_t *store, const char *section, const char *key, const char *fallback);
long config_store_get_int(config_store_t *store, const char *section, const char *key, long fallback);
void config_store_set(config_store_t *store, const char *section, const char *key, const char *value);
void config_store_set_int(config_store_t *store, const char *section, const char *key, long value);
bool config_store_save(config_store_t *store);

// Apply a bounded group of changes and save once. NULL or an empty value
// removes the key. Failure leaves the in-memory store unchanged.
typedef struct { const char *key; const char *value; } config_change_t;
typedef enum {
	CONFIG_APPLY_OK, CONFIG_APPLY_INVALID, CONFIG_APPLY_FULL,
	CONFIG_APPLY_MEMORY, CONFIG_APPLY_IO
} config_apply_result_t;
config_apply_result_t config_store_apply(config_store_t *store, const char *section,
	const config_change_t *changes, unsigned count);

#endif /* BOOKSTORE_H */
