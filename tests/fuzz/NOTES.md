# `tests/fuzz/` Notes

Extracted code comments for `tests/fuzz/`, anchored by file and nearby symbol.

## `fuzz_media.c`
- **File overview:** Fuzz target: attachment bytes through every media entry point.
- **File overview:** libFuzzer: cmake -DCLACK_FUZZ=ON (clang with -fsanitize=fuzzer), then ./fuzz_media tests/fixtures/media Replay: ./fuzz_media_replay <files or directories...> (always built; ctest runs it over tests/fixtures/media).
- `#include <stddef.h>` — The contract: any input yields an ErrCode or a well-formed result. Never a crash, hang, leak or out-of-bounds access (ASan/UBSan enforce this).
- `uint32_t sum = 0;` — Read every pixel: a short buffer would trip ASan here.
- `MediaEmote emote = {0};` — Custom emotes (Part 4): any animated container, strict frame limits.

## `fuzz_protocol.c`
- **File overview:** Fuzz target: untrusted bytes through framing and packet decoding, in both directions (a hostile hub and a hostile client). See fuzz_media.c for how to run it.
- `const uint8_t *p = ptr;` — Decoded slices must point inside the input buffer.
- `uint8_t again[PROTO_HUB_HELLO_BYTES];` — Whatever decodes must re-encode to the same bytes.
- `__builtin_trap();` — The decoder must only hand out valid attachments.
- `__builtin_trap();` — Only validated profiles leave the decoder.
- `static uint8_t out[PROTO_MAX_PACKET_BYTES];` — Whatever decodes must re-encode.

## `fuzz_theme_json.c`
- **File overview:** Fuzz target for the VS Code theme JSONC importer and user preferences parser (Part 11).

## `replay_main.c`
- **File overview:** Standalone driver for the fuzz targets when libFuzzer is not available (e.g. Apple clang): runs LLVMFuzzerTestOneInput over every file named on the command line (directories are walked one level deep), plus truncated and bit-flipped variants of each, so `ctest` exercises the targets with the sanitizers on every build.
- `LLVMFuzzerTestOneInput(copy, cut);` — Exact-size buffer: ASan sees overreads.

