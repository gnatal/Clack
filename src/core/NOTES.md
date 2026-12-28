# `src/core/` Notes

Extracted code comments for `src/core/`, anchored by file and nearby symbol.

## `arena.c`
- `uintptr_t base_addr = (uintptr_t)arena->base;` — Align the absolute address, not just the offset, so the result is correct regardless of the base pointer's own alignment.
- `if (offset < arena->peak) {` — Bytes at or above the high-water mark were never handed out, so they are still zero from calloc. Only re-zero memory a previous use (before an arena_reset) may have dirtied; untouched pages stay uncommitted.
- `arena->base = grown;` — Zero only if bytes below peak could be read, though peak <= old capacity.

## `arena.h`
- `typedef struct {` — Linear (bump) allocator backed by one contiguous heap block.
- `typedef struct {` — Invariants: Fixed arenas (arena_init) never reallocate, so raw pointers from arena_alloc stay valid until arena_reset/arena_destroy. Growable arenas (arena_init_growable) start small and double up to max_capacity on demand; callers reference their contents via ArenaSlice (offset + len) instead of raw pointers so growth never invalidates refs. Allocation failure returns NULL / ARENA_SLICE_INVALID (never aborts). Every allocation is zero-filled.
- `size_t peak;` — High-water mark, useful for sizing tiers.
- `typedef struct {` — Offset-based string/byte slice into a contiguous Arena block (Part 7). Survives growable arena reallocations and takes 8 bytes (half of StrSlice).
- `void *arena_alloc(Arena *arena, size_t size, size_t align);` — align must be a power of two. Returns NULL when the arena is exhausted.
- `void *arena_alloc_array(Arena *arena, size_t count, size_t elem_size, size_t align);` — Overflow-checked count * elem_size allocation.
- `ArenaSlice arena_push_str(Arena *arena, StrSlice text);` — Copies text (+ NUL terminator) into the arena, growing if growable. Returns ARENA_SLICE_INVALID on exhaustion or if text exceeds UINT32_MAX.
- `StrSlice arena_slice_str(const Arena *arena, ArenaSlice slice);` — Resolves an ArenaSlice back into a bounds-checked StrSlice.
- `void arena_reset(Arena *arena);` — Invalidates every allocation; the backing block is kept for reuse.

## `attachment.c`
- `bool is_dots = (name.len == 1 && name.ptr[0] == '.') ||` — "." and ".." are never useful as display names and look like paths.
- `static StrSlice attach_last_component(StrSlice path) {` — The bytes after the last separator.
- `size_t len = 0;` — Invalid UTF-8 cannot be repaired safely; fall back to a generic name.
- `return memcmp(a, b, ATTACH_SHA256_BYTES) == 0;` — Digests are public identifiers, not secrets: memcmp is fine here.

## `attachment.h`
- `#define ATTACH_SHA256_BYTES   32u` — Metadata of a file attached to a chat message (Part 3). A plain value type shared by the protocol, the local database and the UI, so each layer does not need its own copy of the same struct.
- `#define ATTACH_SHA256_BYTES   32u` — The file itself is a "blob" addressed by its SHA-256 digest. The display name is ONLY ever shown to the user: it never becomes part of a path on disk (CLAUDE.md §1, path traversal). Files are cached under their hex digest.
- `#define ATTACH_MAX_BYTES      (25u * 1024u * 1024u)` — Largest file that can be attached. Checked before any allocation, on both ends of every transfer.
- `#define ATTACH_MAX_PER_MESSAGE 10u` — Part 18 (v16): maximum attachments in a single message (1..10 + optional caption).
- `#define ATTACH_MAX_DIMENSION  16384u` — Upper bound for the layout hints (width/height) carried with images and videos. Real dimensions are re-checked when the file is decoded.
- `typedef enum {` — Wire values: never renumber.
- `ATTACH_KIND_FILE  = 0,` — Anything else: offered for saving only.
- `ATTACH_KIND_IMAGE = 1,` — Rendered inline.
- `ATTACH_KIND_AUDIO = 2,` — Inline player.
- `ATTACH_KIND_VIDEO = 3,` — Inline player with thumbnail.
- `typedef struct {` — Client-side E2EE decryption metadata for encrypted DM attachments (Part 9). Carried only inside encrypted E2EE message payloads and local client storage, never transmitted in plaintext packets.
- `uint8_t file_key[ATTACH_FILE_KEY_BYTES];` — SECRET: 256-bit symmetric file key.
- `uint8_t file_header[ATTACH_FILE_HEADER_BYTES];` — 192-bit secretstream header.
- `uint64_t size;` — 1..ATTACH_MAX_BYTES.
- `uint16_t width;` — Layout hints from the sender; 0 = unknown.
- `uint32_t duration_ms;` — Audio/video hint from the sender; 0 = unknown.
- `uint8_t name_len;` — 1..ATTACH_MAX_NAME_BYTES.
- `char name[ATTACH_MAX_NAME_BYTES + 1];` — NUL-terminated, validated.
- `AttachmentCrypto e2ee;` — Part 9: zeroed for plaintext channel attachments.
- `bool attachment_name_is_valid(StrSlice name);` — Display names: valid UTF-8, 1..128 bytes, no control characters and no path separators ('/' or '\\'), and not "." or "..".
- `bool attachment_is_valid(const Attachment *att);` — Every field in range and the name valid.
- `void attachment_set_name_from_path(Attachment *att, StrSlice path);` — Builds a valid display name from a local path: takes the last path component, replaces control characters and separators with '_', and truncates on a UTF-8 boundary. Falls back to "file" if nothing is left. Writes into att->name / att->name_len.
- `bool attachment_set_name(Attachment *att, StrSlice name);` — Copies an already validated name. Returns false (and leaves att unchanged) if the name is invalid.
- `void attachment_hex(const uint8_t sha256[ATTACH_SHA256_BYTES], char out[ATTACH_HEX_CHARS + 1]);` — Lowercase hex of a digest, NUL-terminated (65 bytes).

## `avatar_crop.h`
- **File overview:** Which square of a photo becomes the avatar. Shared by the crop editor and the worker, so what is shown is what is uploaded.
- `typedef struct {` — `AvatarCrop`: zoom 1..4 of the largest square; pan -1..1 of the room left on each axis. Relative, so it applies to the preview and to the full decode alike.
- `AvatarCrop avatar_crop_pan_by(AvatarCrop crop, uint32_t width, uint32_t height, float dx, float dy);` — dx, dy: pointer movement as a fraction of the crop box. The photo follows the pointer.
- `AvatarCrop avatar_crop_zoom_to(AvatarCrop crop, uint32_t width, uint32_t height, float zoom);` — Keeps the center of the crop where it was, unless the photo's edge is in the way.

## `avatar_crop.c`
- `if (!(value >= low)) {` — Written this way so NaN clamps too.

## `bigbuf.c`
- `#if !defined(BIGBUF_IS_ASAN) && !defined(_WIN32)` — Under ASan, plain calloc keeps bounds checking on these buffers; mapped pages are invisible to it. Windows has no mmap; it gets calloc too.
- `#define BIGBUF_MAP_MIN_BYTES ((size_t)256u * 1024u)` — Smaller buffers are cheap for malloc to recycle; mapping each one would round it up to whole pages and cost a system call.
- `#define BIGBUF_HEADER_BYTES  64u` — A multiple of 16, so the payload keeps malloc's 16-byte alignment (mmap returns page-aligned memory, calloc 16-byte aligned).
- `size_t total;` — Header + payload, as passed to mmap/calloc.
- `return base;` — Fresh anonymous pages are already zero.
- `abort();` — Not from bigbuf_alloc (or already freed): stop before corrupting the heap.
- `dead.magic = 0;` — Catches a double free on the calloc path.

## `bigbuf.h`
- `void *bigbuf_alloc(size_t size);` — Large, short-lived byte buffers: attachment files, downloads, decoded pictures.
- `void *bigbuf_alloc(size_t size);` — Why not malloc: macOS's allocator keeps freed large blocks resident for reuse (measured: a freed 30 MB block still counted in the footprint), so every video played or picture decoded would leave its size behind. Big buffers are mapped directly and their pages go back to the OS on free.
- `void *bigbuf_alloc(size_t size);` — Ownership: memory from bigbuf_alloc must be released with bigbuf_free, never free(). A size header plus a magic number turns a mismatched free into an immediate abort instead of heap corruption.
- `void *bigbuf_alloc(size_t size);` — Zero-initialised, 16-byte aligned like malloc. NULL when size is 0 or on failure.
- `void bigbuf_free(void *ptr);` — NULL-safe.

## `calendar.c`
- `static int64_t days_from_civil(int y, int m, int d) {` — Howard Hinnant's civil-from-days inverse (UTC seconds since 1970-01-01).
- `static bool parse_ics_timestamp(StrSlice val, int64_t *out_unix_s) {` — Parses YYYYMMDDTHHMMSS[Z] (or YYYYMMDD date-only).
- `static bool extract_meeting_url(StrSlice text, char out[CALENDAR_URL_BYTES]) {` — Extracts the first clack:// or https:// URL from a property value.
- `size_t line_len = 0;` — Read one logical line (with RFC 5545 folding: CRLF/LF + space/tab).
- `if (pos < ics_text.len && (ics_text.ptr[pos] == ' ' || ics_text.ptr[pos] == '\t')) {` — Folded continuation line?
- `size_t colon = 0;` — Split into property name (before ';' or ':') and value (after ':').
- `cur.end_unix_s = cur.start_unix_s + 1800;` — Default 30m duration.

## `calendar.h`
- `#define CALENDAR_MAX_ICS_BYTES     (512u * 1024u)` — Strict, bounded RFC 5545 (.ics) calendar parser (Part 19). Depends on core/ only. Extracts upcoming VEVENT entries and safe meeting links (clack://, https://zoom.us/..., https://meet.google.com/..., etc.) to show upcoming meetings and optionally auto-set "In a meeting" status.
- `ErrCode calendar_parse_ics(StrSlice ics_text, CalendarSchedule *out_sched);` — Parses an in-memory .ics document (<= CALENDAR_MAX_ICS_BYTES) and sorts extracted events chronologically by start_unix_s.
- `ErrCode calendar_load_file(const char *path, CalendarSchedule *out_sched);` — Loads and parses a local .ics file (refuses files > CALENDAR_MAX_ICS_BYTES).
- `const CalendarEvent *calendar_find_active(const CalendarSchedule *sched, int64_t now_unix_s);` — Returns the currently active event at `now_unix_s` (start <= now < end), or NULL.
- `uint32_t calendar_upcoming(const CalendarSchedule *sched, int64_t now_unix_s,` — Copies up to `max_out` upcoming (or active) events whose end_unix_s > now_unix_s.

## `card.c`
- **File overview:** The safe Block-Kit subset: parse, validate, encode and normalize message cards. No allocation, fixed limits, one pass over a bounded token array. Input is hostile on both sides: the hub normalizes what bots send, and clients parse it again.
- `bool card_split_body(StrSlice body, StrSlice *out_fallback, StrSlice *out_json) {` — A card is the tail of an ordinary message text, so old clients, search and exports still have readable text.
- `StrSlice card_visible_text(StrSlice body) {` — What previews, search hits and notifications show: never the JSON.
- `bool card_url_is_valid(StrSlice url) {` — http(s) and printable ASCII only, so a link cannot hide a script scheme, a line break or look-alike characters.
- `ErrCode card_normalize_body(StrSlice body, char *out, size_t cap, size_t *out_len) {` — Re-encodes from the parsed struct, so unknown keys and odd escapes never reach a client. ERR_NOT_FOUND means the text has no card.
- `bool card_resolve_action(const Card *card, uint32_t action_index, uint32_t option_index, StrSlice *out_id,` — Clients send only indices; the hub resolves them against the stored card, so an id or value cannot be invented.

## `compat.h`
- `#if defined(__MINGW32__)` — Compiler differences that leak into headers (Part 17). Only things every module needs belong here; OS APIs live in src/platform/.
- `#if defined(__MINGW32__)` — printf-style format checking. MinGW-w64's GCC reads plain `printf` as the Microsoft dialect (no %zu, %llu checks differ); our code is built with __USE_MINGW_ANSI_STDIO=1 and always means the C99 one.

## `crc32.c`
- `static const uint32_t CRC32_TABLE[256] = {` — Precomputed 256-entry IEEE 802.3 CRC-32 table (reflected polynomial 0xEDB88320). Compile-time constant so crc32_update is thread-safe with zero init cost.

## `crc32.h`
- `uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len);` — Standard IEEE 802.3 CRC-32 (reflected polynomial 0xEDB88320) for append-only storage integrity and crash-tail recovery. Non-cryptographic checksum only; never use for authentication or tamper resistance.
- `uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len);` — Updates a running CRC-32 (pass 0 for the first chunk).
- `uint32_t crc32_compute(const uint8_t *data, size_t len);` — Computes the CRC-32 of a single contiguous buffer.

## `emoji_data.c`
- `#define S EMOJI_CAT_SMILEYS` — Sequences that contain invisible code points (U+FE0F variation selector, U+200D zero-width joiner, U+20E3 keycap, tag characters, regional indicators) are spelled with \u escapes so a reader can see them. tests/unit/test_unicode.c checks that every entry is exactly one grapheme cluster drawn as emoji, and that every name is valid and unique.
- `{"grinning", "😀", S}, {"smiley", "😃", S}, {"smile", "😄", S}, {"grin", "😁", S},` — --- Smileys & emotion ---
- `{"wave", "👋", P}, {"raised_back_of_hand", "🤚", P}, {"raised_hand", "✋", P},` — --- People & body ---
- `{"dog", "🐶", N}, {"cat", "🐱", N}, {"mouse", "🐭", N}, {"hamster", "🐹", N},` — --- Animals & nature ---
- `{"apple", "🍎", F}, {"green_apple", "🍏", F}, {"pear", "🍐", F}, {"tangerine", "🍊", F},` — --- Food & drink ---
- `{"soccer", "⚽", A}, {"basketball", "🏀", A}, {"football", "🏈", A}, {"baseball", "⚾", A},` — --- Activities ---
- `{"car", "🚗", T}, {"taxi", "🚕", T}, {"bus", "🚌", T}, {"racing_car", "\U0001F3CE️", T},` — --- Travel & places ---
- `{"watch", "⌚", O}, {"iphone", "📱", O}, {"computer", "💻", O},` — --- Objects ---
- `{"white_check_mark", "✅", Y}, {"heavy_check_mark", "✔️", Y},` — --- Symbols ---
- `{"checkered_flag", "🏁", G}, {"triangular_flag_on_post", "🚩", G},` — --- Flags (regional-indicator pairs and tag sequences) ---
- `static uint16_t g_sorted[EMOJI_TABLE_COUNT];` — Table indexes sorted by name, built once (thread-safe) for binary search.
- `static int emoji_compare_slice(StrSlice a, const char *b) {` — strcmp-style comparison of a length-tracked slice with a C string.

## `emoji_data.h`
- `#define EMOJI_MAX_NAME_BYTES 32u` — The standard emoji the picker offers, with their :shortcodes: (the Slack/GitHub names). Shared by the client (picker, autocomplete, rendering ":smile:" in text) and the hub, which only accepts reactions whose name is a shortcode from this table or a custom emote. Reactions are therefore a closed, validated vocabulary: no free-form Unicode in reaction keys.
- `#define EMOJI_MAX_NAME_BYTES 32u` — Shortcodes and custom emote names: 1-32 of [a-z0-9_+-].
- `const char *name;` — Shortcode without colons, e.g. "smile".
- `const char *utf8;` — One grapheme cluster, e.g. U+1F604.
- `size_t emoji_count(void);` — Table order is picker order (by category).
- `int32_t emoji_find(StrSlice name);` — Index of a shortcode, or -1. `name` without colons.
- `const char *emoji_category_label(EmojiCategory category);` — "Smileys", "People", ...
- `bool emoji_name_is_valid(StrSlice name);` — 1-32 bytes of [a-z0-9_+-].
- `#define EMOTE_MAX_BYTES  (256u * 1024u)` — --- Custom emotes (server-wide images used like emoji) --------------------
- `#define EMOTE_MAX_BYTES  (256u * 1024u)` — Upload limits, enforced by the client before sending, by the hub when the emote is registered, and again by the decoder (media/decode.c) because a hostile hub could still serve anything.
- `#define EMOTE_MAX_SIDE   128u` — Source width/height cap, in pixels.
- `#define EMOTE_MAX_FRAMES 64u` — Animated emotes: frame-count cap.
- `#define EMOTE_MAX_COUNT  512u` — Emotes per hub.
- `#define EMOTE_MAX_SOURCE_BYTES  (1024u * 1024u)` — What a person may *pick* when adding an emote: the client scales it down and re-encodes it to fit the limits above before uploading.
- `#define EMOTE_DISPLAY_PX 64u` — Frames are decoded down to this size for display (inline ~20pt and jumbo 32pt emoji at 2x density).
- `bool emote_name_is_valid(StrSlice name);` — A valid shortcode that is not a standard emoji name, so ":name:" and reactions are never ambiguous.

## `endian.h`
- `static inline uint16_t clack_read_u16_le(const uint8_t *p) {` — Alignment-safe, endian-explicit byte readers and writers (little-endian). Never casts raw network buffers to multi-byte integer or struct pointers, avoiding undefined behavior on strict-alignment architectures.

## `err.h`
- `typedef enum {` — Shared error codes. Every fallible function returns one of these and writes its results through out-pointers. ERR_OK is always zero.
- `ERR_NAME_TAKEN,` — Application-level refusals from the hub (Part 2). These travel on the wire as ProtoError values (see net/protocol.h), never as raw ErrCodes.
- `ERR_INTEGRITY,` — Attachments and media (Part 3).
- `ERR_INTEGRITY,` — Content does not match its SHA-256 digest.
- `ERR_TOO_LARGE,` — File, image or media over a hard cap.
- `ERR_BUSY,` — A transfer of that kind is already running.
- `ERR_NO_SUCH_BLOB,` — Unknown blob, or one you may not download.
- `ERR_UNSUPPORTED_FORMAT,` — Not a media format we decode.
- `ERR_UNKNOWN_EMOJI,` — Emoji and emotes (Part 4).
- `ERR_UNKNOWN_EMOJI,` — Reaction name is no standard emoji or emote.
- `ERR_EMOTE_EXISTS,` — Emote name already registered.
- `ERR_SESSION_EXPIRED,` — Accounts and profiles (Part 5).
- `ERR_SESSION_EXPIRED,` — A session token past its expiry: sign in again.
- `ERR_IDENTITY_CHANGED,` — The hub's identity key differs from the pinned one.
- `ERR_UNAVAILABLE,` — A platform service (e.g. the OS keychain) is missing.
- `ERR_CALL_BUSY,` — Voice and video calls (Part 6).
- `ERR_CALL_BUSY,` — Caller or callee is already in a call.
- `ERR_NO_SUCH_CALL,` — Call id unknown or already ended.
- `ERR_PEER_OFFLINE,` — Target peer is not currently connected.
- `ERR_INVALID_INVITE,` — Self-hosting & workspaces (Part 13).
- `ERR_INVALID_INVITE,` — Unknown, expired, used-up or revoked invite code.
- `ERR_REGISTRATION_CLOSED,` — The hub accepts no new accounts (or not this name).
- `ERR_CONFIG,` — A configuration file or value was rejected.
- `ERR_ARCHIVED,` — Channels & workspace structure (Part 16).
- `ERR_ARCHIVED,` — The channel is archived: read-only.
- `ERR_ACCOUNT_DISABLED,` — Administration & compliance (Part 21).
- `ERR_ACCOUNT_DISABLED,` — An admin deactivated the account.
- `ERR_POSTING_RESTRICTED,` — Only the channel's managers may post.
- `ERR_INFO_BARRIER,` — An information barrier separates these people.
- `const char *err_str(ErrCode code);` — Human-readable name for logs and UI notices. Never returns NULL.

## `grow.h`
- **File overview:** Growable heap arrays (Part 22). Tables that used to be allocated at their hard cap up front (the directory, drafts, the offline outbox) start empty and double on demand, so an idle client only pays for what it holds.
- `#include <stddef.h>` — The hard caps stay: grow_reserve refuses to go past max_count, so hostile or runaway input still hits ERR_LIMIT_REACHED at the same place as before.
- `#include <stddef.h>` — Growth may move the array (realloc): pointers into it stay valid only until the next reserve, the same rule the sorted tables already had for inserts.
- `ErrCode grow_reserve(void **items, size_t *capacity, size_t needed, size_t elem_size, size_t...` — Ensures *items can hold at least `needed` elements of elem_size bytes. On growth the capacity doubles (from 8) but never exceeds max_count; new slots are zeroed. *items and *capacity are updated only on success. ERR_LIMIT_REACHED when needed > max_count, ERR_OUT_OF_MEMORY when realloc fails (the old array is kept).

## `i18n.c`
- `#define I18N_MAX_SPEC   16u` — Longest printf conversion we compare ("%-08.3llu").
- `I18nEntry *entries;` — Sorted by key.
- `char *strings;` — Every key and value, NUL-terminated, back to back.
- `static bool i18n_is_alpha(char c, bool upper) {` — Validation helpers
- `if (tag.ptr == NULL || tag.len < 2u || tag.len >= I18N_LANG_MAX) {` — primary: 2-3 lowercase; optional subtags: 2-4 letters, '-' separated.
- `static const char *i18n_next_spec(const char *s, char out[I18N_MAX_SPEC]) {` — Copies the next conversion spec ("%5.2f") into out; returns the position after it, or NULL at the end of the string.
- `out[n++] = *s++;` — The conversion letter itself.
- `static ErrCode i18n_read_meta(const char *text, const JsonToken *t, size_t n, int32_t meta, I...` — Parse
- `static ErrCode i18n_take_string(const char *text, const JsonToken *tok, char *blob, size_t ca...` — Decodes one string into the blob at *pos.
- `cat->strings = malloc(text_len + 1u);` — Decoded strings are never longer than their escaped source.
- `static I18nCatalog *g_active;` — Active catalog (main thread)

## `i18n.h`
- **File overview:** Part 22: message catalogs for UI translation.
- `#include <stdbool.h>` — Catalogs are locales/<tag>.json, gettext-style: the English source string is the key, so an untranslated string simply shows in English.
- `#include <stdbool.h>` — { "_meta": {"language": "pt-BR", "name": "Português (Brasil)", "direction": "ltr"}, "messages": {"Settings": "Configurações", "%u members": "%u membros"} }
- `#include <stdbool.h>` — A catalog is a file on disk, so it is parsed as untrusted input: size and entry caps, strict JSON (core/json.h), UTF-8, no control characters, and a translation must keep the source's printf conversions in the same order (a "%s" swapped for "%n" would otherwise reach snprintf).
- `const char *i18n_catalog_lookup(const I18nCatalog *catalog, const char *msgid);` — NULL when the catalog has no entry for msgid.
- `bool i18n_lang_is_valid(StrSlice tag);` — "en", "pt-BR", "zh-Hant"-style tags only: they become file names.
- `bool i18n_formats_match(const char *a, const char *b);` — True when the printf conversions of `a` and `b` match in order.
- `void i18n_set_active(I18nCatalog *catalog);` — The process-wide active catalog. Main thread only (the UI reads it while laying out a frame). Takes ownership; NULL returns to English.
- `#if defined(__GNUC__) || defined(__clang__)` — format_arg lets -Wformat check TR("%u members") against its English literal; i18n_catalog_parse refuses translations whose conversions differ.
- `const char *i18n_active_language(void);` — "en" when none.

## `json.c`
- `p->pos++;` — Opening quote.
- `return ERR_MALFORMED_PACKET;` — Raw control characters are not JSON.
- `static bool json_key_is_duplicate(const JsonParser *p, uint32_t object, uint32_t key) {` — Same key text (still escaped) seen before among the object's members?
- `at = p->tokens[at + 1u].next;` — Skip the member's value subtree.
- `err = ERR_MALFORMED_PACKET;` — Trailing garbage.
- `d = (uint32_t)(c - 'A' + 10);` — json_parse_string checked it is hex.
- `static ErrCode json_decode_u(const char *s, size_t end, size_t *i, uint32_t *out_cp) {` — One \u escape (with its surrogate pair) at s[i] ('\\'); advances *i.
- `return ERR_INVALID_UTF8;` — A lone low surrogate.
- `return (cp == 0) ? ERR_INVALID_UTF8 : ERR_OK;` — No embedded NULs.
- `default:  return e;` — '"', '\\', '/'
- `return token->end - token->start == n && memcmp(text + token->start, literal, n) == 0;` — Keys we look up never need escapes; an escaped key simply does not match.
- `return ERR_MALFORMED_PACKET;` — A fraction or exponent.
- `return ERR_TOO_LARGE;` — INT64_MIN itself is refused too; no claim needs it.

## `json.h`
- `#define JSON_MAX_DEPTH 16u` — A strict, allocation-free JSON reader for small hostile documents (Part 21: OIDC ID tokens, JWKS files, SCIM requests). The whole text is checked first (UTF-8, RFC 8259 grammar, nesting at most JSON_MAX_DEPTH), then laid out as a flat token array the caller provides; running out of tokens is ERR_TOO_LARGE, never a partial result. Strings stay escaped in the source and are decoded on demand into caller buffers (json_string_decode).
- `#define JSON_MAX_DEPTH 16u` — Duplicate object keys are refused: an attacker must not be able to make two readers see different values for the same claim.
- `uint32_t start;` — Byte offset: strings exclude their quotes.
- `uint32_t size;` — Members of an object, elements of an array.
- `uint32_t next;` — Index of the first token after this value's subtree.
- `ErrCode json_parse(const char *text, size_t len, JsonToken *tokens, size_t cap, size_t *out_c...` — An object's members are laid out as key (STRING), value, key, value...
- `int32_t json_object_find(const char *text, const JsonToken *tokens, size_t count, int32_t obj...` — The value of `key` in the object at index `object`, or -1.
- `int32_t json_array_at(const JsonToken *tokens, size_t count, int32_t array, uint32_t i);` — Element i of the array at index `array`, or -1.
- `ErrCode json_string_decode(const char *text, const JsonToken *token, char *out, size_t cap, s...` — Unescapes a STRING token into out (NUL-terminated). ERR_BUFFER_TOO_SMALL, ERR_INVALID_UTF8 (e.g. lone surrogates, or an embedded NUL) as appropriate.
- `ErrCode json_int64(const char *text, const JsonToken *token, int64_t *out);` — An integer NUMBER (no fraction or exponent) that fits int64.

## `log.c`
- `static const char *log_basename(const char *path) {` — Strips POSIX and Windows directories so logs show "transport.c" rather than an absolute path.
- `static void log_format_utc_iso8601(int64_t wall_ms, char out[32]) {` — Pure integer Gregorian conversion to RFC 3339 UTC so JSON logging stays thread-safe and C11-stdlib-only.
- `if (y < 0 || y > 9999) {` — A year outside four digits means a broken clock. Clamping keeps the output 24 characters, so it always fits the 32-byte field, and the checked snprintf result is a second guard (it also lets GCC's -Wformat-truncation prove the call cannot truncate).
- `size_t log_format_json(...)` — Formats one JSON object line with RFC 8259 string escaping for quotes, backslashes, and control characters; never overflows out_cap and always NUL-terminates.
- `char message[512];` — Format outside the lock so slow formatting never blocks other threads.

## `log.h`
- `typedef enum {` — Thread-safe logging to stderr.
- `typedef enum {` — SECURITY: never pass message bodies, passwords, session tokens or key material to these functions. Log lengths and identifiers instead.
- `typedef enum LogFormat` — LOG_FORMAT_TEXT (default human-readable lines) or LOG_FORMAT_JSON (structured JSON Lines for journald, Loki, and log shippers).

## `profile.c`
- `static char reset_code_canonical_symbol(char c) {` — Crockford's reading rules: case-insensitive, O means 0, I and L mean 1.
- `continue;` — Group separators, as printed or as typed.
- `static bool profile_text_is_valid(StrSlice text, size_t max_len, bool allow_newline) {` — Valid UTF-8 within max_len, no control characters (except '\n' when allowed) and no bidi controls.
- `return false;` — Tabs too: they would misalign a one-line field.
- `bool profile_status_emoji_is_valid(StrSlice name) {` — --- Part 15 rich profile fields ---------------------------------------------
- `for (uint8_t i = 0; i < extras->field_count; i++) {` — One canonical order (strictly increasing index) so a value can never appear twice and two equal profiles always encode alike.

## `profile.h`
- `#define PASSWORD_MIN_BYTES 8u` — Accounts and profiles (Part 5): the limits and validation rules shared by the wire protocol, the hub, the local database and the UI, so every layer accepts exactly the same values.
- `#define PASSWORD_MIN_BYTES 8u` — The user name (`alice`, ASCII, see proto_user_name_is_valid) stays the account's identity. The display name is free Unicode text and is never used to identify anyone: the UI always shows the @name next to it.
- `#define PASSWORD_MIN_BYTES 8u` — --- Passwords -------------------------------------------------------------
- `bool password_is_valid(StrSlice password);` — Valid UTF-8, 8..128 bytes, no control characters. Long passphrases are welcome; the cap only bounds the work an attacker can make the hub do.
- `#define RESET_CODE_CHARS 20u` — --- Password reset codes --------------------------------------------------
- `#define RESET_CODE_CHARS 20u` — A one-time code the hub's operator hands out (clack_server --reset-code) so a person who forgot their password can choose a new one. 20 symbols of Crockford's base32 alphabet: 100 random bits, read aloud without 0/O or 1/I/L confusion. On the wire and in the hub it is always canonical.
- `#define RESET_CODE_GROUP 5u` — Shown as XXXXX-XXXXX-XXXXX-XXXXX.
- `bool reset_code_is_valid(StrSlice code);` — Exactly RESET_CODE_CHARS symbols of RESET_CODE_ALPHABET (canonical form).
- `bool reset_code_normalize(StrSlice typed, char out[RESET_CODE_CHARS + 1]);` — What a person typed ("abcde-fghjk ...", any case, O for 0, I/L for 1) to the canonical form. False, with `out` emptied, when it is no code.
- `#define PROFILE_MAX_DISPLAY_NAME_BYTES 64u` — --- Profile text ----------------------------------------------------------
- `bool profile_display_name_is_valid(StrSlice text);` — Each may be empty (empty display name = show the user name). All must be valid UTF-8 with no control characters (the bio may hold '\n') and no bidirectional control characters (U+202A..U+202E, U+2066..U+2069, ...), which could make a name display as something else ("Trojan Source").
- `#define PROFILE_MAX_STATUS_EMOJI_BYTES 32u` — --- Rich profile fields (Part 15, protocol v14) ----------------------------
- `#define PROFILE_MAX_STATUS_EMOJI_BYTES 32u` — The status emoji is a shortcode or custom emote name (emoji_name_is_valid), never raw emoji bytes: the client renders it exactly like a reaction.
- `#define PROFILE_MAX_TIMEZONE_BYTES     48u` — An IANA zone name such as "America/Sao_Paulo" (display only; the live local time comes from utc_offset_min, which the owner's client refreshes).
- `#define PROFILE_MAX_CUSTOM_FIELDS      8u` — Admin-defined custom fields (clack-server.toml [workspace] profile_fields).
- `typedef struct {` — One custom field value. `index` names the hub's field definition.
- `uint8_t index;` — < PROFILE_MAX_CUSTOM_FIELDS
- `StrSlice value;` — profile_field_value_is_valid, never empty.
- `typedef struct {` — Everything v14 adds to a profile. Slices are non-owning.
- `StrSlice status_emoji;` — Empty: none.
- `int64_t status_expires_at_ms;` — Wall clock; 0 = never clears.
- `int16_t utc_offset_min;` — PROFILE_MIN_UTC_OFFSET_MIN..MAX.
- `uint8_t field_count;` — <= PROFILE_MAX_CUSTOM_FIELDS.
- `ProfileField fields[PROFILE_MAX_CUSTOM_FIELDS];` — Strictly increasing index.
- `bool profile_status_emoji_is_valid(StrSlice name);` — Empty, or a valid emoji/emote name.
- `bool profile_timezone_is_valid(StrSlice zone);` — Empty, or 1..48 bytes of [A-Za-z0-9_+-/] not starting or ending with '/'.
- `bool profile_field_label_is_valid(StrSlice label);` — Labels are never empty; values are single-line text, never empty.
- `bool profile_extras_is_valid(const ProfileExtras *extras);` — Every field above, plus the custom field ordering rule.
- `typedef struct {` — An owned, NUL-terminated copy of ProfileExtras: what commands, events and the client directory hold (slices point into buffers that do not live on). Custom fields are stored by index; an empty value means "not set".
- `void profile_extras_to_text(const ProfileExtras *extras, ProfileExtrasText *out);` — Copies validated extras (profile_extras_is_valid) into owned storage.
- `ProfileExtras profile_extras_view(const ProfileExtrasText *text);` — A slice view of the owned copy (valid while `text` is). Empty field values are skipped, so the result is in canonical form.
- `bool profile_extras_text_equal(const ProfileExtrasText *a, const ProfileExtrasText *b);` — Field by field (never memcmp: padding bytes are unspecified).
- `#define AVATAR_MAX_SOURCE_BYTES (2u * 1024u * 1024u)` — --- Avatars ---------------------------------------------------------------
- `#define AVATAR_MAX_SOURCE_BYTES (2u * 1024u * 1024u)` — What a client may upload as the source of an avatar (the hub re-encodes it). The client already crops and shrinks the picture it uploads to AVATAR_UPLOAD_PX, so real uploads are far smaller than this cap.
- `#define AVATAR_LARGE_PX 256u` — The two renditions the hub serves: the large one for profile cards and the settings dialog, the small one for the feed and the member list.
- `#define AVATAR_MAX_BYTES (320u * 1024u)` — A rendition is a PNG of at most AVATAR_LARGE_PX square: 256*256*4 bytes of pixels plus PNG overhead is the worst case for incompressible noise.
- `#define AVATAR_MAX_PICK_BYTES (20u * 1024u * 1024u)` — What a person may pick in the file dialog (it is cropped and shrunk locally before anything is sent).
- `uint64_t size;` — 1..AVATAR_MAX_BYTES.
- `typedef struct {` — A user's avatar as the hub announces it: both renditions, or none.

## `qr.c`
- `typedef struct {` — Error correction level M, versions 1..10 (ISO/IEC 18004 table 9).
- `uint8_t group1_data;` — Data codewords per block in group 1 (group 2 has one more).
- `uint8_t align[3];` — Alignment pattern centres (besides 6, which is always first).
- `static uint8_t qr_gf_mul(uint8_t a, uint8_t b) {` — Reed-Solomon over GF(256), polynomial x^8 + x^4 + x^3 + x^2 + 1
- `typedef struct {` — Codewords
- `qr_put_bits(&bits, 0x4u, 4);` — Byte mode.
- `qr_put_bits(&bits, 0, (room < 4u) ? room : 4u);` — Terminator.
- `static uint32_t qr_codewords(ByteSlice data, uint32_t v, uint8_t out[QR_MAX_CODEWORDS]) {` — Splits into blocks, appends each block's EC, and interleaves.
- `static void qr_set(QrCode *qr, QrScratch *s, int32_t x, int32_t y, bool is_dark) {` — Function patterns
- `int32_t dist = qr_max(qr_abs(dx), qr_abs(dy));` — Chebyshev distance.
- `uint32_t bits = qr_bch(mask, 0x537u, 10) ^ 0x5412u;` — Level M = 00.
- `qr_set(qr, s, 8, size - 8, true);` — The dark module.
- `qr_format_bits(qr, s, 0);` — Reserves the area; rewritten with the real mask.
- `static void qr_place(QrCode *qr, const QrScratch *s, const uint8_t *codewords, uint32_t count) {` — Data placement and masking
- `right = 5;` — Skip the vertical timing column.
- `static uint32_t qr_line_penalty(const QrCode *qr, bool is_row, uint32_t line) {` — Penalty rules N1 (runs), N2 (2x2 blocks), N3 (finder-like) and N4 (balance).
- `uint32_t window = 0;` — Last 11 modules as bits.
- `if (i >= 10u && (window == 0x5Du || window == 0x5D0u)) {` — 1011101 with 4 light on a side.
- `qr_apply_mask(out, &scratch, mask);` — XOR again: undo.

## `qr.h`
- `#define QR_MAX_VERSION 10u` — A small QR Code encoder (ISO/IEC 18004): byte mode, error correction level M, versions 1..10 (up to 213 bytes), automatic mask choice. Enough for an otpauth:// provisioning URI (Part 15 2FA setup). No allocation.
- `#define QR_MAX_SIZE    (17u + 4u * QR_MAX_VERSION)` — 57 modules.
- `#define QR_MAX_BYTES   213u` — Byte-mode capacity of 10-M.
- `uint32_t version;` — 1..QR_MAX_VERSION.
- `uint32_t size;` — 17 + 4 * version modules per side.
- `uint32_t mask;` — 0..7, the one with the lowest penalty.
- `uint8_t modules[QR_MAX_SIZE * QR_MAX_SIZE];` — 1 = dark, row-major.
- `ErrCode qr_encode_bytes(ByteSlice data, QrCode *out);` — Smallest version that fits; ERR_FRAME_TOO_LARGE above QR_MAX_BYTES.
- `bool qr_is_dark(const QrCode *qr, uint32_t x, uint32_t y);` — Dark module at column x, row y? (false outside the symbol).

## `queue.c`
- `size_t head;` — Index of the oldest item.
- `queue->items = bigbuf_alloc(capacity * item_size);` — Mapped lazily: only slots the ring actually reaches become resident.
- `static void queue_push_locked(Queue *q, const void *item) {` — --- Helpers below require the mutex to be held. ---
- `memset(slot, 0, q->item_size);` — Scrub the slot so stale owned pointers never linger in the ring.
- `ErrCode queue_try_push(Queue *queue, const void *item) {` — --- Public API ---

## `queue.h`
- `typedef struct Queue Queue;` — Bounded, mutex-protected FIFO ring buffer of fixed-size items.
- `typedef struct Queue Queue;` — Items are copied in and out by value. If an item carries a heap pointer, ownership moves with it: the producer gives it up on a successful push and the consumer becomes responsible for freeing it after a successful pop.
- `typedef struct Queue Queue;` — The UI thread must only use the non-blocking try_* functions.
- `ErrCode queue_try_push(Queue *queue, const void *item);` — ERR_QUEUE_FULL if full
- `ErrCode queue_try_pop(Queue *queue, void *out_item);` — ERR_QUEUE_EMPTY if empty
- `ErrCode queue_push_wait(Queue *queue, const void *item, uint32_t timeout_ms);` — Blocking variants for background threads. Return ERR_TIMEOUT on expiry, or ERR_QUEUE_FULL / ERR_QUEUE_EMPTY immediately once `queue_close` is called.
- `ErrCode queue_pop_blocking(Queue *queue, void *out_item);` — Blocks indefinitely on `not_empty` (0 idle wakeups/s) until an item arrives or `queue_close` wakes every waiter; drains remaining items before returning ERR_QUEUE_EMPTY.
- `void queue_close(Queue *queue);` — Marks the queue closed and broadcasts `not_empty` and `not_full` so blocked worker threads exit cleanly without polling timers.

## `ringbuf.c`
- `rb->head += len;` — Common path: contiguous in the ring buffer (zero-copy).

## `ringbuf.h`
- `typedef struct {` — Power-of-two circular byte buffer for zero-memmove socket I/O (Part 7).
- `typedef struct {` — Invariants: capacity is a power of two; mask == capacity - 1. head and tail are monotonically increasing byte counters (unsigned wrap modulo 2^64 is well-defined); readable == tail - head <= capacity. Not thread-safe: owned by a single I/O thread per connection.
- `size_t head;` — Next byte to read.
- `size_t tail;` — Next byte to write.
- `ErrCode ringbuf_init(RingBuf *rb, size_t min_capacity);` — Allocates a power-of-two ring buffer of at least `min_capacity` bytes.
- `ErrCode ringbuf_write(RingBuf *rb, const uint8_t *data, size_t len);` — Copies `len` bytes into the ring buffer. Fails with ERR_BUFFER_TOO_SMALL if not enough free space exists (never partially writes).
- `bool ringbuf_peek_at(const RingBuf *rb, size_t skip, uint8_t *out, size_t len);` — Copies `len` bytes from offset `skip` ahead of head without consuming them.
- `void ringbuf_consume(RingBuf *rb, size_t len);` — Advances head by `len` bytes (must be <= ringbuf_readable(rb)).
- `void ringbuf_read_spans(const RingBuf *rb, const uint8_t **p1, size_t *l1, const uint8_t **p2,` — Returns both readable spans (second span is len 0 when data does not wrap) for single-syscall scatter-gather sendmsg() flushes.
- `void ringbuf_write_span(RingBuf *rb, uint8_t **out_ptr, size_t *out_len);` — Contiguous writable span starting at tail (up to wrap boundary). Useful for recv() directly into the ring buffer without an intermediate copy.
- `bool ringbuf_take_slice(RingBuf *rb, size_t len, uint8_t *wrap_scratch, size_t scratch_cap,` — Returns a zero-copy view of `len` bytes at head when they do not wrap; otherwise copies the split payload into `wrap_scratch` (must hold >= len). Consumes `len` bytes on success.

## `slab_ring.c`
- `uint32_t total_len;` — Including this 8-byte header, aligned to SLAB_ALIGN.
- `uint32_t head;` — Write cursor in [0, capacity).
- `uint32_t tail;` — Read/reclaim cursor in [0, capacity).
- `uint32_t used;` — Bytes between tail and head (0..capacity).
- `return (SlabHeader *)(void *)&ring->base[offset];` — offset is always a multiple of SLAB_ALIGN and base is calloc-aligned.
- `SlabHeader *wrap = slab_hdr_at(ring, ring->head);` — Mark the trailing gap as wrap padding so reclaim jumps to 0.
- `if (ring->tail - ring->head >= need) {` — head < tail: contiguous free span is [head, tail).

## `slab_ring.h`
- `#define SLAB_RING_INVALID_OFFSET UINT32_MAX` — Thread-safe circular text slab backed by one contiguous arena block (Part 7).
- `#define SLAB_RING_INVALID_OFFSET UINT32_MAX` — Eliminates per-message malloc()/free() across producer/consumer queues (Transport <-> UI, UI <-> Store). Strings are appended tightly in FIFO order with an 8-byte header; out-of-order frees are marked and reclaimed automatically as the tail advances.
- `#define SLAB_RING_INVALID_OFFSET UINT32_MAX` — Invariants: Single contiguous allocation at creation; zero heap allocations during push/release. Every stored string is NUL-terminated and returned with its ArenaSlice offset so release takes O(1).
- `ErrCode slab_ring_alloc_str(SlabRing *ring, StrSlice text, char **out_ptr, uint32_t *out_offs...` — Copies `text` (+ NUL) into the slab. Returns ERR_QUEUE_FULL if not enough contiguous space is currently free. Writes the stable pointer and offset.
- `void slab_ring_release(SlabRing *ring, uint32_t offset);` — Releases an entry previously allocated at `offset`. Safe to call in FIFO or out-of-order sequence; ignores SLAB_RING_INVALID_OFFSET.
- `size_t slab_ring_used(SlabRing *ring);` — Diagnostic: bytes currently occupied (between tail and head).

## `str.c`
- `static size_t utf8_sequence_length(const uint8_t *p, size_t remaining) {` — Returns the length (1-4) of the well-formed sequence at p, or 0 if invalid. Follows the "well-formed byte sequences" table in Unicode §3.9 (Table 3-7).
- `if (b0 == 0xE0u) { lo = 0xA0u; }` — overlong
- `if (b0 == 0xEDu) { hi = 0x9Fu; }` — surrogates
- `if (b0 == 0xF0u) { lo = 0x90u; }` — overlong
- `if (b0 == 0xF4u) { hi = 0x8Fu; }` — > U+10FFFF

## `str.h`
- `typedef struct {` — Non-owning, length-tracked views. They are NOT guaranteed to be NUL-terminated; always use .len.
- `StrSlice str_from_cstr(const char *cstr);` — Builds a slice from a NUL-terminated string (NULL yields an empty slice).
- `bool utf8_is_valid(const char *ptr, size_t len);` — Strict UTF-8 validation: rejects overlong encodings, UTF-16 surrogates, code points above U+10FFFF and truncated sequences.
- `size_t utf8_floor_boundary(const char *ptr, size_t len, size_t max_len);` — Largest code point boundary <= max_len (for safe truncation).
- `size_t str_copy_truncated(char *dst, size_t cap, StrSlice src);` — Copies what fits and always NUL-terminates; cuts on a code point boundary, unlike `snprintf("%s")`, so a long topic never reaches the renderer as broken UTF-8. Returns the bytes copied.
- `bool str_has_control_chars(StrSlice s, bool allow_newline_tab);` — True if the text holds ASCII control characters (C0 or DEL). '\n' and '\t' are permitted when allow_newline_tab is set.

## `unicode.c`
- `#define CP_VS15 0xFE0Eu` — Text presentation selector.
- `#define CP_VS16 0xFE0Fu` — Emoji presentation selector.
- `static bool cp_in(const CpRange *table, size_t count, uint32_t cp) {` — Binary search over a sorted, non-overlapping range table.
- `static const CpRange MARKS[] = {` — Tables (approximations of the Unicode 15 data files; see unicode.h)
- `static const CpRange MARKS[] = {` — General categories Mn, Mc and Me in the scripts we expect to meet.
- `static const CpRange PICTOGRAPHS[] = {` — Extended_Pictographic.
- `static const CpRange EMOJI_PRESENTATION[] = {` — Emoji_Presentation: drawn as emoji without a variation selector.
- `static const CpRange BIDI_RTL_RANGES[] = {` — Strong right-to-left scripts: Hebrew, Arabic, Syriac, Thaana, N'Ko, Samaritan, Mandaic and their presentation forms.
- `static const CpRange BIDI_LTR_RANGES[] = {` — Strong left-to-right letters (Latin, Greek, Cyrillic, Indic, CJK, ...).
- `size_t utf8_decode(const char *ptr, size_t len, size_t pos, uint32_t *out_cp) {` — UTF-8
- `return 1;` — Truncated (cannot happen for validated text): consume one byte.
- `bool unicode_is_bidi_control(uint32_t cp) {` — Properties
- `case 0x00ABu:  return 0x00BBu;` — « »
- `case 0x2039u:  return 0x203Au;` — ‹ ›
- `case 0xFF08u:  return 0xFF09u;` — （ ）
- `case 0x300Cu:  return 0x300Du;` — 「 」
- `case 0x300Eu:  return 0x300Fu;` — 『 』
- `case 0x3010u:  return 0x3011u;` — 【 】
- `typedef enum {` — Grapheme clusters
- `static bool hangul_joins(HangulType prev, HangulType next) {` — GB6-GB8: Hangul syllable sequences.
- `PICT_SEQ,` — Pictograph followed by Extend*.
- `PICT_AFTER_ZWJ,` — ... then a ZWJ: the next pictograph joins (GB11).
- `uint32_t ri_count;` — Regional indicators so far (only at the start).
- `static bool grapheme_joins(GraphemeState *st, uint32_t cp) {` — Whether `cp` continues the current cluster (updating the state).
- `st->ri_count = 2u;` — A pair is complete; a third one starts anew.
- `size_t prev = 0;` — Boundaries depend on what came before (regional-indicator parity), so walk forward from the start. Only used for editing (<= 8 KiB).
- `return s.count >= 2 && unicode_is_regional_indicator(s.second);` — A flag.
- `static size_t unicode_filter(StrSlice in, char *out, size_t cap, bool *out_changed) {` — Sanitizing
- `static size_t unicode_filter(StrSlice in, char *out, size_t cap, bool *out_changed) {` — Shared by unicode_sanitize (out != NULL) and unicode_needs_sanitize.

## `unicode.h`
- `#define UNICODE_MAX_MARKS_PER_CLUSTER 4u` — Unicode helpers for text layout (Part 4): grapheme clusters, emoji detection, a simplified bidi classification and a display sanitizer.
- `#define UNICODE_MAX_MARKS_PER_CLUSTER 4u` — Every function expects VALID UTF-8 (all text is validated at the network and disk boundaries before it gets here). The character tables are deliberately compact approximations of the Unicode data files: they cover the scripts and emoji people actually send, and every function stays total (any input, including adversarial input, gives a bounded, safe answer).
- `#define UNICODE_MAX_MARKS_PER_CLUSTER 4u` — Combining marks kept per grapheme cluster by unicode_sanitize. "Zalgo" text stacks hundreds of marks on one letter, which is unreadable and makes layout and glyph rendering slow. Real scripts need at most a few (Hebrew points plus cantillation, Vietnamese tone marks, Indic vowel signs).
- `#define UNICODE_MAX_CLUSTER_CODEPOINTS 16u` — Code points kept per cluster. Emoji ZWJ sequences can chain pictographs without limit; the longest standard ones use 10 code points.
- `size_t utf8_decode(const char *ptr, size_t len, size_t pos, uint32_t *out_cp);` — Decodes the code point at `pos`. Returns its length in bytes (1..4), or 0 at the end of the text. Never reads past `len`.
- `size_t utf8_encode(uint32_t cp, char out[4]);` — Writes the UTF-8 encoding of `cp` (must be a valid scalar value) and returns its length (1..4).
- `bool unicode_is_bidi_control(uint32_t cp);` — --- Character properties -------------------------------------------------
- `bool unicode_is_bidi_control(uint32_t cp);` — Explicit direction controls (LRE/RLE/PDF/LRO/RLO, isolates, LRM/RLM/ALM). They can make text render in an order that differs from what was typed ("Trojan Source"-style spoofing), so they are stripped before display.
- `bool unicode_is_mark(uint32_t cp);` — Combining marks (nonspacing, enclosing and spacing marks).
- `bool unicode_is_extend(uint32_t cp);` — Code points that never start a grapheme cluster: marks, ZWJ/ZWNJ, variation selectors, emoji skin-tone modifiers and tag characters.
- `bool unicode_is_pictographic(uint32_t cp);` — Pictographs that may form emoji (Unicode "Extended_Pictographic").
- `bool unicode_is_emoji_presentation(uint32_t cp);` — Pictographs drawn as color emoji even without U+FE0F.
- `bool unicode_is_break_anywhere(uint32_t cp);` — Scripts written without spaces between words (CJK ideographs, kana): a line may break between any two of their clusters.
- `typedef enum {` — Simplified bidi classes, kept for quick classification.
- `BIDI_NEUTRAL,` — Spaces, punctuation, symbols, emoji.
- `BIDI_LTR,` — Strong left-to-right (Latin, CJK, ...).
- `BIDI_RTL,` — Strong right-to-left (Hebrew, Arabic, ...).
- `BIDI_NUMBER,` — Digits (European and Arabic-Indic).
- `BidiClass unicode_bidi_class_of(StrSlice text);` — The class of a word: its first strong character, else NUMBER if it has digits, else NEUTRAL.
- `typedef enum {` — Full UAX #9 character-level implicit bidi types (Part 11).
- `BIDI_T_L,` — Strong Left-to-Right
- `BIDI_T_R,` — Strong Right-to-Left (Hebrew, NKo, Thaana...)
- `BIDI_T_AL,` — Strong Arabic Letter (Arabic, Syriac)
- `BIDI_T_EN,` — European Number (0-9)
- `BIDI_T_ES,` — European Separator (+, -)
- `BIDI_T_ET,` — European Terminator (#, $, %, €, £, ¥, °)
- `BIDI_T_AN,` — Arabic-Indic Number (U+0660..0669, U+06F0..06F9)
- `BIDI_T_CS,` — Common Separator (,, ., :, /)
- `BIDI_T_NSM,` — Non-Spacing Mark
- `BIDI_T_WS,` — Whitespace
- `BIDI_T_S,` — Segment Separator (\t)
- `BIDI_T_B,` — Paragraph Separator (\n, \r)
- `BIDI_T_ON,` — Other Neutral (brackets, punctuation, emoji)
- `uint32_t unicode_bidi_mirror(uint32_t cp);` — UAX #9 L4 mirrored glyph for RTL runs (e.g. '(' <-> ')', '[' <-> ']'), or 0.
- `bool unicode_bidi_bracket_pair(uint32_t cp, uint32_t *out_match, bool *out_is_open);` — UAX #9 BD16 paired bracket lookup (N0). Returns true for paired brackets.
- `size_t unicode_next_grapheme(const char *ptr, size_t len, size_t pos);` — --- Grapheme clusters ----------------------------------------------------
- `size_t unicode_next_grapheme(const char *ptr, size_t len, size_t pos);` — Byte offset of the next / previous grapheme cluster boundary (a simplified UAX #29: CR LF, extends and spacing marks, emoji ZWJ sequences, regional-indicator pairs and Hangul syllables are never split).
- `bool unicode_cluster_is_emoji(StrSlice cluster);` — True when one grapheme cluster should be drawn as a color emoji: a flag, a keycap, a pictograph with emoji presentation (by default, through U+FE0F or a skin-tone modifier), or an emoji ZWJ sequence.
- `size_t unicode_sanitize(StrSlice in, char *out, size_t cap);` — --- Sanitizing -----------------------------------------------------------
- `size_t unicode_sanitize(StrSlice in, char *out, size_t cap);` — Copies `in` to `out` for display: removes bidi controls, keeps at most UNICODE_MAX_MARKS_PER_CLUSTER marks and UNICODE_MAX_CLUSTER_CODEPOINTS code points per cluster, and turns U+2028/U+2029 into '\n'. The result is valid UTF-8 and never longer than the input. Returns the bytes written, truncated on a code point boundary if `cap` is too small.
- `bool unicode_needs_sanitize(StrSlice in);` — True if unicode_sanitize would change the text.

