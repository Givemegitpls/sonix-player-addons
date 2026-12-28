// Source: trianayulianto/sonix-ap80, branch main, commit be54bfd15e356512c387aefed83d00f074f52f0a (identical blobs in the local upstream cache ref refs/forks/Fos4ity__sonix-ap80/ap80 at 36ab20d700d4c28e98c21066047803b8b1cad206); GPL-3.0.
// Copied into the youtube addon from youtubemusic (same Sonix addons tree, GPL-3.0) for regular YouTube audio (itag 140 fMP4/AAC and itag 251 WebM/Opus share the same remux).
// Previously adapted for the youtubemusic addon: addon ABI/lifecycle, addon-local settings/session, cache under Addons/youtubemusic/cache, paced card writes, cancellable downloads, English string fallbacks, listart covers, SC() layout, stop() hooks.
#ifndef WEBMOGG_H
#define WEBMOGG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// WebM holding Opus -> Ogg Opus.
//
// YouTube's better free audio stream (itag 251, Opus around 130-160 kbps) is
// a WebM file: an EBML header, a Segment with the track description (whose
// CodecPrivate is the OpusHead itself), a Cues index and clusters of blocks,
// one Opus packet per block. opusdec.c reads Ogg Opus through libopusfile and
// knows nothing of Matroska. So the packets are lifted out of the blocks and
// laid into Ogg pages, with the granule positions Ogg needs counted from the
// packets' own TOC bytes. No audio is touched: the decoder gets exactly the
// packets YouTube sent.
//
// Works on a buffer already in memory (a song is a few megabytes).

typedef enum {
	WEBMOGG_OK = 0,
	WEBMOGG_NOT_OPUS, // no A_OPUS track, or no OpusHead in it
	WEBMOGG_BROKEN,	  // elements that do not add up, or lacing it does not handle
	WEBMOGG_WRITE_FAILED,
} webmogg_result_t;

// Writes the Ogg stream to `out`. `packets_out`, when not NULL, receives how
// many audio packets were written.
webmogg_result_t webmogg_convert(const uint8_t *data, size_t size, FILE *out, long *packets_out);

// --- streaming -------------------------------------------------------------
//
// The same rewrite, for a file still arriving: a cluster is unwrapped as soon
// as it is complete and its packets are laid into Ogg pages at once, so the
// decoder has audio before the last byte lands. The Ogg page being filled, the
// serial and the running granule position all live in the state, so a cluster
// split across two reads is neither lost nor written twice.

typedef struct webmogg_stream webmogg_stream_t;

// NULL when the caller is out of memory. `out` must stay open until
// webmogg_stream_end().
webmogg_stream_t *webmogg_stream_begin(FILE *out);

// Appends `len` bytes and writes every cluster that has become complete.
// WEBMOGG_OK while more bytes are still wanted. Any other result is final.
webmogg_result_t webmogg_stream_feed(webmogg_stream_t *s, const uint8_t *data, size_t len);

// How many audio packets have been written so far.
long webmogg_stream_packets(const webmogg_stream_t *s);

// Flushes the last page with the end-of-stream flag and frees the state. The
// result is WEBMOGG_OK only when at least one packet was written (a stream
// that produced no audio is a failure, not a short track). Does not touch
// `out`.
webmogg_result_t webmogg_stream_end(webmogg_stream_t *s);

#endif /* WEBMOGG_H */
