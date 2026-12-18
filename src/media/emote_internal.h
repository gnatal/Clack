#ifndef CLACK_MEDIA_EMOTE_INTERNAL_H
#define CLACK_MEDIA_EMOTE_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "media/decode.h"

typedef struct {
    uint8_t *cells;
    uint32_t cell_w;
    uint32_t cell_h;
    uint32_t count;
    uint16_t delays_ms[MEDIA_EMOTE_MAX_FRAMES];
} EmoteCells;

void emote_cells_free(EmoteCells *cells);

ErrCode emote_decode_source(ByteSlice data, uint32_t max_side, EmoteCells *out_cells, EmoteReject *out_reject);

void emote_cells_halve(EmoteCells *cells);

#endif
