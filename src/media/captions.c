#include "media/captions.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "core/endian.h"
#include "core/unicode.h"
#include "platform/plat_fs.h"
#include "platform/plat_proc.h"

static int64_t captions_now_ms(void) {
    struct timespec ts = {0};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static void captions_sleep_ms(int ms) {
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    struct timespec req = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    nanosleep(&req, NULL);
#endif
}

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
    // Ensure we didn't split a multibyte UTF-8 sequence on truncation.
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

void captions_prune(CaptionBuffer *buf, int64_t now_ms) {
    if (buf == NULL || buf->count == 0) {
        return;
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
    buf->count = write_idx;
}

// ===========================================================================
// Part 20: Local whisper-cli subprocess runner (no shell, strictly on-device)
// ===========================================================================

static bool captions_path_is_safe(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return false;
    }
    size_t len = strlen(path);
    return len < 512u && utf8_is_valid(path, len) && !str_has_control_chars(str_make(path, len), false);
}

ErrCode captions_transcribe_wav_file(const char *whisper_bin, const char *model_path, const char *wav_path,
                                     char *out_text, size_t out_cap) {
    if (!captions_path_is_safe(whisper_bin) || !captions_path_is_safe(model_path) ||
        !captions_path_is_safe(wav_path) || out_text == NULL || out_cap < 2u) {
        return ERR_INVALID_ARG;
    }
    out_text[0] = '\0';
    const char *tmp = getenv("TMPDIR");
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = getenv("TEMP");
    }
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = "/tmp";
    }
    char out_prefix[512];
    char out_txt[520];
    int64_t stamp = captions_now_ms();
    int n = snprintf(out_prefix, sizeof(out_prefix), "%s/clack-whisper-%lld", tmp, (long long)stamp);
    if (n <= 0 || (size_t)n >= sizeof(out_prefix)) {
        return ERR_INVALID_ARG;
    }
    snprintf(out_txt, sizeof(out_txt), "%s.txt", out_prefix);

    const char *argv[] = {
        whisper_bin, "-m", model_path, "-f", wav_path, "-nt", "-otxt", "-of", out_prefix, NULL
    };
    PlatChild child = {0};
    ErrCode err = plat_spawn(argv, &child);
    if (err != ERR_OK) {
        return err;
    }
    // Bounded wait up to 15 seconds for on-device transcription.
    bool done = false;
    for (int i = 0; i < 300; i++) {
        if (plat_child_reap(&child)) {
            done = true;
            break;
        }
        captions_sleep_ms(50);
    }
    if (!done) {
        (void)plat_child_reap(&child);
        (void)plat_unlink(out_txt);
        return ERR_TIMEOUT;
    }
    FILE *f = fopen(out_txt, "rb");
    if (f == NULL) {
        return ERR_IO;
    }
    char raw[CAPTIONS_LINE_BYTES * 2u];
    size_t got = fread(raw, 1, sizeof(raw) - 1u, f);
    fclose(f);
    (void)plat_unlink(out_txt);
    raw[got] = '\0';
    while (got > 0 && (raw[got - 1u] == '\n' || raw[got - 1u] == '\r' || raw[got - 1u] == ' ')) {
        raw[--got] = '\0';
    }
    size_t start = 0;
    while (start < got && (raw[start] == ' ' || raw[start] == '\t' || raw[start] == '\n' || raw[start] == '\r')) {
        start++;
    }
    copy_clean(str_make(raw + start, got - start), out_text, out_cap);
    return ERR_OK;
}

ErrCode captions_transcribe_pcm_s16(const char *whisper_bin, const char *model_path, const int16_t *pcm,
                                    size_t sample_count, uint32_t sample_rate, char *out_text, size_t out_cap) {
    if (pcm == NULL || sample_count == 0 || sample_count > CAPTIONS_MAX_PCM_SAMPLES ||
        sample_rate < 8000u || sample_rate > 48000u) {
        return ERR_INVALID_ARG;
    }
    const char *tmp = getenv("TMPDIR");
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = getenv("TEMP");
    }
    if (tmp == NULL || tmp[0] == '\0') {
        tmp = "/tmp";
    }
    char wav_path[512];
    int n = snprintf(wav_path, sizeof(wav_path), "%s/clack-pcm-%lld.wav", tmp, (long long)captions_now_ms());
    if (n <= 0 || (size_t)n >= sizeof(wav_path)) {
        return ERR_INVALID_ARG;
    }
    FILE *f = fopen(wav_path, "wb");
    if (f == NULL) {
        return ERR_IO;
    }
    uint32_t data_bytes = (uint32_t)(sample_count * 2u);
    uint32_t riff_size = 36u + data_bytes;
    uint32_t byte_rate = sample_rate * 2u;
    uint8_t hdr[44] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 16, 0,
        'd', 'a', 't', 'a', 0, 0, 0, 0
    };
    clack_write_u32_le(&hdr[4], riff_size);
    clack_write_u32_le(&hdr[24], sample_rate);
    clack_write_u32_le(&hdr[28], byte_rate);
    clack_write_u32_le(&hdr[40], data_bytes);
    bool ok = fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
              fwrite(pcm, 2, sample_count, f) == sample_count;
    fclose(f);
    if (!ok) {
        (void)plat_unlink(wav_path);
        return ERR_IO;
    }
    ErrCode err = captions_transcribe_wav_file(whisper_bin, model_path, wav_path, out_text, out_cap);
    (void)plat_unlink(wav_path);
    return err;
}
