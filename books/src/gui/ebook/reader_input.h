// Source: gravity/platform/touch.c evdev pattern + lilblock1/Sonix-Books readingkeys.c;
// adapted for the books addon hardware key capture.
#ifndef BOOKS_READER_INPUT_H
#define BOOKS_READER_INPUT_H

#include <stdbool.h>

// Grabs the five side buttons while a book is open (evdev gpio-keys, the same
// mechanism gravity/platform/touch.c uses) and turns them into reader keys.
void reader_input_grab(bool on);
void reader_input_release(void);

#endif /* BOOKS_READER_INPUT_H */
