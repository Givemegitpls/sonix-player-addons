// Source: original for the youtubemusic addon (no upstream counterpart).
#ifndef YTMI18N_H
#define YTMI18N_H

// Translation helper for the addon's own strings.
//
// The player's language files live on the read-only rootfs and predate this
// addon, so keys added by the YouTube Music fork (ytm_*) would come back as raw
// identifiers from tr(). This asks the player's tr() first and falls back to an
// English table for every key the addon uses; existing player translations
// still win where they exist.
const char *ytm_tr(const char *key);

#endif /* YTMI18N_H */
