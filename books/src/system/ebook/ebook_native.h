// Source: lilblock1/Sonix-Books, branch codex/common-book-formats, commit 3b450a4a35;
// adapted for the books addon in this repository (addon paths/store, helper binary).
#ifndef EBOOK_NATIVE_H
#define EBOOK_NATIVE_H
#include "ebook.h"
#include "epub_internal.h"
#include "booktool_protocol.h"

typedef struct {
	unsigned pages, flags;
	char title[256], author[128];
	char *text;
	unsigned char *png;
	uint32_t text_size, png_size;
} ebook_native_result_t;
bool ebook_native_call(const char *path, const char *operation, uint32_t page,
	epub_arena_t *arena, ebook_native_result_t *out);
void ebook_native_error(const char *message);
void ebook_native_set_dir(const char *dir);
bool ebook_text_open(ebook_t *book);
bool ebook_text_chapter(ebook_t *book, uint32_t chapter);

#endif
