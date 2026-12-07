#ifndef CLACK_MEDIA_EMOTE_INTERNAL_H
#define CLACK_MEDIA_EMOTE_INTERNAL_H

// Internal to media/: shared by emote_decode.c (decoding) and
// emote_encode.c (turning a picked image into an uploadable emote).

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "media/decode.h"

// Decoded frames, each scaled into a cell_w x cell_h RGBA cell (aspect kept,
// centered, transparent margins), cells packed one after another.
typedef struct {
    uint8_t *cells;  // Owned (bigbuf): MEDIA_EMOTE_MAX_FRAMES cells, zeroed.
    uint32_t cell_w;
    uint32_t cell_h;
    uint32_t count;
    uint16_t delays_ms[MEDIA_EMOTE_MAX_FRAMES];
} EmoteCells;

void emote_cells_free(EmoteCells *cells);

// Decodes an image the user picked (still or animated, any size up to
// EMOTE_MAX_SOURCE_SIDE and FfSource's pixel cap) into cells that fit within
// max_side x max_side, never upscaled. More than MEDIA_EMOTE_MAX_FRAMES
// frames are evenly thinned out, their delays merged, so the animation keeps
// its length. On failure `out_reject` says why.
ErrCode emote_decode_source(ByteSlice data, uint32_t max_side, EmoteCells *out_cells, EmoteReject *out_reject);

// Halves the frame count (keeps every other frame, merging delays).
void emote_cells_halve(EmoteCells *cells);

#endif
