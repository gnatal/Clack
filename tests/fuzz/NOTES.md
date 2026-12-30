# `tests/fuzz/` Notes

Extracted code comments for `tests/fuzz/`, anchored by file and nearby symbol.

## `fuzz_avatar.c`
- **File overview:** Fuzz target: an uploaded avatar as the hub sees it. Any input yields two renditions within the size cap, or an error and nothing allocated.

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

## `fuzz_saml.c`
- **File overview:** Fuzz target: SAML answers, twice per input. First as the hub checks them, where only the recorded Keycloak subject may ever come out. Then the claims alone, because a mutated answer would otherwise always stop at the signature. The input is also tried as a certificate file.

## `fuzz_scim.c`
- **File overview:** Fuzz target: SCIM 2.0 requests through `hub_scim_route` on a real hub (in-memory database, temp blob and segment dirs, one seeded user), created on the first input and destroyed at exit. Hub state carries over between inputs, the same as on a live admin listener, so a crash can depend on earlier inputs: replay the whole corpus, not only the last input.
- `#define FUZZ_SCIM_RAW_FLAG   0x80u` — Input format. First byte with bit 7 set: the rest is sent as raw HTTP bytes. These requests never carry the bearer token, so the response must be 400 or 401. Anything else is an auth bypass. Bit 7 clear: bits 0–2 pick the method and bits 3–5 the path (`fuzz_scim_path`). The rest of the input up to the first `\n` is the query string, and everything after it is the JSON body. The harness adds a valid `Authorization` header and `Content-Length`, so mutations reach the handlers instead of stopping at the token check.
- `static void fuzz_scim_make_token(uint8_t hash[AUTH_SECRET_HASH_BYTES]) {` — Each process gets a random token: no corpus file can contain it, which keeps the raw-mode 400/401 check sound.
- `static void fuzz_scim_check(bool is_raw) {` — Every routed request must get a complete `HTTP/1.1 <3 digits>` response that fits the response buffer.

## `fuzz_segment_log.c`
- **File overview:** Fuzz target: crash recovery of message segment files. The input is split at each later `CSEG` magic into up to `FUZZ_SEG_MAX_FILES` files (`ch-…07-<seq>.seg`, seq 0, 1, …), so a seed made by concatenating real segment files maps back to those files. Each input runs twice: once as given, and once with the file headers and every record CRC recomputed (`fuzz_seg_fix_crcs`). The second run lets mutated lengths, ids and flags get past the checksum to the recovery logic behind it.
- `static void fuzz_seg_check_open(const SegmentLog *log, const FuzzSegWalk *walk) {` — Invariants after `seglog_open`: it never fails on hostile bytes. The visited records are in strictly increasing id order and match `total_records`, `total_bytes` and `max_message_id`. The last id is found by `seglog_has_message`.
- `static void fuzz_seg_append_and_reopen(const SegLogConfig *cfg, SegmentLog **log, const FuzzSegWalk *before) {` — Recovery must leave a log that accepts the next id and reopens with zero truncations (recovery is idempotent), holding exactly one more record.
- `#define FUZZ_SEG_CHANNEL   7u` — The channel the seeds in `tests/fixtures/segment_log` were written for (by the real `seglog_append`, 4 KiB segments).

## `fuzz_server_config.c`
- **File overview:** Fuzz target: `clack_server.toml` text through `server_config_apply_toml`, then `server_config_to_hub`, plus the duration and max-uses value parsers. ctest also replays `deploy/clack-server.toml.example`.
- `static bool fuzz_config_is_sane(const ServerConfig *c) {` — Whatever the parser accepts or rejects, every count stays within its array and every string stays NUL-terminated within its buffer. A failed parse must still leave a terminated error message.

## `fuzz_theme_json.c`
- **File overview:** Fuzz target for the VS Code theme JSONC importer and user preferences parser (Part 11).

## `replay_main.c`
- **File overview:** Standalone driver for the fuzz targets when libFuzzer is not available (e.g. Apple clang): runs LLVMFuzzerTestOneInput over every file named on the command line (directories are walked one level deep), plus truncated and bit-flipped variants of each, so `ctest` exercises the targets with the sanitizers on every build.
- `static uint8_t *replay_read_file(const char *path, size_t *out_len) {` — Plain stdio and no `media/` dependency, so server-only builds (`CLACK_SERVER_ONLY`, which has no `clack_media`) can also run the server fuzz replays. Files over `REPLAY_MAX_FILE_BYTES` or empty files are skipped.
- `LLVMFuzzerTestOneInput(copy, cut);` — Exact-size buffer: ASan sees overreads.

