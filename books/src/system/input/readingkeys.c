// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// reduced to the books addon UI-side state and settings store.
#include "src/system/input/readingkeys.h"

#include <stdatomic.h>

#include "src/system/ebook/bookstore.h"

// Source: lilblock1/Sonix-Books, codex/common-book-formats, 3b450a4a35
// (sonix-player/src/system/input/readingkeys.c); UI-side state only, kept
// with the books addon settings.

#define FLAG_ACTIVE 1u
#define FLAGS_MASK 255u
#define EPOCH_STEP 256u

static _Atomic uint32_t context;

static readingkeys_mode_t valid_mode(long mode) {
	return mode >= 0 && mode < READINGKEYS_VOLUME_MODE_COUNT ? (readingkeys_mode_t)mode : READINGKEYS_VOLUME_NORMAL;
}

readingkeys_mode_t readingkeys_mode(void) {
	return valid_mode(config_store_get_int(config_ebook_store(), "ebook", "volume_pages", READINGKEYS_VOLUME_NORMAL));
}

static void publish(uint32_t flags) {
	uint32_t epoch = (atomic_load(&context) & ~FLAGS_MASK) + EPOCH_STEP;
	if (!epoch) epoch = EPOCH_STEP;
	atomic_store(&context, epoch | flags);
}

void readingkeys_enter(readingkeys_mode_t mode) { publish(FLAG_ACTIVE | ((uint32_t)valid_mode(mode) << 1)); }
void readingkeys_leave(void) { publish(0); }
bool readingkeys_active(void) { return (atomic_load(&context) & FLAG_ACTIVE) != 0; }
uint32_t readingkeys_epoch(void) { return atomic_load(&context) & ~FLAGS_MASK; }

void readingkeys_set_mode(readingkeys_mode_t mode) {
	mode = valid_mode(mode);
	config_store_set_int(config_ebook_store(), "ebook", "volume_pages", mode);
	config_store_save(config_ebook_store());
	if (readingkeys_active()) readingkeys_enter(mode);
}
