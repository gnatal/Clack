#include "media/sniff.h"

#include <string.h>

static bool sniff_has(ByteSlice head, size_t offset, const char *magic, size_t len) {
    return head.len >= offset + len && memcmp(&head.ptr[offset], magic, len) == 0;
}

static bool sniff_is_image(ByteSlice h) {
    return sniff_has(h, 0, "\x89PNG\r\n\x1a\n", 8) ||
           sniff_has(h, 0, "\xFF\xD8\xFF", 3) ||  // JPEG
           sniff_has(h, 0, "GIF87a", 6) || sniff_has(h, 0, "GIF89a", 6) ||
           (sniff_has(h, 0, "RIFF", 4) && sniff_has(h, 8, "WEBP", 4));
}

// MPEG audio frame sync (MP3, and AAC in ADTS framing): 11 set bits, and a
// layer field that is not the reserved value 00.
static bool sniff_is_mpeg_audio_sync(ByteSlice h) {
    if (h.len < 2 || h.ptr[0] != 0xFF || (h.ptr[1] & 0xE0u) != 0xE0u) {
        return false;
    }
    bool is_adts = (h.ptr[1] & 0xF6u) == 0xF0u;          // AAC: layer bits 00, MPEG-4/2.
    bool has_layer = (h.ptr[1] & 0x06u) != 0x00u;         // MP1/2/3.
    return is_adts || has_layer;
}

static bool sniff_is_audio(ByteSlice h) {
    return sniff_has(h, 0, "ID3", 3) || sniff_has(h, 0, "OggS", 4) || sniff_has(h, 0, "fLaC", 4) ||
           (sniff_has(h, 0, "RIFF", 4) && sniff_has(h, 8, "WAVE", 4)) ||
           sniff_is_mpeg_audio_sync(h);
}

// ISO base media ("ftyp" box): audio-only brands are audio, the rest video.
static AttachKind sniff_iso_bmff(ByteSlice h) {
    if (sniff_has(h, 8, "M4A ", 4) || sniff_has(h, 8, "M4B ", 4)) {
        return ATTACH_KIND_AUDIO;
    }
    return ATTACH_KIND_VIDEO;
}

AttachKind media_sniff(ByteSlice head) {
    if (head.ptr == NULL || head.len == 0) {
        return ATTACH_KIND_FILE;
    }
    // Images first: a JPEG starts with 0xFF 0xD8, which must not be taken
    // for an MPEG audio sync word.
    if (sniff_is_image(head)) {
        return ATTACH_KIND_IMAGE;
    }
    if (sniff_has(head, 4, "ftyp", 4)) {
        return sniff_iso_bmff(head);
    }
    if (sniff_has(head, 0, "\x1A\x45\xDF\xA3", 4)) {  // Matroska / WebM
        return ATTACH_KIND_VIDEO;
    }
    if (sniff_is_audio(head)) {
        return ATTACH_KIND_AUDIO;
    }
    return ATTACH_KIND_FILE;
}
