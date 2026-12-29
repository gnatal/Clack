#include "media/captions.h"

#include <stdlib.h>
#include <string.h>

#include "core/endian.h"
#include "core/unicode.h"
#include "platform/plat_proc.h"

#define CAPTIONS_TIMEOUT_MS   20000u
#define CAPTIONS_WAV_HDR      44u
#define CAPTIONS_OUTPUT_BYTES 2048u

void captions_init(CaptionBuffer *buf) {
    if (buf == NULL) {
        return;
    }
    memset(buf, 0, sizeof(*buf));
}

void captions_clear(CaptionBuffer *buf) {
    if (buf == NULL) {
        return;
    }
    bool en = buf->enabled;
    memset(buf, 0, sizeof(*buf));
    buf->enabled = en;
}

static void copy_clean(StrSlice src, char *dst, size_t cap) {
    if (cap == 0) {
        return;
    }
    if (src.ptr == NULL || src.len == 0 || !utf8_is_valid(src.ptr, src.len)) {
        dst[0] = '\0';
        return;
    }
    size_t w = 0;
    for (size_t i = 0; i < src.len && w + 1u < cap; i++) {
        unsigned char c = (unsigned char)src.ptr[i];
        if (c >= 0x20u && c != 0x7Fu) {
            dst[w++] = (char)c;
        }
    }
    dst[w] = '\0';
    while (w > 0 && !utf8_is_valid(dst, w)) {
        dst[--w] = '\0';
    }
}

ErrCode captions_push(CaptionBuffer *buf, StrSlice speaker, StrSlice text, int64_t now_ms) {
    if (buf == NULL || text.ptr == NULL || text.len == 0) {
        return ERR_INVALID_ARG;
    }
    if (!utf8_is_valid(text.ptr, text.len)) {
        return ERR_INVALID_UTF8;
    }
    if (buf->count >= CAPTIONS_MAX_LINES) {
        memmove(&buf->lines[0], &buf->lines[1], sizeof(CaptionLine) * (CAPTIONS_MAX_LINES - 1u));
        buf->count = CAPTIONS_MAX_LINES - 1u;
    }
    CaptionLine *dst = &buf->lines[buf->count++];
    memset(dst, 0, sizeof(*dst));
    copy_clean(speaker, dst->speaker, sizeof(dst->speaker));
    copy_clean(text, dst->text, sizeof(dst->text));
    dst->created_ms = now_ms;
    dst->is_used = true;
    return ERR_OK;
}

bool captions_prune(CaptionBuffer *buf, int64_t now_ms) {
    if (buf == NULL || buf->count == 0) {
        return false;
    }
    uint32_t write_idx = 0;
    for (uint32_t i = 0; i < buf->count; i++) {
        if (buf->lines[i].is_used && now_ms - buf->lines[i].created_ms < CAPTIONS_EXPIRE_MS) {
            if (write_idx != i) {
                buf->lines[write_idx] = buf->lines[i];
            }
            write_idx++;
        }
    }
    for (uint32_t i = write_idx; i < buf->count; i++) {
        memset(&buf->lines[i], 0, sizeof(buf->lines[i]));
    }
    bool is_changed = write_idx != buf->count;
    buf->count = write_idx;
    return is_changed;
}

static bool captions_path_is_safe(const char *path) {
    if (path == NULL || path[0] == '\0' || path[0] == '-') {
        return false;
    }
    size_t len = strlen(path);
    return len < CAPTIONS_PATH_BYTES && utf8_is_valid(path, len) && !str_has_control_chars(str_make(path, len), false);
}

static uint8_t *captions_build_wav(const int16_t *pcm, size_t sample_count, size_t *out_len) {
    static const uint8_t HEADER[CAPTIONS_WAV_HDR] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0,   0,   0,   0,   0, 0, 0, 0, 2,   0,   16,  0,   'd', 'a', 't', 'a', 0,  0, 0, 0};
    size_t data_bytes = sample_count * sizeof(int16_t);
    uint8_t *wav = malloc(CAPTIONS_WAV_HDR + data_bytes);
    if (wav == NULL) {
        return NULL;
    }
    memcpy(wav, HEADER, sizeof(HEADER));
    clack_write_u32_le(&wav[4], (uint32_t)(CAPTIONS_WAV_HDR - 8u + data_bytes));
    clack_write_u32_le(&wav[24], CAPTIONS_SAMPLE_RATE);
    clack_write_u32_le(&wav[28], CAPTIONS_SAMPLE_RATE * 2u);
    clack_write_u32_le(&wav[40], (uint32_t)data_bytes);
    for (size_t i = 0; i < sample_count; i++) {
        uint16_t sample = (uint16_t)pcm[i];
        wav[CAPTIONS_WAV_HDR + i * 2u] = (uint8_t)(sample & 0xFFu);
        wav[CAPTIONS_WAV_HDR + i * 2u + 1u] = (uint8_t)(sample >> 8u);
    }
    *out_len = CAPTIONS_WAV_HDR + data_bytes;
    return wav;
}

static StrSlice captions_trim(StrSlice text) {
    while (text.len > 0 && (unsigned char)text.ptr[0] <= ' ') {
        text = str_make(text.ptr + 1, text.len - 1u);
    }
    while (text.len > 0 && (unsigned char)text.ptr[text.len - 1u] <= ' ') {
        text.len--;
    }
    return text;
}

static bool captions_is_sound_note(StrSlice text) {
    if (text.len < 2u) {
        return true;
    }
    char first = text.ptr[0];
    char last = text.ptr[text.len - 1u];
    return (first == '[' && last == ']') || (first == '(' && last == ')') || (first == '*' && last == '*');
}

ErrCode captions_transcribe_pcm_s16(const CaptionTranscriber *transcriber, const int16_t *pcm, size_t sample_count,
                                    char *out_text, size_t out_cap) {
    if (transcriber == NULL || !captions_path_is_safe(transcriber->whisper_bin) ||
        !captions_path_is_safe(transcriber->model_path) || pcm == NULL || sample_count == 0 ||
        sample_count > CAPTIONS_MAX_PCM_SAMPLES || out_text == NULL || out_cap < 2u) {
        return ERR_INVALID_ARG;
    }
    out_text[0] = '\0';
    size_t wav_len = 0;
    uint8_t *wav = captions_build_wav(pcm, sample_count, &wav_len);
    if (wav == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    const char *argv[] = {transcriber->whisper_bin, "-m", transcriber->model_path, "-l", "auto", "-nt", "-np",
                          "-of", "captions", "-f", "-", NULL};
    char raw[CAPTIONS_OUTPUT_BYTES];
    size_t raw_len = 0;
    PlatFilterRun run = {
        .input = bytes_make(wav, wav_len),
        .out = raw,
        .out_cap = sizeof(raw),
        .timeout_ms = CAPTIONS_TIMEOUT_MS,
        .should_cancel = transcriber->should_cancel,
    };
    ErrCode err = plat_run_filter(argv, &run, &raw_len);
    free(wav);
    if (err != ERR_OK) {
        return err;
    }
    StrSlice text = captions_trim(str_make(raw, raw_len));
    if (!captions_is_sound_note(text)) {
        copy_clean(text, out_text, out_cap);
    }
    return ERR_OK;
}
