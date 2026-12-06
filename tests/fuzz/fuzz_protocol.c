// Fuzz target: untrusted bytes through framing and packet decoding, in both
// directions (a hostile hub and a hostile client). See fuzz_media.c for how
// to run it.

#include <stddef.h>
#include <stdint.h>

#include "net/protocol.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void fuzz_check_slice(ByteSlice outer, const void *ptr, size_t len) {
    // Decoded slices must point inside the input buffer.
    const uint8_t *p = ptr;
    if (len > 0 && (p < outer.ptr || p + len > outer.ptr + outer.len)) {
        __builtin_trap();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    ByteSlice input = {data, size};
    ByteSlice payload = {0};
    size_t consumed = 0;
    if (proto_frame_parse(input, &payload, &consumed) == ERR_OK && consumed > size) {
        __builtin_trap();
    }
    uint8_t key[PROTO_KEY_BYTES];
    (void)proto_hello_decode(input, key);
    for (int d = 0; d < 2; d++) {
        Packet packet = {0};
        ProtoDirection dir = (d == 0) ? PROTO_DIR_TO_SERVER : PROTO_DIR_TO_CLIENT;
        if (proto_packet_decode(input, dir, &packet) != ERR_OK) {
            continue;
        }
        if (packet.type == PACKET_BLOB_DATA) {
            fuzz_check_slice(input, packet.data.blob_data.data.ptr, packet.data.blob_data.data.len);
        } else if (packet.type == PACKET_BLOB_CHUNK) {
            fuzz_check_slice(input, packet.data.blob_chunk.data.ptr, packet.data.blob_chunk.data.len);
        } else if (packet.type == PACKET_MESSAGE) {
            fuzz_check_slice(input, packet.data.message.text.ptr, packet.data.message.text.len);
            if (packet.data.message.has_attachment && !attachment_is_valid(&packet.data.message.attachment)) {
                __builtin_trap();  // The decoder must only hand out valid attachments.
            }
        }
        // Whatever decodes must re-encode.
        static uint8_t out[PROTO_MAX_PACKET_BYTES];
        size_t len = 0;
        if (proto_packet_encode(&packet, out, sizeof(out), &len) != ERR_OK) {
            __builtin_trap();
        }
    }
    return 0;
}
