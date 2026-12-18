#include <stddef.h>
#include <stdint.h>

#include "media/decode.h"
#include "media/sniff.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static bool is_initialised = false;
    if (!is_initialised) {
        media_init();
        is_initialised = true;
    }
    if (size == 0 || size > ATTACH_MAX_BYTES) {
        return 0;
    }
    ByteSlice input = {data, size};
    (void)media_sniff(input);
    MediaInfo info = {0};
    (void)media_classify(input, &info);
    MediaImage image = {0};
    if (media_decode_thumbnail(input, 128, &image) == ERR_OK) {
        uint32_t sum = 0;
        for (size_t i = 0; i < (size_t)image.width * image.height * 4u; i++) {
            sum += image.pixels[i];
        }
        (void)sum;
    }
    media_image_free(&image);
    MediaEmote emote = {0};
    if (media_decode_emote(input, 32, &emote) == ERR_OK) {
        uint32_t sum = 0;
        for (size_t i = 0; i < (size_t)emote.frame_px * emote.frame_px * 4u * emote.frame_count; i++) {
            sum += emote.pixels[i];
        }
        (void)sum;
    }
    media_emote_free(&emote);
    return 0;
}
