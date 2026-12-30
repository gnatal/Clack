# `tests/unit/` Notes

Extracted code comments for `tests/unit/`, anchored by file and nearby symbol.

## `test_account_file.c`
- `CHECK(!endpoint("a/b:80", host, &port));` — No path separators, ever.
- `CHECK(!endpoint("::1:80", host, &port));` — Part 13: IPv6 needs brackets; hostile shapes are refused.
- `CHECK(!endpoint("[::1%en0]:80", host, &port));` — No zone ids.
- `CHECK(port == 42);` — Failures leave the output alone.
- `CHECK(strcmp(path, "/d/clack-alice@__1-7200.db") == 0);` — No ':' in file names.
- `CHECK(account_file_parse(str_from_cstr("carol\nh:9"), &ref) && ref.port == 9);` — Final newline optional.
- `CHECK(strcmp(ref.user_name, "carol") == 0);` — Untouched by failures.
- `static void test_file_save_and_load(void) {` — Save then load through a real file, and refuse a planted oversized one.

## `test_arena.c`
- `CHECK(arena.used == 0);` — A failed allocation must not consume space.
- `CHECK(second[0] == 0 && second[99] == 0);` — Zeroed again after reset.
- `CHECK(arena_alloc(&arena, 8, 3) == NULL);` — Not a power of two.
- `CHECK(arena.capacity > 64 && arena.capacity <= 4096);` — Growth via realloc must never invalidate previously issued ArenaSlices.
- `CHECK(arena_slice_str(&arena, ARENA_SLICE_INVALID).len == 0);` — Out-of-bounds or invalid slices return empty safely.

## `test_atlas_cache.c`
- **File overview:** Glyph atlas bookkeeping: hits, LRU eviction that never touches glyphs drawn in the current frame, and key validation.
- `atlas_cache_begin_frame(cache);` — Frame: touch glyph 0, then add glyph 3 -> glyph 1 (oldest untouched) goes.
- `CHECK(atlas_cache_insert(cache, key_n(buf, sizeof buf, 4), &cell, &evicted) == ERR_LIMIT_REAC...` — Every cell now drawn this frame: inserting must fail, not evict.

## `test_attachment.c`
- **File overview:** Attachment metadata (Part 3): display names can never become paths.
- `CHECK(!name_ok("\xC0\xAF"));` — Overlong '/' in UTF-8.
- `CHECK(attachment_name_is_valid(attachment_name(&att)));` — Falls back to "file".
- `char path[1 + 2 * 100 + 1] = "/";` — Truncation never splits a multi-byte character.
- `memcpy(&path[1 + 2 * i], "\xC3\xA9", 2);` — 'é', two bytes each.
- `CHECK(strcmp(att.name, "a.bin") == 0);` — Unchanged on refusal.

## `test_audit_log.c`
- **File overview:** Part 21: the hash-chained audit log (server/enterprise/audit_log.c). Tampering is simulated the way an attacker with the database file would do it: open it with plain SQLite, drop the append-only triggers and edit rows.
- `static void write_five_entries(void) {` — A fresh log with five entries, closed again so raw SQLite can open the file.
- `write_five_entries();` — Changing who did it is caught the same way.
- `write_five_entries();` — A hole in the middle.
- `write_five_entries();` — The newest entries cut off: the chain that is left links, the anchor does not.
- `CHECK(raw_exec("UPDATE audit_logs SET hash = (SELECT hash FROM audit_logs WHERE id = 5) WHERE...` — Copying a valid hash from another row does not help.
- `const char forged[] = "x\n{\"id\":99}";` — Control characters (a forged second JSONL line) are dropped entirely.
- `char longer[400];` — Overlong text is cut at a UTF-8 boundary, never mid-character.
- `longer[i] = (char)0xC3;` — U+00E9, two bytes.
- `const char quoted[] = "renamed \"party\"";` — Quotes are escaped in JSON.
- `out = tmpfile();` — JSONL after an id skips older entries.
- `static void test_pending_warnings_roundtrip_and_cleanup(void) {` — Verifies server `pending_warnings` insert/visit/delete-up-to, invalid-arg checks, and cleanup on `sdb_deactivate_user`.

## `test_auth.c`
- **File overview:** Accounts (Part 5): password hashing, signed session tokens, the hub's identity signature, and the profile validation rules every layer shares.
- `CHECK(strncmp(hash, "$argon2id$", 10) == 0);` — Argon2id, cost and salt in the string.
- `CHECK(strstr(hash, "correct") == NULL);` — Never the password itself.
- `char again[AUTH_PASSWORD_HASH_CHARS];` — A fresh salt every time: equal passwords never share a hash.
- `hash[strlen(hash) - 2] ^= 0x01;` — A damaged hash string fails closed.
- `CHECK(!password_is_valid(str_from_cstr("1234567")));` — Too short.
- `static void test_token_tamper_is_rejected(void) {` — Flipping any single bit anywhere in the token is detected.
- `uint8_t other[AUTH_TOKEN_KEY_BYTES];` — Another hub's key does not accept our tokens.
- `token[1 + 8 + 8 + 7] = 0xFF;` — Pushing the expiry forward by editing the token breaks the mac.
- `kx[0] ^= 1;` — A man in the middle substitutes his own key-exchange key.
- `CHECK(!profile_display_name_is_valid(str_from_cstr("admin\xE2\x80\xAE" "nimda")));` — U+202E RLO.
- `CHECK(!profile_display_name_is_valid(str_from_cstr("x\xE2\x81\xA6y")));` — U+2066 LRI.

## `test_avatar_normalize.c`
- `static void test_refusals(void) {` — Every truncation and every flipped byte of a small PNG must end in an error or a valid result (ASan/UBSan enforce the rest).

## `test_avatar_crop.c`
- **File overview:** Crop editor geometry: panning follows the pointer and stops at the edges, zooming keeps the center, and NaN or out-of-range values never leave the photo.

## `test_avatar_table.c`
- **File overview:** The UI's avatar texture table (Part 5): keyed by content digest, so a changed avatar is a new entry and an unchanged one is never reloaded.
- `CHECK(avatar_table_get(&table, &a) == entry && entry->texture == &tex);` — Asking again (another user with the same picture, or a profile update that kept it) returns the loaded entry: nothing to fetch.
- `AvatarRef b = ref_of(2, 100);` — A new digest is a new, unloaded entry; the old one stays until recycled.
- `AvatarRef bad = ref_of(3, 0);` — Invalid refs are refused.
- `CHECK(e != NULL && g_freed == 1);` — The oldest (i = 0) was recycled.
- `for (uint32_t i = 0; i < AVATAR_TABLE_CAPACITY; i++) {` — When every entry was drawn this frame, nothing is evicted.

## `test_bench_part7.c`
- **File overview:** Part 7 Benchmarks & ASan Stress Tests: 1. Binary frame serialization/deserialization throughput (target: > 1,000,000 frames/sec single-threaded in Release builds). 2. 10,000 rapid channel switches + 50,000 incoming messages through MessageWindow, SlabRing, and RingBuf under AddressSanitizer/UBSan with sub-ms switching and bounded (< 15 MB) memory footprint.
- `#if defined(__OPTIMIZE__)` — Use a smaller iteration count under ASan/Debug so ctest stays fast; Release runs the full 1,000,000 frames to measure true throughput.
- `int64_t sw_start = now_ns();` — 1. 10,000 rapid channel switches (target: sub-millisecond per switch).
- `CHECK(avg_sw_us < 1000.0);` — Sub-millisecond switching.
- `mw_reset(&w, 1u);` — 2. 50,000 incoming messages + periodic optimistic sends + ACK reconciliation.
- `char *slab_ptr = NULL;` — Route every message through the zero-malloc SlabRing first.
- `CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_DUPLICATE);` — Server broadcast echo must deduplicate cleanly.
- `CHECK(arena_bytes < 1024u * 1024u);` — Growable arenas stay tiny (~128 KiB), far below the 15 MB client budget.
- `int64_t last_idx = mw_find(&w, 50000u);` — Verify last message slice integrity.

## `test_bench_search.c`
- `#define BENCH_MESSAGES   100000u` — Part 10 acceptance: local full-text search over 100,000 messages answers in under 15 ms, on the real (encrypted) storage path.
- `static void bench_word(char *out, size_t cap) {` — Synthetic words "w<n>": a Zipf-like skew (low ids common) gives both very frequent and very rare terms, the cases where search cost differs most.
- `snprintf(out + at, cap - at, "needle%llu", (unsigned long long)(id / 1000u));` — Rare, known term.
- `static void bench_query(DbContext *db, const char *query, int expect_min_hits) {` — Median of BENCH_RUNS runs (the first warms the page cache, like the second keystroke in a real search box).
- `bench_query(db, "w1", 50);` — In a large share of all messages.
- `bench_query(db, "w4000", 1);` — Rare.
- `bench_query(db, "w2 w3", 50);` — Two common terms (AND).
- `bench_query(db, "needle42", 1);` — Exactly one message.
- `bench_query(db, "w40", 50);` — Prefix of the last word.

## `test_bigbuf.c`
- `bigbuf_free(NULL);` — NULL-safe.
- `static void test_sizes_are_zeroed_and_writable(void) {` — Both sides of the mapping threshold (256 KiB): zeroed, aligned, writable to the last byte (ASan flags a short buffer in debug builds).

## `test_cache_lru.c`
- `media_cache_set_max_bytes(cache, 3000u);` — Cap cache at 3000 bytes; each blob is 1000 bytes.
- `uint8_t *read_buf = NULL;` — Touch blob 0 by reading it, so blob 1 becomes the least-recently-used.
- `CHECK(media_cache_put(cache, sha[3], bytes_make(data[3], 1000u)) == ERR_OK);` — Insert blob 3 -> total would be 4000 > 3000 -> blob 1 must be evicted!
- `media_cache_set_max_bytes(cache, 1500u);` — Lower cap to 1500 bytes and explicitly evict -> only 1 most recent blob stays.

## `test_call_dsp.c`
- `dsp.ns_enabled = false;` — Isolate AEC convergence measurement.
- `rng ^= rng << 13;` — Broadband speech-like signal (sum of tones + low-passed noise).
- `for (uint32_t i = 0; i < CALL_AUDIO_FRAME_SAMPLES; i++) {` — Synthetic room echo: 60% amplitude delayed by 12 samples (0.25 ms).
- `CHECK(initial_echo_rms > 0.1);` — Expect at least 65% echo amplitude reduction (> 9 dB) after NLMS convergence.
- `int16_t silent[CALL_AUDIO_FRAME_SAMPLES];` — 1. Quiet silence -> VAD false.
- `int16_t speech[CALL_AUDIO_FRAME_SAMPLES];` — 2. Loud voice tone -> VAD true and speech passes through.
- `int16_t extreme[CALL_AUDIO_FRAME_SAMPLES];` — 3. Extreme clamping values never overflow or produce NaN.
- `for (uint32_t y = 0; y < 180; y++) {` — Paint a non-trivial gradient pattern so VP8 produces a multi-fragment keyframe.
- `CallVideoReasm reasm;` — Fragment and deliver in reverse order through CallVideoReasm.
- `uint32_t out_w = 0, out_h = 0;` — Decode the reassembled VP8 bitstream.
- `uint8_t dummy[16] = {1};` — Verify dropped-frame detection triggers keyframe request signal.

## `test_call_engine.c`
- `static void test_direct_call_over_ipv6(void) {` — A direct call to [::1] stays direct while packets arrive, moves to the relay when they stop, and returns when they come back.
- `static bool peer_start_on(PeerRig *rig, PlatUdpScope scope, uint16_t relay_port) {` — The other end of the call is a bare loopback socket with its own `MediaCrypto`, so the test reads and forges real encrypted datagrams.
- `peer_send_stroke(&rig, &bad, 3u);` — Correctly sealed but with trailing bytes: a hostile peer has valid keys, so the decoder must refuse it.
- `static void test_state_privacy_and_hotplug(void) {` — Verifies: 1. Hardware capture handles are strictly closed in IDLE and OUTGOING states. 2. Relay-Only privacy mode suppresses local UDP port advertisement (0). 3. Mid-call hot-plug removal events (mic, speaker, camera) and permission denials are handled gracefully without crashing or leaking memory.
- `CallSnapshot snap = call_engine_snapshot(engine);` — Hardware must be strictly closed in IDLE.
- `uint8_t pubkey[PROTO_KEY_BYTES];` — Relay-Only privacy mode: prepare_outgoing must advertise port 0 & ip 0.
- `CallDeviceList list = {0};` — Device enumeration always yields at least the System Default entries.
- `call_engine_select_devices(engine, 12345u, 23456u, 34567u);` — Selecting devices and firing hot-plug removal events must not crash.
- `call_engine_stop(engine);` — Stop cleanly resets everything and leaves hardware closed.

## `test_canvas_crdt.c`
- **File overview:** Part 16: the canvas RGA converges, is idempotent and refuses hostile ops. Checklist parsing and toggling, including two members toggling one item at once. The editor's head/tail split, and a full canvas refusing an edit whole.
- `static bool edit(CanvasDoc *doc, uint64_t replica, const char *target, Op *out) {` — One edit that fits in a single op.
- `Op from_a = {0};` — Concurrent edits at both ends, applied in opposite orders.
- `CHECK(edit(&a, 1, "# Big Plan\nhello world A", &from_a));` — Concurrent inserts at the same spot: both survive, same order everywhere.
- `static char now[TEXT_CAP];` — A concurrent delete (a drops the first two code points) and insert (b appends at the end).
- `CHECK(edit(&a, 7, "caf\xC3\xA9 \xF0\x9F\x98\x80", &op));` — Multi-byte code points.
- `CHECK(canvas_apply(&b, bytes_make(op.bytes, op.len)) == ERR_OK);` — Our own echo from the hub.
- `CHECK(!edit(&a, 7, "caf", &none));` — No change: no op.
- `CHECK(canvas_apply(&b, bytes_make(second.bytes, second.len)) == ERR_NOT_FOUND);` — Origin not seen yet.
- `for (size_t cut = 0; cut < op.len; cut++) {` — Every truncation.
- `copy[0] = 2;` — Unknown version.
- `copy[op.len - 1u] = 0xFF;` — Invalid UTF-8 in the inserted text.
- `srand(16);` — Random bytes never crash and never apply.
- `static void test_large_edits_split(void) {` — A long paste and a long delete are split into several bounded ops.

## `test_crypto.c`
- `static void handshake(CryptoSession *client, CryptoSession *server) {` — Runs the two-step handshake between a client and server session in memory.
- `CHECK(crypto_session_decrypt(server, bytes_make(cipher, 5), plain, sizeof(plain), &plain_len) ==` — Too short to even hold the authentication tag.
- `CHECK(crypto_session_encrypt(session, bytes_make((const uint8_t *)"x", 1), buf, sizeof(buf),` — Encrypting before the handshake must fail rather than use zero keys.
- `uint8_t zero_key[CRYPTO_PUBLIC_KEY_BYTES] = {0};` — An all-zero (low-order) peer key must be refused.
- `static void test_sha256_vectors(void) {` — FIPS 180-2 test vectors, one-shot and incremental (split mid-block).

## `test_db.c`
- `insert(db, id, (id % 2) + 1, 7, "x");` — Odd ids -> channel 2, even -> channel 1.
- `CHECK(got.count == 3 && got.ids[0] == 6 && got.ids[2] == 10);` — Newest 3, ascending.
- `insert(db, 2, 1, 1, "from me");` — Own messages never count as unread.
- `CHECK(db_set_last_read(db, 1, 0) == ERR_OK);` — Never moves backwards.
- `static void test_dm_channels_roundtrip(void) {` — A DM row has no name and remembers its peer; unread counting is shared.
- `CHECK(db_upsert_dm(db, 7, 2) == ERR_OK);` — Re-announced: still one row.
- `CHECK(got.dm_peer[0] == 2 && got.name_len[0] == 0 && got.unread[0] == 1);` — ORDER BY name: the DM's empty name sorts first.
- `static void test_session_roundtrip_and_pin(void) {` — Session tokens live in the keychain; the file keeps only the legacy token (until traded for a password) and the pinned hub identity.
- `s.has_legacy_token = false;` — Saving without the legacy token clears it (it was used); saving without an identity never unpins the hub by accident.
- `CHECK(db_forget_hub_identity(db) == ERR_OK);` — --forget-hub-key.
- `DbProfile stale = {.user_id = 7, .revision = 2};` — A late bootstrap copy.
- `CHECK(db_upsert_user(db, 7, str_from_cstr("bob")) == ERR_OK);` — Must keep the profile.
- `p.revision = 0;` — Revisions start at 1.
- `CHECK(db == NULL);` — Ownership moved to the store.
- `CHECK(store_request_page(store, 77, 3, DB_PAGE_LATEST, 0, 100, 0) == ERR_OK);` — A read queued after the writes must see all of them.
- `store_stop(&store);` — Must flush everything before returning.
- `CHECK(db_open(path, &db) == ERR_OK);` — Persisted across reopen.
- `DbMessage msg = make_msg(1, 1, 2, "");` — File-only message: empty body.
- `DbMessage empty = make_msg(2, 1, 2, "");` — No body and no file: refused.
- `bad.has_attachment = true;` — Attachment with an invalid (empty) name.
- `typedef struct {` — --- Emotes and reactions (Part 4) ---------------------------------------------
- `react(db, 10, 3, "heart", false, 5);` — An older copy (backfill after live) must not undo a newer change.
- `react(db, 11, 3, "party_parrot", false, 7);` — A newer removal applies; the reaction leaves the summary.
- `Channels channels = {0};` — The channel row reports the highest seq seen (the sync watermark).
- `CHECK(db_upsert_emote(db, &e) == ERR_OK);` — Bootstrap repeats on every login.
- `bad.name = str_from_cstr("smile");` — A standard emoji name is never an emote.
- `DbMessage bad = make_msg(1, 1, 1, "\xC0\xAF");` — Invalid UTF-8 never reaches disk.
- `DbMessage root = make_msg(100, 10, 1, "original secret alpha");` — Root message + 1 hidden reply + 1 broadcast reply.
- `MsgList main_page = {0};` — Main channel page shows root + broadcast reply (skips thread-only r1) and tracks reply_count=2.
- `MsgList replies = {0};` — Thread replies load root + replies in ascending order [100, 101, 102].
- `MsgList threads = {0};` — Threads view lists root 100 for both alice and bob.
- `bool updated = false;` — Non-author edit/delete MUST be rejected.
- `CHECK(db_edit_message(db, 100, 1, str_from_cstr("edited gamma"), 5555, &updated) == ERR_OK &&...` — Author edit updates body + edited_at_ms AND updates FTS5 immediately.
- `CHECK(db_delete_message(db, 102, 1, &updated) == ERR_OK && updated);` — Author delete purges body & FTS5 immediately and decrements parent reply_count.
- `CHECK(db_save_draft(db, 10, 0, str_from_cstr("wip channel draft"), 1000) == ERR_OK);` — Persistent drafts (channel + thread) survive load and delete on empty save.
- `DbOutboxItem o1 = {.channel_id = 10, .client_nonce = 501, .msg_kind = 0, .body = str_from_cst...` — Offline outbox FIFO order + removal.
- `static void test_moderation_warnings_roundtrip_and_cap(void) {` — Verifies client `moderation_warnings` round-trip, validation, deletion, and the `DB_MAX_MOD_WARNINGS` trim cap.

## `test_db_crypt.c`
- `#define MARKER "zebra-plaintext-marker"` — Part 10: the local cache is encrypted at rest. These tests open real files through the encrypting VFS and then inspect the raw bytes on disk.
- `static bool file_contains(const char *path, const char *needle) {` — Whether `needle` occurs anywhere in the file (false if it does not exist).
- `fill_history(db, 1, 3000);` — Enough pages to cross a WAL checkpoint.
- `CHECK(!file_contains(t.wal, MARKER));` — While open the newest pages sit in the WAL: it must be sealed too.
- `CHECK(db_open(t.path, &db) != ERR_OK);` — A plaintext open sees noise, not a database.
- `flip_byte(t.path, 4096L * 3L + 100L);` — Somewhere in page 4.
- `int count = 0;` — Page 1 is intact so the open may succeed; reading the page may not.
- `CHECK(file_contains(t.path, MARKER));` — Pre-Part-10 files are plaintext.
- `CHECK(hits == 1);` — The FTS index was rebuilt from migrated history.
- `static void test_generation_orders_copies(void) {` — A new file is never older; an existing one is older exactly when its generation is below the expected one, and the generation survives a reopen.
- `CHECK(hits.count == 2 && hits.ids[0] == 2 && hits.ids[1] == 1);` — Newest first.
- `hits = search(db, "laz", ERR_OK);` — Prefix on the last word.
- `hits = search(db, "creme brulee", ERR_OK);` — Diacritics folded.
- `hits = search(db, "fox OR dog", ERR_OK);` — Operators and quotes are plain words, never FTS syntax.
- `CHECK(db_delete_channel(db, 1) == ERR_OK);` — Deleting a channel empties its share of the index.
- `key.iteration = 4;` — Older copy: must not move the chain backwards.
- `for (uint32_t e = 1; e <= DB_SENDER_KEEP_EPOCHS + 2u; e++) {` — Only the newest DB_SENDER_KEEP_EPOCHS epochs survive.
- `static void test_wal_replay_after_crash(void) {` — A crash leaves committed pages only in the WAL. Copying the files while the writer is still open simulates that: the copy must replay the WAL (SQLite re-verifies its frame checksums over the decrypted pages).

## `test_device_sync.c`
- **File overview:** Part 15 unit tests: multi-device E2EE key sync (crypto/device_link.h). SAS pairing between a new and a signed-in device, the commitment that stops a relay from choosing its key last, and recovery-key backups.
- `static void pair(uint64_t link_id, DeviceLink *fresh, DeviceLink *existing) {` — The honest exchange: REQUEST -> OFFER -> REVEAL -> both show the SAS.
- `payload[DLINK_PAYLOAD_BYTES / 2u] ^= 0x01u;` — A flipped bit, or a cut payload, is refused.
- `uint8_t commitment[DLINK_KEY_BYTES];` — A relay that answers with a key other than the committed one is caught.
- `DeviceLink fresh2 = {0};` — A relay that runs two honest-looking sessions (one per side) gets two different codes, which the person sees do not match.
- `E2eeIdentity identity = {0};` — A payload sealed in one session does not open in another.
- `CHECK(dlink_on_offer(&fresh3, offer_pk, reveal_pk) == ERR_INVALID_ARG);` — Out-of-order and repeated steps are refused.
- `CHECK(dlink_on_offer(&fresh3, offer_pk, reveal_pk) == ERR_INVALID_ARG);` — Already has a peer.
- `CHECK(dlink_on_reveal(&fresh3, reveal_pk) == ERR_INVALID_ARG);` — Not the responder.
- `CHECK(dlink_request_begin(0, &fresh, commitment) == ERR_INVALID_ARG);` — Link id 0 is reserved.
- `CHECK(dlink_seal_identity(&unpaired, &identity, payload) != ERR_OK);` — No session yet.
- `char typed[64];` — Lower case and spaces are fine; missing or foreign characters are not.
- `char lowered[DLINK_RECOVERY_KEY_CHARS];` — Typed in lower case, it still opens.
- `char wrong[DLINK_RECOVERY_KEY_CHARS];` — The wrong key, a damaged blob, or a malformed key are refused.

## `test_directory.c`
- `CHECK(dir_upsert_user(&dir, 20, str_from_cstr("bob"), PROTO_PRESENCE_ONLINE) == ERR_OK);` — Presence update.
- `CHECK(dir_upsert_channel(&dir, 5, str_from_cstr("random"), &ch) == ERR_OK);` — Re-announcing a channel must not reset its counters or sync state.
- `CHECK(dir_upsert_channel(&dir, 5, str_from_cstr("aaa"), &ch) == ERR_OK);` — Rename re-sorts.
- `CHECK(dir_channel_index(&dir, 7) == 0);` — DMs sort before named channels.
- `CHECK(dir_upsert_dm(&dir, 7, 42, &ch) == ERR_OK && ch->unread_count == 3 && dir.channel_count...` — Re-announcing keeps the counters.
- `CHECK(dir_upsert_dm(&dir, 1, 42, NULL) == ERR_INVALID_ARG);` — A channel and a DM never turn into each other.
- `CHECK(dir_add_member(&dir, 2, 7) == ERR_OK);` — Duplicate ignored.
- `static void test_profiles_and_change_flags(void) {` — Profiles apply only forward, and report what changed so the app refetches an avatar only when its digest changed.
- `CHECK(strcmp(dir_user_label(alice), "alice") == 0);` — No display name yet.
- `p = profile_of(5, 3, "Stale", 0x33);` — Older revision: ignored.
- `CHECK(dir_upsert_user(&dir, 5, str_from_cstr("alice"), PROTO_PRESENCE_OFFLINE) == ERR_OK);` — A presence update keeps the profile.
- `p.avatar.large.size = 0;` — Invalid pair.

## `test_dnd_schedule.c`
- **File overview:** Part 15 unit tests: Do Not Disturb (snooze + quiet hours), "HH:MM" parsing, keyword alerts and the per-message notification decision (ui/model/personal/notify_rules.h).
- `CHECK(!dnd_quiet_hours_contain(780, 840, MIN_OF(12, 59)));` — 13:00-14:00: start inclusive, end exclusive.
- `uint16_t start = (uint16_t)MIN_OF(22, 0);` — 22:00-08:00 spans midnight.
- `CHECK(!dnd_quiet_hours_contain(600, 600, 600));` — Equal start and end is an empty window, never a whole day.
- `CHECK(!dnd_quiet_hours_contain(1440, 60, 30));` — Out-of-range input is never quiet (and never reads past a table).
- `dnd.snooze_until_ms = 5000;` — Snooze: active until the deadline, then over.
- `dnd.snooze_until_ms = 0;` — Quiet hours only when enabled.
- `CHECK(list.count == 3u);` — Trimmed, lowered, empties and duplicates dropped.
- `CHECK(!keyword_list_matches(&list, str_from_cstr("redeployed")));` — Word boundaries.
- `CHECK(!keyword_list_parse(str_make(many, n), &list));` — 17 keywords.
- `CHECK(!keyword_list_parse(str_from_cstr("bad\xff"), &list));` — Not UTF-8.
- `NotifyDecision d = notify_decide(&in);` — A plain channel message: default is mentions-only.
- `in.mention_hits = MENTION_HIT_DIRECT;` — A mention alerts with sound.
- `in = base_input();` — A DM alerts by default, without a mention.
- `in = base_input();` — "Every message" on a channel alerts but is not a mention.
- `in.level = NOTIFY_LEVEL_NOTHING;` — "Nothing" silences even a direct mention (it still counts).
- `in.mention_hits = MENTION_HIT_BROADCAST;` — @channel under "Nothing" is neither.
- `CHECK(!d.counts_as_mention && !d.should_alert);` — A muted channel ignores @channel.
- `CHECK(d.counts_as_mention && d.should_alert);` — Personal mentions break through a mute.
- `CHECK(d.counts_as_mention && !d.should_alert && !d.should_sound);` — DND: counted, silent.
- `CHECK(d.counts_as_mention && !d.should_alert);` — Already on screen.
- `CHECK(d.counts_as_mention && !d.should_alert);` — History being synced.

## `test_doc_keys.c`
- **File overview:** Part 16: document keys, key shares, sealed+signed doc ops and the sealed personal sidebar layout.
- `CHECK(doc_share_open(&g_bob, 2, &g_alice.pub, 1, 51, key.key_id, bytes_make(sealed, len), &go...` — Bound to the channel, the key id, the recipient and the sender.
- `other.doc_id = 78;` — Replayed into another document.
- `other.author_id = 3;` — Claimed by someone else.
- `static uint8_t forged[16384];` — A key holder who is not the author cannot forge the author's ops.
- `CHECK(doc_sidebar_open(&g_alice, 1, 6, bytes_make(sealed, len), out, sizeof(out), &out_len) !...` — Rollback.

## `test_e2ee.c`
- `static void test_rfc7748_x25519_vector(void) {` — 1. Official RFC 7748 Section 6.1 X25519 Test Vector
- `uint8_t zero_pk[32] = {0};` — Low-order / all-zero peer key must be rejected.
- `static void test_argon2id_vector(void) {` — 2. Argon2id v1.3 Key Stretching Test Vector (libsodium pwhash_argon2id)
- `uint8_t salt[E2EE_SALT_BYTES];` — Standard libsodium Argon2id13 vector: password = "^T5H$J?=Sg#pe!{", salt = 16 bytes, ops = 3, mem = 65536 (64 KiB) Verify exact match against reference crypto_pwhash_ALG_ARGON2ID13 output and RFC 9106-style deterministic key stretching properties.
- `CHECK(e2ee_argon2id_derive(bytes_make((const uint8_t *)pw, strlen(pw)), salt,` — Known-answer check against libsodium Argon2id13 (t=2, m=64 KiB, p=1):
- `salt[0] ^= 0x01u;` — Changing 1 bit in salt or passphrase changes the derived key completely.
- `uint8_t kat_salt[16];` — Independent RFC 9106 Argon2id v1.3 cross-implementation KAT (verified with OpenSSL 3): passphrase = "password", salt = 000102030405060708090a0b0c0d0e0f, t=1, m=8 KiB (8192 B), p=1.
- `static void test_xchacha20_poly1305_rfc_vector(void) {` — 3. Official IETF draft-irtf-cfrg-xchacha Section A.3.1 AEAD Test Vector
- `static void test_tamper_rejection(void) {` — 4. Exhaustive Bit-Flip Tamper Rejection (Ciphertext, Nonce, AAD, Signature)
- `for (size_t i = 0; i < ct_len; i++) {` — Flip every single bit of ciphertext + Poly1305 tag: 100% must fail.
- `for (size_t i = 0; i < sizeof(nonce); i++) {` — Flip every single bit of the 192-bit nonce: 100% must fail.
- `for (size_t i = 0; i < sizeof(aad); i++) {` — Flip every single bit of AAD (channel_id || sender_id || message_id || timestamp): 100% must fail.
- `E2eeIdentity alice, bob;` — High-level DM envelope tamper (channel swap, sender spoof, signature flip, replay).
- `uint64_t got_mid = 0;` — Valid open succeeds.
- `CHECK(e2ee_dm_open(&alice.pub, key_b, 101u, 1u, bytes_make(env, env_len),` — Wrong channel_id or spoofed sender_id fails.
- `CHECK(e2ee_dm_open(&bob.pub, key_b, 100u, 1u, bytes_make(env, env_len),` — Wrong Ed25519 sender key fails signature check.
- `for (size_t i = 0; i < env_len; i++) {` — Flip every byte of the envelope: 100% must fail.
- `static void test_identity_seal_and_safety_numbers(void) {` — 5. Device Identity At-Rest Sealing, Safety Numbers & Encrypted Files
- `E2eePublicBundle bad = orig.pub;` — Tampered public bundle fails verification.
- `ByteSlice wrong = bytes_make((const uint8_t *)"wrong-passphrase", 16);` — Wrong passphrase or tampered sealed blob must fail.
- `E2eeIdentity peer;` — Safety number symmetry.
- `CHECK(strlen(sn_ab) == 71u);` — 12 * 5 digits + 11 spaces.
- `size_t plain_len = 150000u;` — Multi-chunk file (> 2 * 64 KiB) to exercise streaming secretstream chunks.
- `cipher[cipher_len / 2u] ^= 0x80u;` — Bit flip, truncation, and wrong key must fail.
- `Attachment att = {0};` — Test inner DM payload encode/decode with encrypted attachment.
- `static void test_tofu_pinning_and_wire_packets(void) {` — 6. TOFU Pinning (Directory) & v9 Wire Packets Round-Trip
- `CHECK(dir_set_e2ee_key(&dir, 7u, &id1.pub, &changed) == ERR_OK);` — First valid key is pinned automatically (TOFU).
- `CHECK(dir_set_e2ee_key(&dir, 7u, &id2.pub, &changed) == ERR_OK);` — Key substitution triggers unmistakable warning flag (pin stays old key).
- `CHECK(dir_trust_e2ee_key(&dir, 7u) == ERR_OK);` — Explicit trust clears warning and updates pin.
- `uint8_t wire[PROTO_MAX_PACKET_BYTES];` — Wire round-trip for PACKET_PUBLISH_IDENTITY, PACKET_IDENTITY_KEY, PACKET_SEND_E2EE, PACKET_E2EE_MESSAGE.
- `DbContext *db = NULL;` — Local DB v7 persistence of TOFU peer identity & encrypted attachment metadata.
- `uint8_t dec[E2EE_MAX_INNER_PAYLOAD];` — Valid open succeeds and decodes inner target + text.
- `CHECK(e2ee_dm_open_v2(&alice.pub, k_ba, 42u, 1u, E2EE_MSG_EDIT, 778u,` — Wrong target_message_id, wrong kind, or wrong author MUST fail AEAD/signature check.
- `uint8_t inner[E2EE_MAX_INNER_PAYLOAD];` — 1. DM top-level POST with both text and attachment.
- `E2eePayloadInput thread_in = {` — 2. DM thread reply with both text, attachment, parent_id, and broadcast_to_channel.
- `SkChain tx = {0};` — 3. Group Sender Keys thread reply with text + attachment.

## `test_emoji_search.c`
- **File overview:** :shortcode: autocomplete: ranking, custom emotes and when it triggers.
- `bool seen_substring = false;` — Every prefix match comes before every substring match.
- `CHECK(emoji_search(str_from_cstr("PARROT"), custom, 2, out, 64) >= 1);` — Case-insensitive; caps respected.
- `text = str_from_cstr(":ta tail");` — Cursor in the middle of the text.
- `CHECK(!emote_name_is_valid(str_from_cstr("smile")));` — Standard shortcode.

## `test_emote_table.c`
- **File overview:** Custom emote registry: name lookup, refusal of duplicates and invalid names, texture budget eviction and animation timing.
- `CHECK(emote_table_add(&t, 1, str_from_cstr("party_parrot"), sha, 1000, 5) == ERR_OK);` — Repeat.
- `size_t one = 64u * 64u * 4u;` — One still frame.
- `CHECK(g_freed == 1);` — Over budget: the least recently drawn (a2) goes, a1 (drawn now) stays.

## `test_federation_sig.c`
- **File overview:** Part 16: hub-to-hub envelopes: Ed25519 signatures by the pinned hub key, receiver binding, replay and clock checks, and strict body parsing.
- `static uint8_t g_a_pk[32], g_a_sk[64];` — Hub A.
- `static uint8_t g_b_pk[32], g_b_sk[64];` — Hub B.
- `static uint8_t g_c_pk[32], g_c_sk[64];` — Hub C: not pinned by anyone here.
- `for (size_t i = 0; i < g_len; i++) {` — Every single-bit flip anywhere is refused.
- `FedEnvelope forged = env;` — Hub C signs as itself but claims to be A: A's pinned key does not match.
- `memcpy(forged.from_hub, g_c_pk, 32);` — Envelopes from C (honestly labelled) are refused where A is pinned.
- `CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);` — A's envelope for B cannot be replayed at C, nor reflected back to A.
- `CHECK(open_at_b(20, &got) == ERR_INTEGRITY);` — Replayed.
- `env.body.hello.label = str_from_cstr("Hub_A");` — Uppercase and '_' are not labels.
- `env.body.user.name = str_from_cstr("bob@elsewhere");` — Remote names never travel.
- `env = base(FED_MESSAGE, 0);` — Seq 0 is never valid.

## `test_ff_lazy.c`
- **File overview:** Part 22: FFmpeg loaded on first use. This test links clack_ffmpeg_lazy (CMake property CLACK_FFMPEG_LAZY), exactly like the desktop client: nothing of FFmpeg is loaded at start, media_init does not load it, and the first decode does, after which decoding behaves as with direct links.
- `media_init();` — Only records the log level.

## `test_group_media_crypto.c`
- `const uint8_t payload[] = "opus-frame-hello-huddle";` — Peer 0 seals an audio frame and a screen-share frame; peers 1..5 open them.
- `CHECK_ERR(group_media_crypto_open(peers[r], bytes_make(dg, dg_len),` — Replay of seq 1 must be rejected!
- `uint8_t dg2[MEDIA_CRYPTO_MAX_DATAGRAM];` — Tampering with header flags (bound as AAD) must fail authentication.
- `for (uint32_t s = 0; s < 3; s++) {` — Initial epoch 1 shared among 0, 1, 2.
- `uint8_t old_sealed[GROUP_MEDIA_SEALED_KEY_BYTES];` — Save epoch 1 sealed key from peer 0 to test downgrade rejection later.
- `group_media_crypto_remove_peer(peers[0], ids[2]);` — Peer 2 leaves! Peer 0 & 1 remove peer 2 and rotate to epoch 2.
- `CHECK_ERR(group_media_crypto_install_peer_key(peers[1], ids[0], pubs[0], old_sealed), ERR_CRY...` — Downgrade to epoch 1 must be refused.
- `const uint8_t msg[] = "after-leave-secret";` — Peer 0 seals an epoch 2 packet. Peer 1 opens it; departed Peer 2 CANNOT!
- `CHECK_ERR(group_media_crypto_open(peers[2], bytes_make(dg, dg_len),` — Departed Peer 2 still holds epoch 1 -> rejected!
- `uint8_t rogue[MEDIA_CRYPTO_MAX_DATAGRAM];` — Departed Peer 2 sends a packet -> Peer 0 removed Peer 2 -> rejected!
- `Packet p = {0};` — PACKET_HUDDLE_START round-trip
- `memset(&p, 0, sizeof(p));` — PACKET_HUDDLE_STATE bidirectional + invalid flag rejection
- `p.data.huddle_state.state_flags = 0x80u;` — Unknown flag bit.
- `memset(&p, 0, sizeof(p));` — PACKET_HUDDLE_PARTICIPANTS round-trip with 3 members

## `test_captions.c`
- **File overview:** The helper runner (large data both ways, truncation, exit codes, timeout, cancel), program lookup, transcript clean-up, and how the engine cuts speech into clips. Shell scripts stand in for `whisper-cli`.
- `strcmp(result.text, "80044") == 0` — The script answers with the size of the WAV it got: 125 frames of 640 bytes and a 44-byte header. This shows where a clip was cut.
- `write_program("whisper", "exec sleep 30", program, sizeof(program));` — Destroying the engine must not wait for a stuck run. Also overfills the clip queue and the speaker slots.

## `test_huddle_media.c`
- **File overview:** Three `HuddleMedia` peers without network or hardware: two people heard at once, the active speaker, camera and screen frames, stale pictures, broken packets, rate-limited keyframe requests, a removed peer, and the starter's key surviving the hub's id.

## `test_i18n.c`
- **File overview:** Part 22: message catalogs are files on disk, so they are hostile input.
- `i18n_set_active(cat);` — Takes ownership.
- `expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"%u members\":\"%s Mitglieder...` — A translation that changes printf conversions would reach snprintf.
- `expect_refused("{\"_meta\":{\"language\":\"../etc\"},\"messages\":{}}");` — Language tags become file names.
- `expect_refused("{\"_meta\":{\"language\":\"de\"},\"messages\":{\"Save\":\"Spei\\u0007chern\"}...` — Control characters, non-strings, duplicates, missing sections.
- `static void test_shipped_locales(void) {` — Every shipped catalog parses, and covers exactly en.json's msgids.

## `test_input_edit.c`
- `static InputEdit g_edit;` — Large struct: keep it off the stack.
- `#define FAMILY "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"` — Family (man ZWJ woman ZWJ girl) and a flag: one cluster each.
- `CHECK(input_edit_move_left(&g_edit) && g_edit.cursor == g_edit.len - 8);` — Whole skin-toned thumb.
- `CHECK(input_edit_move_left(&g_edit) && g_edit.cursor == 1 + 18);` — Whole flag.
- `CHECK(input_edit_backspace(&g_edit));` — Whole family.
- `CHECK(input_edit_insert(&g_edit, str_from_cstr("ab\xE2\x80\xAE" "cd\xE2\x81\xA6!")));` — U+202E (RIGHT-TO-LEFT OVERRIDE) and U+2066 (LRI) would reorder text.
- `CHECK(input_edit_delete_range(&g_edit, 1, 1000));` — Clamped to the text.
- `CHECK(input_edit_insert(&g_edit, str_from_cstr("a\xC3\xA1\xF0\x9F\x98\x80")));` — a á 😀
- `CHECK(input_edit_move_left(&g_edit) && g_edit.cursor == 3);` — Skips whole emoji.
- `CHECK(input_edit_backspace(&g_edit));` — Removes 'á' (2 bytes).
- `CHECK(input_edit_delete(&g_edit));` — Removes the emoji.
- `CHECK(!input_edit_insert(&g_edit, str_make("\xC0\xAF", 2)));` — Invalid UTF-8.
- `CHECK(!input_edit_insert(&g_edit, str_from_cstr("\xF0\x9F\x98\x80")));` — One byte of room left: a 4-byte emoji must not be split.
- `CHECK(input_edit_move_right(&g_edit) && g_edit.cursor == 11 && g_edit.anchor == 11);` — A plain arrow collapses to the side it points to.
- `input_edit_select_range(&g_edit, 4, 4);` — Extending back over the anchor flips the direction.
- `input_edit_select_range(&g_edit, 4, 9);` — Invalid input is rejected and keeps the selection.
- `CHECK(input_edit_insert(&g_edit, str_from_cstr("\x01")));` — Input that sanitizes to nothing still removes the selection.
- `input_edit_insert(&g_edit, str_from_cstr("\xC3\xA9t\xC3\xA9"));` — "été": 5 bytes.
- `input_edit_select_range(&g_edit, 1, 99);` — Mid code point, past the end.
- `CHECK(input_edit_move_up(&g_edit));` — Move up from col 10 on line 2 -> clamps to col 6 on line 1 ("second").
- `CHECK(input_edit_move_up(&g_edit));` — Move up again -> col 6 on line 0 ("first ").
- `CHECK(!input_edit_move_up(&g_edit));` — Already on top line.
- `CHECK(input_edit_move_home(&g_edit) && g_edit.cursor == 0u);` — Home/End stay on current line in multi-line mode.
- `CHECK(input_edit_select_down(&g_edit));` — Shift+Down extends selection across lines.
- `CHECK(selection_is(10u, 17u));` — "\nsecond"
- `input_edit_clear(&g_edit);` — Shift+Enter inserts newline; trimmed strips leading/trailing newlines.

## `test_invite_codes.c`
- **File overview:** Part 13: invite codes. Storage (hash only, atomic use counting, expiry, revocation), the operator tools (safe while a hub has the database open), and their wire format (REGISTER's invite, INVITE_LINK packets).
- `CHECK(memcmp(a, b, sizeof(a)) == 0);` — Deterministic: looked up by hash.
- `CHECK(memcmp(a, reset, sizeof(a)) != 0);` — Domain-separated from reset codes.
- `CHECK(sdb_redeem_invite(db, hash, 0, NOW_MS, &ok) == ERR_OK && !ok);` — Max uses reached.
- `uint8_t unlimited[SDB_INVITE_HASH_BYTES];` — Unlimited (0) never runs out.
- `uint8_t unknown[SDB_INVITE_HASH_BYTES];` — Unknown codes are simply not found.
- `CHECK(sdb_redeem_invite(db, day, 0, expires + 1, &ok) == ERR_OK && !ok);` — Expired.
- `bool found = false;` — Only its creator (or the operator, creator 0) may revoke it.
- `CHECK(sdb_redeem_invite(db, day, 0, NOW_MS, &ok) == ERR_OK && !ok);` — Revoked.
- `ServerDb *live = NULL;` — A "running hub" holds the database open meanwhile.
- `CHECK(memcmp(code, second, RESET_CODE_CHARS) != 0);` — Fresh randomness each time.
- `FILE *f = fopen(db_path, "rb");` — The code is never stored: only its hash is in the file.
- `char typed[64];` — Revoke as typed by a person: lower case, dashes, spaces.
- `uint8_t hash[SDB_INVITE_HASH_BYTES];` — The live connection sees the revocation at once.
- `size_t at = 0;` — A code outside the alphabet ('I', 'L', 'O', 'U') is refused on decode.
- `Packet create = {0};` — Create limits are checked before anything is sent.
- `Packet link = {0};` — INVITE_LINK carries the code only when has_code is set.
- `for (size_t cut = 0; cut < len; cut++) {` — Truncations of every length are rejected, never over-read.
- `CHECK(proto_error_to_err(PROTO_ERR_INVALID_INVITE) == ERR_INVALID_INVITE);` — Errors map both ways.

## `test_jitter.c`
- `#define SIM_FRAMES      500u` — 10 seconds of 20 ms speech frames.
- `static uint32_t prng_next(uint32_t *state) {` — Deterministic xorshift32 for repeatable network degradation tests.
- `CHECK(jitter_push(&jb, 3, 60, p3, sizeof(p3), 65) == ERR_OK);` — Deliver out of order: 3, 1, 2, duplicate 2.
- `jitter_reset(&jb);` — Note: first seen seq was 3, so playout starts at 3; test normal in-window reorder:
- `static void test_degraded_network_opus_plc(void) {` — Part 6 Network Degradation Test: Simulates 8% packet loss and 0..150 ms random jitter (with reordering) across 500 real Opus-encoded 20 ms frames (10 seconds of 440 Hz tone). Verifies the adaptive jitter buffer + Opus PLC remain stable, bounded in latency, and produce continuous non-silent audio without crashing or drifting.
- `if ((prng_next(&rng) % 100u) < 8u) {` — Simulate 8% packet loss.
- `int64_t jitter_delay = (int64_t)(prng_next(&rng) % 151u);` — Simulate 0..150 ms jitter.
- `CHECK(frames_played >= 350u);` — Majority of frames decoded cleanly.
- `CHECK(plc_frames > 0u);` — PLC engaged for lost packets.
- `CHECK(st.target_delay_ms > JITTER_MIN_DELAY_MS);` — Adapted upward for 150ms jitter.
- `CHECK(st.target_delay_ms <= JITTER_MAX_DELAY_MS);` — Bounded latency (no drift).
- `CHECK(total_energy > 1000.0);` — Intelligible continuous tone output.
- `for (uint64_t u = 1; u <= 6; u++) {` — Push 3 frames for 6 concurrent huddle streams.
- `uint8_t out[32];` — Pop frames from stream 3.
- `multi_jitter_set_level(pool, 2, 0.20f, 1000);` — Active speaker switching with hold hysteresis.
- `multi_jitter_set_level(pool, 5, 0.60f, 1200);` — During hold window, stream 5 speaking louder doesn't flicker immediately.
- `multi_jitter_set_level(pool, 5, 0.60f, 1700);` — After hold expires, active speaker switches cleanly to stream 5.
- `multi_jitter_remove(pool, 5);` — Removing active speaker clears it immediately.

## `test_keychain.c`
- **File overview:** The OS keychain wrapper (Part 5; Windows Credential Manager and Linux Secret Service in Part 17): a round trip under a throwaway account name. Skipped (passes) where no keychain is available (a Linux session without a Secret Service), or with CLACK_SKIP_KEYCHAIN=1 when the keychain is locked or must not be touched (macOS asks for permission on first use).
- `static void test_keychain_rejects_bad_args(void) {` — Argument checks run before any keychain access, so they need none.
- `fprintf(stderr, "  (no keychain: skipped)\n");` — Memory-only sessions: every call must refuse, never pretend to store.
- `secret[0] ^= 0xFF;` — Saving again replaces the item.
- `CHECK(keychain_load(TEST_SERVICE, key, out, 8, &len) != ERR_OK);` — Too small: never truncated.
- `CHECK(keychain_delete(TEST_SERVICE, key) == ERR_OK);` — Deleting nothing is not an error.

## `test_lists_table.c`
- **File overview:** Part 16: the list table (LWW CRDT with typed columns), its view, and the channel bookmarks bar.
- `static bool share(const Op *op) {` — Builds nothing itself: applies an op made by `from` to both tables.
- `Op op = {0};` — A builder refuses a value its column rejects; a crafted op is dropped.
- `static void test_concurrent_writes_converge(void) {` — Last writer wins whatever order the two writes arrive in.
- `const char *winner = list_cell_value(&g_a, row, column);` — Re-applying an old write changes nothing.
- `CHECK(n == 4 && out[0] == 1 && out[1] == 0 && out[2] == 3 && out[3] == 2);` — 9, 10, 100, empty last.
- `CHECK(n == 4 && out[0] == 1 && out[1] == 0 && out[2] == 3 && out[3] == 2);` — Case-insensitive.
- `Op op = {0};` — A deleted row leaves the view.
- `bad[0] = 9;` — Unknown version.

## `test_media_crypto.c`
- `uint8_t bad_aad[MEDIA_CRYPTO_MAX_DATAGRAM];` — Flip header flag (AAD tampering).
- `uint8_t bad_ct[MEDIA_CRYPTO_MAX_DATAGRAM];` — Flip ciphertext byte.
- `uint8_t bad_id[MEDIA_CRYPTO_MAX_DATAGRAM];` — Wrong call_id.
- `CHECK(media_crypto_open(bob, bytes_make(wire, MEDIA_CRYPTO_OVERHEAD - 1), NULL, NULL,` — Truncated packet.
- `CHECK(media_crypto_open(bob, bytes_make(wire, wire_len), NULL, NULL,` — Original untouched packet still succeeds (failed attempts must not advance replay window).
- `CHECK(media_crypto_open(bob, bytes_make(pkts[2], lens[2]), NULL, NULL, out, sizeof(out), &out...` — Out-of-order delivery within 64-packet window succeeds.
- `CHECK(media_crypto_open(bob, bytes_make(pkts[1], lens[1]), NULL, NULL, out, sizeof(out), &out...` — Replay of already-accepted packet is rejected.
- `CHECK(media_crypto_open(bob, bytes_make(pkts[69], lens[69]), NULL, NULL, out, sizeof(out), &o...` — Jump ahead past 64 packets -> seq 4 falls outside window and must be rejected.
- `CHECK(media_crypto_open(bob, bytes_make(pkts[59], lens[59]), NULL, NULL, out, sizeof(out), &o...` — Packet inside window (69 - 10 = 59) still accepted once, then rejected on replay.

## `test_media_decode.c`
- **File overview:** Decoder robustness tests (Part 3): every fixture decodes, and corrupted, truncated or oversized variants of each one fail with an ErrCode. Run under ASan/UBSan, so any out-of-bounds access in our wrappers (or in FFmpeg on these inputs) aborts the test.
- `bool has_picture;` — Expect a thumbnail.
- `static void exercise_decoders(ByteSlice data) {` — Runs every decoder entry point; only the absence of crashes and leaks is checked (the sanitizers do that), plus sane output when one succeeds.
- `CHECK(image.width == 32 && image.height == 24);` — Aspect kept.
- `MediaImage image = {0};` — Claims 100000 x 100000 (10 gigapixels). Allocating that would abort under ASan, so reaching the checks proves nothing was allocated.
- `size_t step = (len / 40u > 0) ? len / 40u : 1u;` — Every short prefix, then about 40 cuts spread over the file.
- `uint8_t *prefix = malloc(cut);` — A fresh copy of exactly `cut` bytes, so ASan sees reads past it.
- `uint8_t seed[randombytes_SEEDBYTES] = {0};` — Deterministic seed per (fixture, round): failures reproduce.
- `static ErrCode decode_emote_fixture(const char *name, MediaEmote *out) {` — --- Custom emotes (Part 4) -----------------------------------------------------
- `static ErrCode decode_emote_fixture(const char *name, MediaEmote *out) {` — Decodes a fixture as an emote at 64 px frames.
- `CHECK(anim.delays_ms[f] >= 20 && anim.delays_ms[f] <= 10000);` — Clamped.
- `size_t last = (size_t)anim.frame_px * anim.frame_count * anim.frame_px * 4u - 1u;` — The strip is frame_count squares side by side; its last pixel is in bounds.
- `CHECK(decode_emote_fixture("emote_big.png", &out) == ERR_TOO_LARGE && out.pixels == NULL);` — 200 x 200 is over EMOTE_MAX_SIDE, 80 frames over EMOTE_MAX_FRAMES. The reject reason says exactly which limit, for the "Add emote" dialog.
- `CHECK(decode_emote_fixture("bomb.png", &out) != ERR_OK && out.pixels == NULL);` — The decompression bomb claims 100000 x 100000: refused before decoding.
- `static uint8_t big[EMOTE_MAX_BYTES + 1u];` — Too many bytes is refused without looking inside.
- `typedef struct {` — --- Preparing a picked image as an emote -----------------------------------
- `uint8_t *bytes;` — bigbuf.
- `MediaEmote decoded;` — As every receiving client decodes it.
- `static bool png_size_is(const PreparedEmote *p, uint32_t w, uint32_t h) {` — PNG and APNG both start with the signature and an IHDR chunk.
- `static bool apng_control(const PreparedEmote *p, uint32_t *out_frames, uint32_t *out_plays) {` — The APNG animation control chunk: frame count and loop count (0 = forever).
- `CHECK(prepare_fixture("emote_source_photo.jpg", &p, &reject) == ERR_OK);` — A 1600 x 1200 photo becomes a 128 x 96 PNG (aspect kept).
- `CHECK(prepare_fixture("emote_big.png", &p, &reject) == ERR_OK && png_size_is(&p, 128, 128));` — 200 x 200 was refused before; now it is scaled to 128 x 128.
- `CHECK(prepare_fixture("tiny.jpg", &p, &reject) == ERR_OK && png_size_is(&p, 64, 48));` — Small pictures are never upscaled.
- `CHECK(prepare_fixture("emote_many.gif", &p, &reject) == ERR_OK);` — 80 frames of 40 ms: every other one kept, each shown 80 ms, same length.
- `CHECK(prepare_fixture("emote_source_long.gif", &p, &reject) == ERR_OK);` — 150 frames of 320 x 240 (684 KB): within every limit after preparing.
- `CHECK(prepare_fixture("emote_anim.gif", &p, &reject) == ERR_OK);` — A short animation keeps every frame and its timing.
- `CHECK(prepare_fixture("bomb.png", &p, &reject) != ERR_OK && p.bytes == NULL);` — The decompression bomb claims 100000 x 100000: refused before decoding.
- `#define EXIF_SECRET "GPS 37.7749N 122.4194W serial CAM-31337"` — --- Avatars (Part 5) ----------------------------------------------------------
- `static uint8_t *jpeg_with_exif(const uint8_t *jpeg, size_t len, size_t *out_len) {` — Inserts an APP1 "Exif" segment holding EXIF_SECRET right after the SOI marker, as a camera would.
- `size_t segment_len = 2u + 2u + payload_len;` — Marker, length field, payload.
- `CHECK(!bytes_contain(png, len, EXIF_SECRET));` — Only pixels survive.
- `MediaImage square = {0};` — The tagged file still decodes (the EXIF segment is well formed).
- `uint8_t *tone = NULL;` — Audio is not a picture, whatever it is called.
- `uint8_t *bomb = NULL;` — Dimensions are checked before any pixel buffer exists.
- `uint8_t pixels[16 * 16 * 4];` — A circle mask leaves corners transparent and the center opaque.
- `CHECK(media_sniff((ByteSlice){png, 3}) == ATTACH_KIND_FILE);` — Too short.
- `media_fit_size(64, 48, 400, &w, &h);` — Never upscales.
- `media_fit_size(16384, 1, 64, &w, &h);` — Never returns 0.
- `static void test_read_file_refuses_directories(void)` — Verifies `media_read_file` returns distinct error codes: `ERR_IO` for directories, `ERR_NOT_FOUND` for missing paths, `ERR_FRAME_EMPTY` for 0-byte files, `ERR_TOO_LARGE` above `max_bytes`, and `ERR_FORBIDDEN` for unreadable (`0000`) files (when not running as root).
- `static void test_cache_round_trip_and_integrity(char *dir) {` — Disk cache
- `CHECK(strstr(path, hex) != NULL);` — Named by digest, nothing else.

## `test_media_player.c`
- **File overview:** Streaming player tests (Part 3). SDL's "dummy" audio driver consumes samples in real time without a sound card, so the audio clock is exercised exactly as on a desktop.
- `static PlayRun run_until_settled(MediaPlayer *player, uint32_t timeout_ms) {` — Updates the player like the UI would (every ~5 ms) until it settles.
- `uint32_t sum = 0;` — Touch every byte of the Y plane: ASan checks the bounds.
- `CHECK(bytes == NULL);` — Ownership moved.
- `media_player_toggle_pause(player);` — Play again after the end: restarts from zero.
- `static void test_chunk_interleaved_video_keeps_moving(void) {` — Regression: containers that store audio in ~1 s chunks put many video packets ahead of the next audio packet. The player once discarded the pictures it decoded while reaching that audio, so only the first frame was ever shown while the sound played.
- `CHECK(run.frames >= 30);` — 2 s at 30 fps = 60 pictures; allow for the UI loop's own timing.
- `SDL_Delay(150);` — Paused from the start: time must not move.
- `media_player_seek(player, 999999);` — Clamped to the duration.
- `bytes[cut / 2u] ^= 0x5Au;` — And a corrupted byte mid-file.
- `media_player_close(&player);` — Races the decoder thread's start-up.

## `test_media_table.c`
- **File overview:** LRU texture table (Part 3 memory test): scrolling past 100 high-resolution images keeps texture memory within budget, and once they are off screen for a while every texture is released (memory back to the baseline).
- **File overview:** "Textures" here are real heap buffers of width * height * 4 bytes, freed by the callback, so ASan's leak checker also verifies the accounting.
- `memset(buffer, 0x7F, 64);` — Touch it like an upload would.
- `for (uint32_t top = 0; top + VISIBLE <= IMAGE_COUNT; top++) {` — One frame per scroll step; VISIBLE consecutive images on screen.
- `size_t bound = BUDGET + IMAGE_BYTES;` — On-screen textures are never evicted, so the bound is budget OR what is visible, whichever is larger (plus the one just added).
- `media_table_begin_frame(&table);` — Scroll away from the images and wait: everything is released.
- `CHECK(media_table_init(&table, 2u * IMAGE_BYTES, fake_free, &gpu) == ERR_OK);` — Budget for two images: the third evicts the least recently drawn.
- `CHECK(e[0]->texture == NULL && e[0]->state == MEDIA_ENTRY_NONE);` — Will be reloaded.
- `CHECK(a->texture != NULL && b->texture != NULL);` — Both on screen.
- `CHECK(media_table_get(&table, &extra) == NULL);` — All in flight.

## `test_mentions.c`
- **File overview:** Part 15 unit tests: @mention / #channel scanning, who a message reaches, composer autocomplete queries and fuzzy ranking (ui/model/text/mentions.h).
- `CHECK(span_is(&spans[2], MENTION_KIND_HERE, "here"));` — Trailing '.' is punctuation.
- `CHECK(mention_scan(str_from_cstr("mail ana@example.com"), spans, MENTION_MAX_SPANS) == 0u);` — An e-mail address and a lone sigil are not mentions.
- `size_t count = mention_scan(str_from_cstr("'@bob' then @carol-"), spans, MENTION_MAX_SPANS);` — Inside `code` nothing counts; after it, it does again.
- `count = mention_scan(str_from_cstr("(@j.doe_2-x)"), spans, MENTION_MAX_SPANS);` — Names keep their inner dots, dashes and underscores.
- `char long_name[64];` — Over-long names are ignored instead of truncated into someone else's.
- `CHECK(mention_scan(str_from_cstr("@a @b @c"), spans, 2u) == 2u);` — The output cap is honoured.
- `CHECK(mention_hits_self(str_from_cstr("see #ana"), &self) == MENTION_HIT_NONE);` — A channel link.
- `self.is_online = false;` — @here only reaches people who are around.
- `text = str_from_cstr("go to #");` — Just the sigil: an empty query lists everything.
- `text = str_from_cstr("a@b");` — Mid-word sigils and plain words are not queries.
- `text = str_from_cstr("@bo and more");` — The cursor need not be at the end.
- `CHECK(mention_fuzzy_score(str_from_cstr("AN"), str_from_cstr("ana")) == prefix_short);` — Case-insensitive.

## `test_message_window.c`
- `CHECK(put(&w, 10, MW_TRIM_OLDEST) == MW_INSERTED);` — Out-of-order arrival.
- `CHECK(str_equals(mw_msg_body(&w, &w.items[0]), str_from_cstr("message 10")));` — Strings are copied as ArenaSlices: the caller's buffer may go away.
- `CHECK(put(&w, 50, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);` — Would leave a gap below.
- `CHECK(put(&w, 500, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);` — Would leave a gap above.
- `CHECK(str_equals(mw_msg_body(&w, &w.items[0]), str_from_cstr("message 251")));` — Survivors' slices were moved to the other arena intact.
- `CHECK(put(&w, 2000, MW_TRIM_NEWEST) == MW_INSERTED);` — Older page arriving.
- `CHECK(put(&w, 9999, MW_TRIM_OLDEST) == MW_OUT_OF_RANGE);` — A live message newer than the window is now refused (it is in the DB).
- `mw_reset(&w, 2);` — Switching channels empties it.
- `mw_add_reaction(&w, 10, str_from_cstr("Bad Name"), 1, false);` — Invalid: ignored.
- `mw_add_reaction(&w, 99, str_from_cstr("heart"), 1, false);` — Not loaded: ignored.
- `CHECK(heart != NULL && heart->is_mine && w.items[0].height == 0.0f);` — Re-measured.
- `static void test_reaction_pool_reuse(void) {` — Part 22: reactions sit in a sparse pool; blocks are reused after a clear, after a trim drops their message, and all of them after a reset.
- `CHECK(w.reaction_blocks == NULL);` — Nothing allocated until a reaction.
- `CHECK(w.reaction_block_used == 2 && w.reaction_free_count == 0);` — Reused.
- `for (uint64_t id = 4; id <= 4000; id++) {` — Fill past capacity so trims drop reacted messages: the pool never holds more blocks than loaded messages.
- `ChatMessageInput p1 = {.author_id = 1, .author = str_from_cstr("alice"),` — Send two optimistic messages before server ACKs arrive.
- `CHECK(mw_last_id(&w) == 10);` — Confirmed watermark ignores pending items.
- `CHECK(put(&w, 11, MW_TRIM_OLDEST) == MW_INSERTED);` — A peer's confirmed message (id 11) arrives while ours are still in flight.
- `CHECK(mw_reconcile_ack(&w, 1001u, 12u, 2000));` — Reconcile first optimistic send -> authoritative id 12.
- `CHECK(put(&w, 12u, MW_TRIM_OLDEST) == MW_DUPLICATE);` — Echoed PACKET_MESSAGE for id 12 must deduplicate cleanly.
- `CHECK(put(&w, 13u, MW_TRIM_OLDEST) == MW_INSERTED);` — If PACKET_MESSAGE for id 13 arrives BEFORE ACK for nonce 1002, reconcile drops duplicate.
- `CHECK(mw_insert_pending(&w, 1003u, &p1) == MW_INSERTED);` — Pending send failure marks entry MSG_DELIVERY_FAILED.
- `CHECK(mw_insert(&w, &m, MW_TRIM_OLDEST) == MW_FAILED);` — id 0, empty body.

## `test_oidc_jwt.c`
- **File overview:** Part 21: OpenID Connect ID token verification (src/crypto/oidc_jwt.c). Tokens are built here with real keys (libsodium Ed25519; OpenSSL RSA and P-256 when the build has OpenSSL) and then bent in every way a forged or replayed token could be.
- `static void b64url(const uint8_t *in, size_t len, char *out, size_t cap) {` — --- encoding helpers -------------------------------------------------------
- `static void make_token(const char *header, const char *payload, Signer sign, const void *key,...` — header.payload.signature over the given JSON texts.
- `const char *aud;` — Raw JSON value.
- `const char *extra;` — Raw JSON members appended (",\"nbf\":1"), or "".
- `typedef struct {` — --- Ed25519 ----------------------------------------------------------------
- `Token bad = t;` — A changed signature byte.
- `char payload[1024];` — A payload swapped for another (sub changed), the old signature kept.
- `EdKey other = {0};` — Signed by another key.
- `n = snprintf(bad.text, sizeof(bad.text), "%s.x", t.text);` — Shape: four parts, empty, oversize.
- `c.iss = "https://idp.example.com/";` — Exact match only.
- `c.aud = "[\"someone-else\",\"clack-hub\"]";` — Several audiences without azp.
- `c.nonce = "n-0S6_WzA2Mk";` — A replayed token from another sign-in.
- `c.exp = NOW_S - 120;` — Expired beyond the leeway.
- `c.iat = NOW_S - 3600;` — Too old.
- `c.iat = NOW_S + 3600;` — From the future.
- `Token t = {0};` — A string "true" is not a verified email.
- `c = good_claims();` — Accepted variants: several audiences with azp, exp within the leeway.
- `make_token(ED_HEADER, "{\"iss\":\"https:` — Missing sub.
- `OidcExpect e = expect_default();` — A bad expectation is the caller's error, not an auth failure.
- `"{\"alg\":\"RS256\",\"kid\":\"k1\"}",` — Key type confusion: k1 is Ed25519.
- `"{\"alg\":\"EdDSA\",\"kid\":\"k9\"}",` — Unknown kid with a kid present.
- `make_token("{\"alg\":\"EdDSA\"}", payload, sign_ed25519, &k, &t);` — No kid works when exactly one key fits.
- `make_ed_token(&b, &c, &t);` — kid k1 -> b.
- `make_ed_token(&a, &c, &t);` — kid k1 but signed by a.
- `make_token("{\"alg\":\"EdDSA\"}", payload, sign_ed25519, &b, &t);` — Ambiguous without kid.
- `"{\"keys\":[{\"kty\":\"oct\",\"k\":\"c2VjcmV0\"}]}",` — HMAC secrets never.
- `"{\"keys\":[{\"kty\":\"OKP\",\"crv\":\"X25519\",\"x\":\"AAAA\"}]}",` — Not a signing curve.
- `"{\"keys\":[{\"kty\":\"OKP\",\"crv\":\"Ed25519\",\"x\":\"AAAA\"}]}",` — Short key.
- `"{\"keys\":[{\"kty\":\"RSA\",\"n\":\"AQAB\",\"e\":\"AQAB\"}]}",` — Tiny modulus.
- `EdKey k = {0};` — A JWK whose "alg" disagrees with its type is skipped, the rest kept.
- `oidc_jwks_free(&jwks);` — NULL-safe.
- `#ifdef CLACK_HAVE_OPENSSL` — --- RS256 / ES256 (OpenSSL) -------------------------------------------------
- `static bool sign_es256(const void *key, const uint8_t *msg, size_t len, uint8_t *sig, size_t...` — JWS ES256 signatures are r || s (64 bytes), not DER.
- `EVP_PKEY *pkey = NULL;` — EVP_EC_gen is a variadic macro that trips -Wstring-conversion.

## `test_os_notify.c`
- **File overview:** Part 17: what reaches an OS notification is safe. Banner text (hostile message content) is cleaned: valid UTF-8 only, no control or bidi-override characters, bounded, never an option. Helpers are started with an argv array and no shell: shell syntax in an argument arrives verbatim (POSIX; Windows uses Win32 APIs instead).
- `CHECK(strcmp(clean("--help", out, sizeof(out)), "\xE2\x80\x90-help") == 0);` — A leading '-' must not read as a helper option.
- `CHECK(strcmp(clean("a\xC2\x85" "b\xE2\x80\xAE" "c\xE2\x81\xA6" "d", out, sizeof(out)), "abcd"...` — C1 controls and bidi overrides / isolates are dropped; other non-ASCII text is kept.
- `CHECK(strcmp(clean("ok\xFF", out, sizeof(out)), "") == 0);` — Invalid UTF-8 gives nothing at all.
- `char small[6];` — Bounded, and never split inside a character.
- `notify_clean_banner_text(str_from_cstr("abc"), NULL, 0);` — No crash.
- `const char *same[] = {"test", "$(echo x); rm -rf /nonexistent", "=", "$(echo x); rm -rf /none...` — `test A = B` exits 0 only if A and B arrive as the same literal string. Through a shell, $(...) and ; would have been interpreted.
- `CHECK(plat_child_wait(&child) == 1);` — Not equal: nothing was expanded.
- `static void test_toast_xml_bounds(void) {` — The longest banner made only of `&`, the character that grows most, fits the toast buffer.
- `CHECK(err == ERR_UNAVAILABLE || plat_child_wait(&child) == 127);` — posix_spawnp reports a missing program either at once or as exit 127.

## `test_permalink.c`
- **File overview:** Part 14A: clack:// permalink parser. Every URI here is hostile input; the parser must accept exactly clack://<32 hex>/<id>/<id> and nothing else.
- `CHECK(parses("CLACK:` — Scheme is case-insensitive; uppercase hex is lowercased.
- `CHECK(parses("clack:` — INT64_MAX ids are the largest accepted.
- `"clack://" FP_HEX "/1/2/",` — Trailing slash.
- `"clack://" FP_HEX "/1/2/3",` — Extra segment.
- `"clack://" FP_HEX "/1/2?x=1",` — Query.
- `"clack://" FP_HEX "/1/2#frag",` — Fragment.
- `"clack://" FP_HEX "/1",` — Missing message.
- `"clack://" FP_HEX "//2",` — Empty id.
- `"clack://" FP_HEX "/0/2",` — Zero id.
- `"clack://" FP_HEX "/01/2",` — Leading zero.
- `"clack://" FP_HEX "/+1/2",` — Sign.
- `"clack://" FP_HEX "/1/9223372036854775808",` — INT64_MAX + 1.
- `"clack://" FP_HEX "/1/99999999999999999999",` — 20 digits.
- `"clack://" FP_HEX "/1/2 ",` — Whitespace.
- `"clack://" FP_HEX "/1%32/2",` — Percent-encoding.
- `"clack://0123456789abcdef0123456789abcde/1/2",` — 31 hex digits.
- `"clack://0123456789abcdef0123456789abcdef0/1/2",` — 33 hex digits.
- `"clack://0123456789abcdef0123456789abcdeg/1/2",` — Non-hex.
- `"clack://0123 4567 89ab cdef 0123 4567 89ab cdef/1/2",` — Display form.
- `static const char with_nul[] = "clack:` — An embedded NUL must not truncate validation.
- `CHECK(permalink_format(str_from_cstr(FP_HEX), (uint64_t)INT64_MAX, (uint64_t)INT64_MAX, buf,...` — Worst-case URI fits the advertised maximum exactly.

## `test_platform_net.c`
- **File overview:** Part 17: the socket layer (platform/plat_net.h) behaves the same on POSIX and Windows: the self-wake channel, a loopback TCP round trip with non-blocking connect / accept / send2 / recv, and errno on would-block.
- `plat_wake_signal(wr);` — Never blocks, even when the channel is full.
- `CHECK(readable(server, 2000) && plat_recv(server, buf, sizeof(buf)) == 0);` — Orderly EOF.

## `test_platform_udp.c`
- `if (any.family == AF_INET6 && plat_udp_open(PLAT_UDP_LOOPBACK_V6, 0, &v6) == ERR_OK) {` — Containers often have no IPv6; the IPv4 half still runs.

## `test_platform_paths.c`
- **File overview:** Part 17: the platform layer's pure rules (per-user directories, UTC offsets, clack:// registration strings) for every OS, plus a file-system round trip through plat_fs on whichever OS runs the test.
- `static bool test_fits(int written, size_t cap) {` — snprintf result check: a cut-short path would point somewhere else.
- `env.xdg_data_home = "relative/share";` — The XDG spec: relative values are invalid and must be ignored.
- `local = make_tm(2026, 100, 17, 30);` — UTC+5:30
- `utc = make_tm(2026, 0, 1, 0);` — Across midnight and across the new year.
- `local = make_tm(2026, 0, 12, 45);` — UTC+13:45 (Chatham daylight time)
- `CHECK(plat_desktop_exec_line("/home/a b/\"'$\\%x", out, sizeof(out)) == ERR_OK);` — Space, quote, backtick, dollar, backslash and percent, escaped per the desktop-entry spec (quoting rule, then the string escape).
- `static void test_file_round_trip(const char *base) {` — open / write / pread / pwrite / rename-over / list / map / unlink: the same calls the hub's segment log and blob store make.
- `const uint8_t data[] = {'x', '\n', '\r', 0x1A, 0x00, 0xFF, '\n', 'y'};` — Binary bytes that a text-mode stream would mangle (\n, \r, 0x1A).
- `CHECK(plat_open(a, O_WRONLY | O_CREAT | O_EXCL, PLAT_MODE_PRIVATE_FILE) < 0);` — O_EXCL holds.
- `CHECK(plat_ftruncate(fd, sizeof(data)) == 0);` — Shrinking works once unmapped.
- `CHECK(plat_rename(a, b) == 0);` — Replaces an existing file on every OS.

## `test_protocol.c`
- `static void test_frame_needs_more_bytes(void) {` — --- Frame layer (24-byte fixed little-endian binary header, Part 7) --------
- `uint8_t huge[PROTO_FRAME_HEADER_BYTES] = {0};` — Declared length is checked before any payload arrives (prevents integer overflow).
- `uint8_t bad_flags[PROTO_FRAME_HEADER_BYTES] = {0};` — Unknown flags and non-zero reserved bytes are rejected.
- `static void test_hello_roundtrip_and_rejects(void) {` — --- Handshake --------------------------------------------------------------
- `buf[4] = PROTO_VERSION + 1;` — Future version.
- `buf[4] = 1;` — Part 1 peers are refused too.
- `buf[4] = 4;` — Part 4 peers have no accounts or signed hellos.
- `buf[0] = 'X';` — Wrong magic.
- `static void test_hub_hello_roundtrip(void) {` — The hub's hello carries its identity key and a signature (v5).
- `CHECK(proto_hello_decode(bytes_make(buf, len - 1), &decoded) == ERR_MALFORMED_PACKET);` — Any length other than the two hello sizes is malformed.
- `static bool roundtrip(const Packet *in, ProtoDirection dir, Packet *out, uint8_t *buf, size_t...` — --- Packets ----------------------------------------------------------------
- `static bool roundtrip(const Packet *in, ProtoDirection dir, Packet *out, uint8_t *buf, size_t...` — Encodes then decodes, checking both succeed.
- `CHECK(proto_packet_encode(&in, buf, sizeof(buf), &len) == ERR_OK && len == 1 + 1 + 11 + 1 + 1...` — type, name length, name, purpose, method, password length, password.
- `static void test_auth_rejects_bad_credentials(void) {` — Passwords are bounded and validated; data links only take tokens.
- `in.data.auth.purpose = PROTO_AUTH_DATA;` — A data link must use a token.
- `in.data.auth.purpose = PROTO_AUTH_CHAT;` — A hand-made frame with a data-purpose LOGIN is refused by the decoder too.
- `buf[1 + 1 + 3] = (uint8_t)PROTO_AUTH_DATA;` — type, name len, "bob", purpose.
- `buf[1 + 1 + 3 + 1] = 7;` — Unknown method.
- `static void test_auth_reset_roundtrip_and_rejects(void) {` — RESET carries a new password and a 20-symbol code; chat links only.
- `in.data.auth.reset_code[3] = 'U';` — Not in the Crockford alphabet.
- `in.data.auth.password = str_from_cstr("brand new secret");` — A hand-edited frame with a bad code byte, or cut short, is refused.
- `buf[len - 1] = 'o';` — Lowercase is only accepted before normalization.
- `buf[1 + 1 + 4] = (uint8_t)PROTO_AUTH_DATA;` — type, name len, "dora", purpose.
- `CHECK(!roundtrip(&in, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));` — Client-only packet.
- `in.data.set_profile.display_name = str_from_cstr("evil\xE2\x80\xAEreversed");` — U+202E.
- `profile.data.profile.avatar.large.size = AVATAR_MAX_BYTES + 1u;` — A rendition can never be this big.
- `p.data.sync.after_id = 0;` — 0 is legal here: "from the beginning".
- `p.data.user.global_id = 0x1234;` — v15: never zero.
- `static void test_channel_kinds_roundtrip(void) {` — v6: a CHANNEL is either named or a DM between two users (lower id first).
- `p.data.channel.visibility = PROTO_VISIBILITY_PRIVATE;` — v15: DMs are never public.
- `p.data.channel.dm_user_ids[0] = 4;` — Notes to self: both ids equal.
- `p.data.channel.dm_user_ids[0] = 9;` — Not canonical: never encoded.
- `CHECK(!roundtrip(&p, PROTO_DIR_TO_CLIENT, &out, buf, sizeof(buf)));` — Clients only send it.
- `static void test_channel_decode_rejects_bad_kinds(void) {` — Hand-built CHANNEL bodies a v6 decoder must refuse.
- `const uint8_t swapped[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 1,` — DM with its ids out of order (9, 2).
- `const uint8_t zero[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 1,` — DM naming user 0.
- `const uint8_t unknown[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 2, 1, 'a'};` — Unknown kind 2.
- `const uint8_t v5[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 3, 'a', 'b', 'c'};` — A v5 CHANNEL (no kind byte) no longer parses.
- `const uint8_t trailing[] = {PACKET_CHANNEL, 0, 0, 0, 0, 0, 0, 0, 5, 1,` — DM with a trailing byte.
- `CHECK(!proto_user_name_is_valid(str_from_cstr("Jo\xC3\xA3o")));` — Non-ASCII: confusables.
- `CHECK(!proto_channel_name_is_valid(str_from_cstr("General")));` — Lowercase only.
- `CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);` — Empty.
- `CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);` — Bad UTF-8.
- `CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_INVALID_ARG);` — Oversized.
- `CHECK(proto_packet_encode(&p, buf, sizeof(buf), &len) == ERR_OK);` — Exactly max.
- `p.data.send_text.channel_id = 0;` — Id 0 = none.
- `buf[8] = 1;` — channel_id = 1
- `buf[16] = 1;` — client_nonce = 1
- `size_t len = make_send_text(buf, 40, "short", 5);` — Declared text length larger than what is present (non-terminated string).
- `len = make_send_text(buf, 3, "abcdef", 6);` — Trailing bytes.
- `len = make_send_text(buf, 4, "\x1b[2J", 4);` — Terminal escape injection.
- `CHECK(proto_packet_decode(bytes_make(buf, 6), up, &out) == ERR_MALFORMED_PACKET);` — Truncated.
- `len = make_send_text(buf, 2, "hi", 2);` — A valid packet in the wrong direction is rejected.
- `buf[8] = 0;` — Channel id 0 is reserved.
- `uint8_t auth[4] = {PACKET_AUTH, 10, 'a', 'b'};` — AUTH: name running past the end, empty name, an unknown purpose, and a token cut short. v5 layout: name, purpose, method, method body.
- `ok_auth[3] = 7;` — Unknown purpose.
- `uint8_t err_pkt[10] = {PACKET_ERROR, 99};` — ERROR with an unknown code.
- `static Attachment make_attachment(void) {` — Protocol v3: attachments and blob transfer
- `in.data.send_attachment.text = str_from_cstr("");` — A caption is optional.
- `msg.data.message.text = str_from_cstr("");` — An empty message is only valid when it carries a file.
- `size_t kind_at = 1 + 8 + 2 + 32 + 8;` — type, channel, caption length (empty), digest, size: then the kind byte.
- `buf[len - 5] = '/';` — A path separator smuggled into the display name.
- `in.data.send_attachment.attachment.size = (uint64_t)ATTACH_MAX_BYTES + 1u;` — Encoder refuses what the decoder would refuse.
- `static void test_emoji_packets_roundtrip(void) {` — --- Emoji (Part 4) ------------------------------------------------------------
- `size_t len = 0;` — Client-to-server packets are refused in the other direction.
- `in.data.react.name = str_from_cstr("smile");` — A boolean byte must be 0 or 1.
- `in.data.emote_add.name = str_from_cstr("smile");` — Standard names are taken.
- `in.data.emote_add.size = 100;` — Same checks on the decode side: patch a valid encoding.
- `buf[len - 4] = 0xFF;` — Size field ends the packet: now far over the cap.
- `in.data.blob_data.data = bytes_make(data, 1001);` — Runs past the total.
- `in.data.blob_data.data = bytes_make(data, sizeof(data));` — Over the chunk cap.
- `in.data.blob_data.data = bytes_make(data, 0);` — Empty chunk.
- `put.data.blob_put.size = (uint64_t)ATTACH_MAX_BYTES + 1u;` — Over the file cap.
- `CHECK(proto_packet_encode(&put, buf, sizeof(buf), &len) == ERR_OK);` — Blob packets only travel in their own direction.
- `ended.data.call_ended.by_user_id = 0;` — Hub timeout.
- `size_t len = 0;` — Direction enforcement and zero-id rejection.
- `size_t len = 0;` — Direction enforcement and zero-nonce rejection on ACK.
- `static void test_group_packets_roundtrip(void) {` — Deterministic garbage: whatever the bytes, decoding must fail cleanly or return slices that lie inside the input (ASan verifies no OOB reads). Part 10 (v10): group membership and Sender Key distribution.
- `p.type = PACKET_SEND_SENDER_KEY;` — Wrong direction is refused: clients never receive SEND_SENDER_KEY.
- `p.data.send_sender_key.epoch = 0;` — Epoch 0 means "none".
- `p.data.send_sender_key.ciphertext = bytes_make(big, sizeof(big));` — Over the cap.
- `noise[pos] = (uint8_t)((i % 2) ? (1 + i % 5) : (0x41 + i % 7));` — Bias towards valid type bytes of both directions.
- `static size_t encode_len(const Packet *p, uint8_t *buf, size_t cap) {` — --- Part 14A (v13): pins, typing, read cursors -----------------------------
- `memset(&in, 0, sizeof(in));` — TYPING: the to-server form has no user; the to-client form names one.
- `in.data.read_cursor.last_read_message_id = 0;` — Nothing read is legal.
- `memset(&in, 0, sizeof(in));` — A to-client TYPING (with user) is too long for the server, and the to-server form is too short for a client.
- `buf[len] = 0;` — Trailing junk.
- `buf[len - 1] = 2;` — Bool other than 0/1.
- `buf[len - 1] = 1;` — Timestamp past INT64_MAX (overflow): bytes 25..32 hold pinned_at_ms.
- `memset(&in, 0, sizeof(in));` — Zero ids are refused both ways.
- `in.data.typing.channel_id = 1;` — Buffer too small.
- `Packet in = {0};` — PACKET_SCHEDULED_CREATE round-trip + direction rejection.
- `memset(&in, 0, sizeof(in));` — PACKET_SCHEDULED_CANCEL & PACKET_SCHEDULED_LIST.
- `memset(&in, 0, sizeof(in));` — PACKET_SCHEDULED_ITEM & PACKET_SCHEDULED_LIST_DONE.
- `buf[len - 1u] = 9u;` — Invalid status rejected.
- `memset(&in, 0, sizeof(in));` — PACKET_BOOKMARK_SYNC is bidirectional; client->server omits updated_at_ms, server->client includes updated_at_ms.
- `in.data.bookmark_sync.version = 0;` — Zero version or oversized blob refused.
- `static void put_ids(uint8_t *out, const uint64_t *ids, size_t count) {` — Part 15 (v14): presence, @groups, account security, key sync.
- `p.data.set_presence.presence = PROTO_PRESENCE_OFFLINE;` — Only the hub decides "offline".
- `uint64_t unsorted[2] = {9, 2};` — Ids must be strictly increasing (no duplicates), and the name valid.
- `p.data.user_group_set.name = str_from_cstr("here");` — Reserved: @here is a broadcast.
- `p.data.key_backup.blob = (ByteSlice){0};` — PUT needs the blob.
- `p.data.device_link.data = bytes_make(key, sizeof(key) - 1u);` — Keys are exactly 32 bytes.
- `p.data.device_link.step = PROTO_LINK_CANCEL;` — CANCEL carries nothing.
- `CHECK(proto_profile_extras_decode(bytes_make(buf, len - 1u), &out) != ERR_OK);` — Trailing bytes and truncation are rejected.
- `static void test_v19_admin_roundtrip_and_rejects(void) {` — --- Part 21 (v19): administration and moderation ---------------------------
- `size_t len = 0;` — Only clients send it.
- `in.data.admin.op = (ProtoAdminOp)0;` — Unknown ops, control characters and oversize text are refused.
- `in.data.report_message.reason = PROTO_REPORT_SPAM;` — Every truncation of a valid frame is refused.

## `test_push_payload.c`
- **File overview:** Part 22: the mobile wake-up push carries IDs only, at a constant size.
- `static void test_constant_size(void) {` — The size is the same for a 1-digit and a 20-digit ID, so it leaks nothing.
- `static void test_no_content_fields(void) {` — Only these keys may appear: no alert body, title, sender, or preview.
- `CHECK(strstr(body, "notification") == NULL);` — FCM shows "notification" itself.
- `CHECK(push_payload_parse(body, 10, &out) == ERR_MALFORMED_PACKET);` — Wrong length.
- `CHECK(out.channel_id == 0);` — Untouched on failure.
- `ws[5] = 'A';` — Upper-case hex is not ours.

## `test_queue.c`
- `for (int round = 0; round < 10; round++) {` — Wrap around the ring.
- `queue_destroy(&queue);` — Second destroy is a no-op.

## `test_quick_switcher.c`
- `int32_t s_exact = qs_fuzzy_score(str_from_cstr("dev"), str_from_cstr("dev"));` — Exact match outranks prefix outranks subsequence outranks non-match.
- `CHECK(qs_fuzzy_score(str_from_cstr("THM"), str_from_cstr("Theme")) > 0);` — Case-insensitive match.
- `CHECK(qs_fuzzy_score(str_from_cstr(""), str_from_cstr("general")) == 0);` — Empty query matches with 0.
- `nav_history_push(&h, 10, 0);` — Duplicate ignored.
- `nav_history_push(&h, 30, 0);` — Branching truncates forward stack.

## `test_hub_routes.c`
- `static bool packet_type_is_known(PacketType type) {` — Lists every `PacketType` with no `default`, so -Wswitch breaks this test's build when a new type is added: the author must then give it a route (or mark it OUTBOUND) in hub_routes.c.
- `static void test_guard_matrix(void) {` — The full access x phase table; it pins down the behavior the old hand-written checks in `hub_handle_packet` had.

## `test_rate_limit.c`
- `CHECK(!rate_bucket_take(&bucket, &limit, 1000));` — Burst spent.
- `RateLimit limit = {.burst = 2, .per_second = 4};` — One token per 250 ms.
- `int64_t later = (int64_t)1 << 50;` — Years of idle time must neither overflow nor bank more than `burst`.

## `test_rbac.c`
- **File overview:** Part 21: the role-based access control matrix (server/enterprise/rbac.c). The central property: no non-admin role can invoke any admin operation.
- `CHECK(rbac_role_has(PROTO_ROLE_OWNER, perm));` — Owners may do everything.
- `for (uint32_t p = RBAC_MANAGE_USERS; p <= RBAC_MANAGE_BARRIERS; p++) {` — Every permission, not just the ones ops map to.
- `CHECK(rbac_can_set_role(PROTO_ROLE_ADMIN, PROTO_ROLE_MEMBER, PROTO_ROLE_ADMIN));` — Admins promote and demote members/admins, never to or from owner.
- `CHECK(!rbac_can_set_role(PROTO_ROLE_OWNER, PROTO_ROLE_MULTI_GUEST, PROTO_ROLE_ADMIN));` — Guests' roles come from their invite, not SET_ROLE; nobody sets a guest role.
- `CHECK(rbac_can_post(PROTO_POST_EVERYONE, PROTO_ROLE_MEMBER, false, false, false));` — Everyone.
- `CHECK(!rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MEMBER, false, false, false));` — Announcement channel: a regular member is blocked, top level and threads.
- `CHECK(rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MEMBER, true, false, false));` — Manager.
- `CHECK(rbac_can_post(PROTO_POST_MANAGERS, PROTO_ROLE_MEMBER, false, true, false));` — Creator.
- `CHECK(!rbac_can_post(PROTO_POST_MANAGERS_THREADS_OPEN, PROTO_ROLE_MEMBER, false, false, false));` — Threads open.
- `CHECK(!rbac_can_post((ProtoPostingPolicy)7, PROTO_ROLE_MEMBER, false, false, true));` — An unknown policy is as strict as the strictest.

## `test_reminders.c`
- **File overview:** Part 14B unit tests: natural-time /remind parser, encrypted personal sync, snippet metadata & formatting helpers, and translation client validation.
- `const int64_t now_ms = 1796817600000ll;` — 2026-12-09 12:00:00 UTC in ms.
- `CHECK(!reminder_parse_command(str_from_cstr("/remind tomorrow at 9am standup"), now_ms, &p));` — Missing "me" is rejected consistently.
- `CHECK(!reminder_parse_command(str_from_cstr("/remind me in 20m"), now_ms, &p));` — Missing text / invalid time specs.
- `char big[REMINDER_MAX_TEXT_BYTES + 64u];` — Oversized reminder body (> REMINDER_MAX_TEXT_BYTES).
- `const char bad_utf8[] = "/remind me in 10m \xFF\xFE bad";` — Invalid UTF-8 rejected.
- `uint8_t opened[4096];` — Wrong version or wrong user fails AEAD authentication.
- `sealed[sealed_len - 1u] ^= 0x01u;` — Bit flip rejected.
- `CHECK(e2ee_personal_open(&id, 42u, 3u, bytes_make(sealed, sealed_len),` — Valid open + decode.
- `CHECK(inet_pton(AF_INET, "169.254.169.254", &sa4.sin_addr) == 1);` — AWS/cloud metadata link-local MUST be blocked.
- `CHECK(inet_pton(AF_INET, "0.0.0.0", &sa4.sin_addr) == 1);` — Multicast & 0.0.0.0 MUST be blocked.

## `test_resumable_blob.c`
- `uint64_t resume_offset = 999u;` — Session 1: upload first 32768 bytes, then disconnect (suspend).
- `uint64_t stored_size = 0;` — Not published yet.
- `CHECK(blob_writer_begin_resumable(store, 42u, sha, total, &resume_offset, &w) == ERR_OK);` — Session 2: reconnect and resume from 32768.
- `CHECK(blob_writer_append(w, 0u, bytes_make(payload, 1024u)) == ERR_INTEGRITY);` — Out-of-order offset must be rejected.
- `CHECK(blob_writer_append(w, 32768u, bytes_make(payload + 32768u, 32768u)) == ERR_OK);` — Send remaining chunks in order.
- `CHECK(blob_writer_begin_resumable(store, 7u, sha, sizeof(payload), &resume_offset, &w) == ERR...` — Resume and flip one byte in the second half.
- `CHECK(blob_writer_begin_resumable(store, 2u, sha, sizeof(payload), &off2, &w2) == ERR_OK);` — User 2 must start from 0 (proof of possession per user).
- `CHECK(blob_writer_begin_resumable(store, 1u, sha, sizeof(payload), &off1, &w1) == ERR_OK);` — User 1 still resumes at 1024.

## `test_retention_gc.c`
- **File overview:** Part 21: retention and blob garbage collection (server/storage/retention.c). Expired segments are reclaimed and orphaned blobs deleted, while every blob something still uses (a surviving message, another channel, an emote, a recent upload) stays on disk.
- `static const int64_t NOW_MS = 1760000000000;` — Fixed clock.
- `static void make_blob(Fixture *f, char tag, int64_t created_ms, uint8_t out_sha[ATTACH_SHA256...` — A distinct blob uploaded by alice at `created_ms`.
- `static void post(Fixture *f, uint64_t channel_id, int64_t at_ms, const uint8_t *blob_sha) {` — Appends the record the hub would store for an encrypted message, optionally with one attachment (recorded in channel_blobs like the hub does).
- `uint64_t general = make_channel(&f, "general");` — 30-day rule.
- `uint64_t archive = make_channel(&f, "archive");` — Keep forever.
- `make_blob(&f, 'n', NOW_MS - 3600 * 1000, orphan_new);` — Within the upload grace.
- `for (int i = 0; i < 40; i++) {` — 40 expired messages fill several 4 KiB segments; 5 recent ones survive.
- `post(&f, archive, NOW_MS - 80 * DAY_MS, shared);` — The shared blob is also in a channel that keeps everything.
- `CHECK(report.records_removed == 40);` — Segments: the 40 expired records are gone, whole files deleted.
- `CHECK(report.attachment_refs_removed == 2);` — Attachment rows: only the one nothing mentions any more is dropped.
- `CHECK(report.attachment_refs_removed == 2);` — expired_only and shared (in #general).
- `CHECK(report.blobs_removed == 2);` — Blobs: the expired attachment and the old orphan; nothing in use.
- `CHECK(retention_run(&job, &report) == ERR_OK);` — A second run finds nothing more to do.
- `post(&f, general, NOW_MS, NULL);` — New messages still append after the purge (ids keep increasing).
- `for (int i = 0; i < 12; i++) {` — Alternate old and new so segments hold both: they must be compacted, not deleted. Old ones come first within each segment.
- `seglog_close(&f.seglog);` — The rewritten segments pass the boot-time CRC scan.
- `job.default_days = PROTO_MAX_RETENTION_DAYS + 1;` — An out-of-range rule never deletes.

## `test_rich_text.c`
- **File overview:** Rich text layout (Part 4 "Text shaping" tests): emoji clusters are never split by wrapping, long words break at grapheme boundaries, mixed RTL/LTR lines are ordered and aligned correctly, and :shortcodes: resolve.
- `#define HE_SHALOM "שלום"` — Hebrew "shalom".
- `#define HE_OLAM   "עולם"` — Hebrew "olam".
- `static float fake_measure(const void *userdata, StrSlice text) {` — Fake font: every code point is 10 units wide.
- `static size_t drawn_runs(const RichLayout *l, const RichRun **out, size_t cap) {` — Runs drawn with glyphs (skipping undrawn whitespace).
- `CHECK(run_is(&l.runs[0], "hello world "));` — One merged draw for line 1.
- `CHECK(l.width == 120.0f);` — "hello world " incl. the hanging space.
- `const char *text = "a" FAMILY THUMB_MED "\U0001F1E7\U0001F1F7b";` — Narrow enough that every glyph wraps: each emoji run must be whole.
- `const char *text = "éééééééé";` — "e" + combining acute, eight times: 16 code points, 8 clusters (20 wide each).
- `CHECK(t.len == 6);` — Two whole clusters per line.
- `CHECK(memcmp(t.ptr + t.len - 2, "\xCC\x81", 2) == 0);` — Ends on the mark.
- `RichLayout one = layout_of("abc", 5.0f);` — A single cluster wider than the line still makes progress.
- `CHECK(run_is(runs[0], HE_OLAM));` — Second word is visually first (left).
- `CHECK(runs[0]->x == 200.0f - 90.0f);` — Right-aligned: 4 + 1 + 4 code points.
- `CHECK(run_is(runs[3], " world"));` — The space joins the Latin run.
- `CHECK(runs[i]->x >= runs[i - 1]->x + runs[i - 1]->w);` — Left to right, no overlap.
- `RichLayout l = layout_of(HE_SHALOM " 123 " HE_OLAM, 1000.0f);` — In an RTL paragraph, "123" stays one left-to-right word between them.
- `RichLayout ltr = layout_of("abc 123", 1000.0f);` — Latin text then digits: plain left to right.
- `RichLayout l = layout_of(HE_SHALOM " " HE_OLAM, 45.0f);` — Each line holds one word; the first word stays on the first line.
- `CHECK(run_is(runs[3], " :nope: 10:30:45"));` — Unknown names stay text.
- `RichStyle style = style_default();` — The composer shows what was typed.
- `char many[28 * 4 + 1] = {0};` — Too many emoji: inline size.
- `CHECK(caret_x_at(&l, s, 7, &style) == 30.0f + 18.0f);` — After the emoji.
- `RichLayout l = layout_of(text, 120.0f);` — Line 1 "hello world ", line 2 "foo".
- `CHECK(offset_at(&l, text, 24.0f, 5.0f) == 2);` — Nearest boundary wins.
- `CHECK(offset_at(&l, text, -50.0f, 5.0f) == 0);` — Left of a line: its start.
- `CHECK(offset_at(&l, text, 14.0f, 25.0f) == 13);` — Second line.
- `CHECK(offset_at(&l, text, 500.0f, 25.0f) == 15);` — Right of a line: its end.
- `CHECK(offset_at(&l, text, 50.0f, -10.0f) == 0);` — Above: start of text.
- `CHECK(offset_at(&l, text, 50.0f, 300.0f) == 15);` — Below: end of text.
- `RichLayout l = layout_of(rtl, 200.0f);` — OLAM drawn at x 110..150.
- `CHECK(offset_at(&l, rtl, 148.0f, 5.0f) == olam);` — Right edge = logical start.
- `CHECK(offset_at(&l, rtl, 141.0f, 5.0f) == olam + 2u);` — One letter in.
- `size_t hit = offset_at(&e, emoji, 12.0f, 5.0f);` — The cluster is one unit: a hit inside it lands on either edge.
- `CHECK(!span(&l.runs[1], text, 2, 8, &x0, &x1));` — "foo" is outside.
- `CHECK(span(runs[0], rtl, olam, olam + 2u, &x0, &x1) && x0 == 140.0f && x1 == 150.0f);` — The first logical letter of an RTL word sits at its right edge.
- `RichLayout adj = layout_of(HE_SHALOM "123", 200.0f);` — 1. RTL letters immediately adjacent to European digits (no space): must split into RTL Hebrew + LTR digits, ordered [123][SHALOM] visually.
- `RichLayout emb = layout_of("foo(" HE_SHALOM ")", 500.0f);` — 2. LTR word with embedded RTL inside parentheses: "foo(SHALOM)".
- `RichLayout br = layout_of("(" HE_SHALOM ")", 200.0f);` — 3. Paired brackets in RTL paragraph (UAX #9 N0 + L4 mirroring): "(" + HE_SHALOM + ")" resolves to RTL and mirrors '(' <-> ')'.
- `CHECK(run_is(runs[0], ")" HE_SHALOM "("));` — Display string has mirrored brackets while logical source bytes stay intact.
- `RichLayout price = layout_of(HE_SHALOM " $12.50 " HE_OLAM, 500.0f);` — 4. UAX #9 W4/W5: currency terminator and decimal/hyphen inside numbers in RTL.
- `const char *ar = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7";` — 5. Arabic Letter (AL) + European digits (W2: EN -> AN, W3: AL -> R).
- `const char *ar = "\xD9\x85\xD8\xB1\xD8\xAD\xD8\xA8\xD8\xA7";` — "مرحبا"
- `RichLayout l = layout_md("**bold** *ital* ***both*** ~~del~~ 'code'", 600.0f);` — Bold, italic, strikethrough, inline code.
- `RichLayout q = layout_md("> quoted line\n- bullet\n1. ordered", 500.0f);` — Blockquote and list items.
- `const char *src = "'''c\nint main(void) { return 0; }\n'''";` — Fenced code block with syntax tokens + Copy button hit box.
- `RichLayout bad = layout_md("[click](javascript:alert(1)) [file](file:` — Unsafe schemes must NOT become clickable links.
- `RichStyle st = style_default();` — Multi-line caret positioning.
- `CHECK(cy == 20.0f && cx == 10.0f);` — Line 2, after 'd'.

## `test_ringbuf.c`
- `CHECK(rb.capacity == 64);` — Rounded up to next power of two.
- `uint8_t src[48];` — Fill 48 bytes, consume 40 -> head=40, tail=48, readable=8.
- `CHECK(ringbuf_write(&rb, src, 40) == ERR_OK);` — Write 40 bytes across the 64-byte wrap boundary.
- `CHECK(ringbuf_peek(&rb, out, 48));` — Peek across wrap without advancing head.
- `uint8_t scratch[64];` — Zero-copy slice when contiguous vs wrap scratch when crossing boundary.
- `CHECK(slice.len == 8 && slice.ptr == &rb.buf[40]);` — Zero-copy!
- `uint8_t pad[110] = {0};` — Advance head/tail near the wrap boundary so the frame straddles 128.
- `size_t head_before = rb.head;` — Partial frame: must not advance head.
- `CHECK(ringbuf_write(&rb, body, body_len) == ERR_OK);` — Complete payload across wrap boundary.
- `uint8_t evil[PROTO_FRAME_HEADER_BYTES] = {0};` — Malicious oversized payload_len: must fail BEFORE advancing head.
- `char *p[4] = {0};` — Out-of-order release must reclaim everything once all entries are freed.
- `CHECK(slab_ring_used(slab) > 0);` — Tail still blocked by off[0].
- `slab_ring_release(slab, off[0]);` — Reclaims 0 and 1, stops at 2.
- `slab_ring_release(slab, off[2]);` — Reclaims 2 and 3 -> completely empty.
- `for (uint32_t i = 0; i < 10000; i++) {` — Heavy wrap-around churn: 10,000 strings through a 256-byte slab.
- `ringbuf_consume(&rb, 48);` — head = tail = 48.
- `CHECK(ringbuf_write(&rb, msg, sizeof(msg)) == ERR_OK);` — Wraps: 16 bytes at [48..63], 16 at [0..15].
- `ringbuf_consume(&rb, 20);` — Now 12 bytes remain, contiguous at [4..15].

## `test_screen_annotate.c`
- `static void test_drag_across_the_whole_screen(void) {` — Corner to corner in one move: the squared distance used to overflow `int32_t`.
- `CHECK_ERR(annotate_decode(bytes_make(wire, len - 1u), 10, 1000, &dec), ERR_MALFORMED_PACKET);` — Truncated, trailing, and invalid kind/count must be rejected.
- `AnnotateCanvas canvas;` — Canvas apply, fade alpha, prune, and clear.
- `CHECK_ERR(annotate_canvas_apply(&canvas, &dec, 2000), ERR_OK);` — ANNOTATE_CLEAR clears only that sender's strokes.
- `for (uint32_t y = 0; y < h; y++) {` — High-frequency checkerboard across entire Y plane.
- `CHECK(frame[0] > 80u && frame[0] < 180u);` — Corner (0,0) is in the background -> blurred close to average ~130.
- `uint8_t center = frame[26u * w + 32u];` — Center pixel (32, 26) is inside portrait mask -> stays sharp (20 or 240).
- `CHECK_ERR(video_blur_i420(frame, 63u, 48u, 4u, scratch, y_size * 2u), ERR_INVALID_ARG);` — Odd dimensions rejected.
- `const char bad_utf8[] = {(char)0xFF, (char)0xFE, '\0'};` — Invalid UTF-8 rejected.
- `captions_prune(&buf, 1000 + CAPTIONS_EXPIRE_MS);` — Prunes expired lines.
- `CHECK(strcmp(sched.events[0].summary, "Architecture Review") == 0);` — Sorted chronologically: 15:00 comes before 16:00.
- `const CalendarEvent *active = calendar_find_active(&sched, sched.events[0].start_unix_s + 900);` — Active meeting check during 15:15 UTC.
- `int16_t pcm[960];` — 20 ms at 48 kHz.

## `test_search_query.c`
- `CHECK(q.has_after && q.after_ms == 1767225600000LL);` — 2026-01-01T00:00:00Z
- `CHECK(q.has_before && q.before_ms == 1780272000000LL);` — 2026-06-01T00:00:00Z
- `CHECK(search_query_parse(str_from_cstr("has:file in:#general"), &q) == ERR_OK);` — Modifier-only query (no text) is valid.
- `CHECK(search_query_parse(str_from_cstr("   "), &q) == ERR_INVALID_ARG);` — Empty / whitespace-only rejected.
- `int64_t ms = 0;` — Date validation.
- `int64_t t_jan = 1767312000000LL;` — 2026-01-02
- `int64_t t_mar = 1772323200000LL;` — 2026-03-01
- `int64_t t_jul = 1782864000000LL;` — 2026-07-01
- `CHECK(db_apply_reaction(db, 10, 101, 2, str_from_cstr("thumbsup"), true, 1) == ERR_OK);` — Add reaction on m1 and pin on m2.
- `SearchQuery q = {0};` — Test from:@alice in:#dev has:link has:reaction
- `memset(&hits, 0, sizeof(hits));` — Test is:pinned has:file
- `memset(&hits, 0, sizeof(hits));` — Test quoted exact phrase + date window (before:2026-06-01 excludes m3).
- `memset(&hits, 0, sizeof(hits));` — Test after:2026-06-01 matches only m3.
- `memset(&hits, 0, sizeof(hits));` — Test db_list_files with kind filter.

## `test_seglog_crash.c`
- **File overview:** Crash-recovery tests for partial writes in the message segment log, at byte granularity. `test_segment_log.c` covers single hand-picked corruptions; this file cuts real files at every offset a crash could leave behind.
- `static void test_torn_append_at_every_byte(void) {` — A crash in the middle of the last append's `pwrite`: the file is cut at every byte inside the last record. Recovery must keep the 11 earlier records, count one truncation (none when the cut falls exactly on the record boundary), trim the file back to the boundary, and accept the same id again afterwards.
- `check_torn_last_record(&cfg, path, &full, full.len - last_size, true);` — The power-loss variant: the file keeps its full length but the unwritten bytes read as zeros, which is what a filesystem shows when it saved the new size but not the data. A zero tail exactly at a record boundary is preallocation padding, not corruption.
- `static void test_torn_rotation(void) {` — A crash while rotating: the new segment is cut at every byte of its header and first record. Recovery drops the file (one truncation, none when only a complete header was written), keeps every record in the previous segment, and the next append rotates into the same sequence number again.
- `static void test_interrupted_compaction(void) {` — A crash during retention compaction leaves `<segment>.tmp` beside the original, at any length. Recovery deletes it and leaves the original byte for byte, and a later purge still compacts normally.

## `test_segment_log.c`
- `static void test_crc32_vectors(void) {` — CRC32 tests
- `typedef struct {` — Append + mmap scrollback tests
- `uint64_t next_id = 1;` — Interleave appends across 3 channels with strictly increasing global ids.
- `CHECK(seglog_has_message(log, 1, 1));` — Verify existence lookups across channels.
- `uint64_t base = 100u;` — Sequential channel 10: consecutive IDs for exact scrollback verification.
- `VisitCheck vc = {.expected_start_id = base, .payload_ok = true};` — Full range read from beginning.
- `vc = (VisitCheck){.expected_start_id = base + 37u, .payload_ok = true};` — Mid-channel range read crossing sparse-index stride (16).
- `vc = (VisitCheck){.expected_start_id = base + 100u, .payload_ok = true};` — After exact last_id yields 0 records.
- `typedef struct {` — Multi-segment rotation & boot sparse index rebuild
- `SegLogConfig cfg = {.dir = dir, .max_segment_bytes = 4096u, .sync_on_append = false};` — Tiny 4 KiB segments force multiple segment rotations.
- `char seg2_path[320];` — Confirm multiple segment files exist on disk.
- `BootQuotaTracker tracker = {0};` — Reopen and verify sparse index + per-user byte quotas rebuild accurately.
- `VisitCheck vc = {.expected_start_id = 51u, .payload_ok = true};` — Cross-segment scrollback from id 50..250.
- `CHECK(seglog_has_message(log, 7, 1u));` — Existence checks across sealed and active segments.
- `static void test_crc32_tail_recovery(void) {` — CRC32 tail recovery (simulated crashes & corruption)
- `int fd = plat_open(seg_path, O_WRONLY | O_APPEND, 0600);` — Case A: Torn trailing bytes appended (simulating partial write before SIGKILL).
- `const char *m51 = "msg-51-ch-5";` — Appending record #51 after recovery must work cleanly.
- `PlatStat st = {0};` — Case B: Flip 1 bit inside record #51's payload -> CRC32 must catch & truncate #51, leaving records #1..#50 completely intact.
- `uint64_t flip_pos = (uint64_t)(st.st_size - 8);` — Inside record #51's payload (before 4-byte CRC).
- `CHECK(plat_stat(seg_path, &st) == 0 && st.st_size > 16);` — Case C: Preallocated zero padding at tail (abrupt SIGKILL between appends) is trimmed cleanly without counting as corruption.
- `char bad_path[320];` — Case D: Orphan truncated header file is removed on boot.
- `CHECK(seglog_recovered_truncations(log) == 1u);` — Only the bad header file counted.
- `static void test_validation_rejects_bad_inputs(void) {` — Input validation & microsecond scrollback benchmark
- `CHECK(seglog_append(log, 1, 10, 1, 2, 0x45, 0, bytes_make(ok, 4)) == ERR_INVALID_ARG);` — Duplicate or backwards message_id rejected.
- `const uint32_t queries = 200u;` — Measure 200 scrollback range queries of 256 messages each across the log.
- `static void test_directory_lock(void) {` — Part 22: a second owner (another hub, or an offline export against a live hub) is refused until the first one closes.

## `test_selection.c`
- **File overview:** Feed text selection: ranges across messages in either drag direction, word bounds that never split a grapheme cluster, and copy output.
- `selection_begin(&sel, 5, 7, 7);` — Dragging backwards gives the same range.
- `selection_begin(&sel, 30, 4, 4);` — Drag upwards from message 30 into 10.
- `CHECK(selection_range(&sel, 10, 8, &a, &b) && a == 6 && b == 8);` — Tail of the first.
- `CHECK(selection_range(&sel, 20, 12, &a, &b) && a == 0 && b == 12);` — Whole middle.
- `CHECK(selection_range(&sel, 30, 9, &a, &b) && a == 0 && b == 4);` — Head of the last.
- `CHECK(selection_range(&sel, 30, 2, &a, &b) && a == 0 && b == 2);` — A stale offset past a (shorter) body is clamped, never out of bounds.
- `selection_extend(&sel, (TextPos){1, 3});` — Extending without an active selection does nothing.
- `CHECK(a == 6 && b == 11);` — "brave"
- `CHECK(a == 0 && b == 5);` — "hello"
- `CHECK(a == 13 && b == text.len);` — End of text: the last word.
- `CHECK(a == 11 && b == 13);` — Between words: the whitespace run.
- `selection_word_bounds(text, 5, &a, &b);` — Inside the family ZWJ sequence.
- `CHECK(a == 3 && b == text.len - 3);` — FAMILY + "x", nothing split.
- `selection_begin(&sel, 20, 0, 0);` — Messages scrolled out of the window simply stop contributing.
- `static void test_copy_expands_shortcodes(void) {` — Copy gives what is on screen: emoji, not the shortcodes they were sent as.
- `CHECK(copies_as(body, 5, 13, "\U0001F604 th"));` — A range touching part of a shortcode takes the whole emoji, as the highlight does.
- `CHECK(copies_as("a :nope: b", 0, 10, "a :nope: b"));` — Unknown names and custom emotes stay as typed.
- `CHECK(copies_as(":blobdance:smile:", 0, 17, ":blobdance:smile:"));` — The emote consumes its colons, so "smile:" after it is plain text (exactly as the layout tokenizes it).

## `test_sender_keys.c`
- `#define CHANNEL 42u` — Part 10: Sender Keys ratchet, distribution, forward secrecy, revocation and the out-of-order window.
- `static bool open_as(SkReceiver *rx, const Envelope *env, const char *expect, int64_t now) {` — Opens as Bob would; returns whether it decrypted to `expect`.
- `static void distribute(const SkChain *chain, const E2eeIdentity *to, uint64_t to_id, SkReceiv...` — Alice's chain handed to Bob through the real distribution message.
- `static void test_forward_secrecy(void) {` — Ratcheting is one-way: a chain key captured at iteration N derives nothing for iterations before N, and the sender's own state no longer holds them.
- `CHECK(open_as(&bob, &early, "before the leak", NOW));` — An attacker steals the receiver state after message 1 was read.
- `CHECK(open_err(&stolen, &early, NOW) != ERR_OK);` — Its key is gone for good.
- `sk_chain_wipe(&chain);` — Wipes really wipe.
- `static void test_removed_member_cannot_decrypt(void) {` — The acceptance test: after Carol is removed, Alice rotates; everything Carol holds (the old chain at any iteration) decrypts nothing new.
- `sk_chain_wipe(&old_chain);` — Carol is kicked: Alice wipes the old chain and starts a new epoch, sent to Bob only.
- `CHECK(open_err(&carol_old, &secret, NOW) != ERR_OK);` — Carol's old chain, and a copy of it rewound to any point, fail.
- `carol_forced.chain.epoch = new_chain.epoch;` — Even if she relabels it.
- `uint8_t sealed[SK_DIST_SEALED_BYTES];` — Nor can she obtain the new epoch: a distribution sealed to Bob does not open for her.
- `CHECK(open_as(&bob, &envs[4], "m", NOW));` — Skips 0..3: four keys cached.
- `CHECK(open_err(&bob, &envs[1], NOW) != ERR_OK);` — Each key is single use: a replay fails.
- `sk_receiver_expire(&bob, NOW + SK_SKIPPED_TTL_MS + 1);` — Skipped keys expire.
- `static void test_window_is_bounded(void) {` — Only the newest SK_SKIPPED_WINDOW skipped keys are kept.
- `CHECK(open_err(&bob, &first, NOW) != ERR_OK);` — Evicted.
- `static void test_max_forward_skip(void) {` — A hostile iteration far ahead cannot make the receiver grind or move.
- `static void test_tamper_and_forgery(void) {` — Tampering anywhere (or a forged signer) fails and leaves the chain as it was.
- `uint8_t plain[64];` — Wrong channel or sender in the AAD.
- `SkChain carol_copy = chain;` — Carol holds the chain (a member) but cannot sign as Alice.
- `carol_copy.iteration = 1;` — Seal with the next key under Carol's identity.
- `CHECK(open_as(&bob, &env, "authentic", NOW));` — The real one still opens.
- `static void test_distribution_epoch_binding(void) {` — The routing epoch the hub sees must match the sealed one.
- `static void test_distribution_to_self(void) {` — Part 15: an epoch sealed to our own identity opens on our other devices (same identity) and on no one else's.
- `env.bytes[0] = 0x01;` — A DM envelope version is never a group one.

## `test_server_config.c`
- **File overview:** Part 13: clack_server configuration (server/hub/config/): the strict TOML subset, precedence (flags > CLACK_* env > TOML > defaults), and the hostile-input limits.
- `CHECK(c.live.registration == PROTO_REGISTRATION_INVITE_ONLY);` — Not open by default.
- `"[server]\nprot = 7200\n",` — Unknown key (typo).
- `"[sever]\nport = 7200\n",` — Unknown section.
- `"port = 7200\n",` — Key outside a section.
- `"[server]\nport = 7200\nport = 7201\n",` — Duplicate key.
- `"[server]\n[server]\n",` — Duplicate section.
- `"[server]\nport = \"7200\"\n",` — Wrong type.
- `"[server]\nport = 70000\n",` — Out of range.
- `"[server]\nport = 7200 extra\n",` — Trailing junk.
- `"[server]\nbind = \"a/b\"\n",` — Not a host.
- `"[workspace]\nmember_invites = yes\n",` — TOML booleans only.
- `"[workspace]\nname = \"bad\\x\"\n",` — Unknown escape.
- `CHECK(toml("[workspace]\nname = \"\xff\xfe\"\n", &c) == ERR_CONFIG);` — Invalid UTF-8 and control characters inside strings.
- `char long_line[CONFIG_MAX_LINE_BYTES + 64];` — An over-long line.
- `size_t big = CONFIG_MAX_FILE_BYTES + 2u;` — An oversized file is refused before parsing.
- `CHECK(c.port == 7003);` — Flag beats env and TOML.
- `CHECK(strcmp(c.workspace_name, "From Env") == 0);` — Env beats TOML.
- `CHECK(c.live.registration == PROTO_REGISTRATION_CLOSED);` — TOML beats defaults.
- `test_setenv("CLACK_PORT", "seven");` — Malformed environment values are errors, not silently ignored.
- `test_setenv("CLACK_PORT", "");` — Empty means unset (compose pass-through): the TOML value stands.
- `CHECK(server_config_load(&half, &c, error) == ERR_CONFIG);` — Cert without key.
- `CHECK(untouched.registration == PROTO_REGISTRATION_OPEN);` — Kept on error.
- `CHECK(!server_config_parse_duration_ms(str_from_cstr("400d"), &ms));` — Over the cap.
- `CHECK(h.bind_host == NULL && h.admin_host == NULL);` — "" means the defaults.
- `static void test_shipped_example(void) {` — The shipped deploy/clack-server.toml.example must parse and stay invite-only.
- `static void test_federation_peers(void) {` — Part 16: [federation] label and peers.
- `CHECK(c.fed_peers[1].host[0] == '\0' && c.fed_peers[1].port == 0);` — They dial us.
- `"peers = \"globex,bad host!,7300,KEY,ch\"",` — Invalid hostname chars refused.
- `"peers = \"globex,127.0.0.1,0,KEY,ch\"",` — A dialed peer needs a port.
- `"peers = \"Globex,127.0.0.1,7300,KEY,ch\"",` — Label alphabet.
- `"peers = \"globex,127.0.0.1,7300,abcd,ch\"",` — Short key.
- `"peers = \"globex,,,KEY,ch; globex,,,KEY,ch2\"",` — Duplicate label.
- `"peers = \"a,,,KEY,c; b,,,KEY,c; d,,,KEY,c; e,,,KEY,c; f,,,KEY,c\"",` — Too many.
- `static void test_part21_sections(void) {` — Part 21 sections sit past the 32nd setting row (regression: the duplicate-section bitmask was 32 bits wide).

## `test_sidebar_sections.c`
- **File overview:** Part 16: the personal sidebar layout: sections, stars, its sealed-blob codec and the grouped, filtered, sorted view.
- `CHECK(sidebar_assign(&g_layout, 100, 999) != ERR_OK);` — No such section.
- `CHECK(sidebar_section_of(&g_layout, 100) == 0);` — Back to its default group.
- `CHECK(sidebar_decode(bytes_make(bad, len + 1u), &target) != ERR_OK);` — Trailing byte.
- `CHECK(sidebar_decode(bytes_make(bad, len), &target) != ERR_OK);` — Unknown version.
- `CHECK(sidebar_decode(bytes_make(bad, len), &target) != ERR_OK);` — Unknown sort.
- `CHECK(memcmp(&target, &untouched, sizeof(target)) == 0);` — Errors leave it untouched.
- `CHECK(view.groups[2].kind == SIDEBAR_GROUP_SECTION && view.groups[2].count == 0);` — Empty sections stay.
- `CHECK(channels != NULL && channels->count == 1 && view.rows[channels->first] == 0);` — Starred shows once.
- `g_layout.is_unreads_only = true;` — Unreads only: rows without unreads hide, except the open channel; empty default groups drop.
- `CHECK(find_group(&view, SIDEBAR_GROUP_STARRED) == NULL);` — "random" has no unreads.
- `view.groups[0].count == 1);` — "Backend" has unreads.
- `sidebar_init(&g_layout);` — Sorting: alphabetical (case-insensitive) and recent first.

## `test_str.c`
- `CHECK(valid("ol\xC3\xA1", 4));` — olá
- `CHECK(valid("\xE2\x82\xAC", 3));` — €
- `CHECK(valid("\xF0\x9F\x98\x80", 4));` — 😀
- `CHECK(valid("\xF4\x8F\xBF\xBF", 4));` — U+10FFFF
- `CHECK(!valid("\x80", 1));` — Lone continuation byte.
- `CHECK(!valid("\xC0\xAF", 2));` — Overlong '/'.
- `CHECK(!valid("\xC1\xBF", 2));` — Overlong.
- `CHECK(!valid("\xE0\x80\xAF", 3));` — Overlong 3-byte.
- `CHECK(!valid("\xF0\x80\x80\xAF", 4));` — Overlong 4-byte.
- `CHECK(!valid("\xED\xA0\x80", 3));` — UTF-16 surrogate.
- `CHECK(!valid("\xF4\x90\x80\x80", 4));` — > U+10FFFF.
- `CHECK(!valid("\xF5\x80\x80\x80", 4));` — Invalid lead byte.
- `CHECK(!valid("\xE2\x82", 2));` — Truncated.
- `CHECK(!valid("\xF0\x9F\x98", 3));` — Truncated.
- `CHECK(!valid("ab\xC3", 3));` — Truncated at end.
- `CHECK(!valid("\xC3\x28", 2));` — Bad continuation.
- `const char *text = "a\xC3\xA1" "b\xF0\x9F\x98\x80";` — a á b 😀 (8 bytes)
- `CHECK(utf8_floor_boundary(text, len, 2) == 1);` — Inside 'á'.
- `CHECK(utf8_floor_boundary(text, len, 6) == 4);` — Inside the emoji.
- `static void test_reset_code_normalize(void) {` — Reset codes are read from a screen and typed by hand: case, dashes, spaces and the look-alikes O/I/L are forgiven; anything else is refused.
- `CHECK(!reset_code_normalize(str_from_cstr("7DRHS-RW4Y0-KWN3P-EG4Z"), out));` — 19 symbols.
- `CHECK(!reset_code_normalize(str_from_cstr("7DRHS-RW4Y0-KWN3P-EG4Z88"), out));` — 21 symbols.
- `CHECK(!reset_code_normalize(str_from_cstr("UDRHS-RW4Y0-KWN3P-EG4Z8"), out));` — U is not used.
- `CHECK(!reset_code_is_valid(str_from_cstr("7drhsrw4y0kwn3peg4z8")));` — Canonical form only.

## `test_syntax_hl.c`
- **File overview:** Unit tests for the Part 12 zero-malloc single-pass VS Code syntax highlighter.

## `test_text_cache.c`
- `typedef struct {` — Values are heap ints; the destroy callback frees them and counts calls, so every test can prove each value is released exactly once (ASan catches double frees, the counters catch leaks).
- `static size_t set_of(uint16_t font_id, StrSlice text) {` — Same set selection as the cache uses (murmur3 seeded with the font id).
- `CHECK(text_cache_get(cache, 1, key) == NULL);` — Same bytes with a different font are a different entry.
- `char copy[8] = "hello";` — A copy of the key in other memory must still hit (keys are stored inline).
- `CHECK(log.destroyed == 0);` — Rejected puts leave ownership with the caller.
- `CHECK(text_cache_put(cache, 0, str_make(big, TEXT_CACHE_MAX_KEY_BYTES), make_value(2)) == ERR...` — Exactly the maximum length is cacheable.
- `static size_t colliding_keys(char bufs[][32], StrSlice *out, size_t count) {` — Finds `count` distinct keys that all map to the same set as key 0.
- `for (size_t i = 0; i < TEXT_CACHE_WAYS; i++) {` — All colliding keys coexist and resolve to their own values.
- `CHECK(text_cache_get(cache, 0, keys[0]) == values[0]);` — Touch key 0 so key 1 becomes the least recently used.
- `CHECK(text_cache_get(cache, 0, keys[1]) == NULL);` — Evicted.
- `CHECK(text_cache_get(cache, 0, keys[0]) == values[0]);` — Survived.
- `CHECK(text_cache_put(cache, 0, key, first) == ERR_OK);` — Same object: kept.
- `CHECK(text_cache_put(cache, 0, key, second) == ERR_OK);` — New object: old one released.
- `const int inserted = 5000;` — Far more than capacity (a long chat session).
- `CHECK((int)stats.count + log.destroyed == inserted);` — Nothing leaked or lost.
- `CHECK(text_cache_put(cache, 0, str_from_cstr("again"), make_value(1)) == ERR_OK);` — Usable after clear.
- `text_cache_destroy(&cache);` — Second destroy is a no-op.

## `test_theme.c`
- **File overview:** Part 11 unit tests: VS Code theme presets, bounded JSONC theme importer, color parsing, fallback derivation, ID sanitization, and user preferences.
- `CHECK(strcmp(ui_theme_active()->id, "dark-plus") == 0);` — Default theme is Dark+.
- `for (size_t i = 0; i < count; i++) {` — Every preset has a unique non-empty id, name, and matching luminance sign.
- `Clay_Color on_white = ui_theme_contrast_text((Clay_Color){255, 255, 255, 255});` — Contrast helper picks dark text on white and white text on black.
- `CHECK(!theme_json_parse_hex_color(str_from_cstr(""), &c));` — Reject invalid formats.
- `const char *doc =` — Includes UTF-8 BOM, // and /* */ comments, trailing commas, and "type" appearing after "colors" (common in real VS Code themes).
- `CHECK(ui_theme_luminance(theme.text_on_accent) < 60.0f);` — #88C0D0 is bright: auto-derived button text must be dark for contrast!
- `const char *doc = "{ \"colors\": { \"editor.background\": \"#FAFAFA\" } }";` — Only sets editor.background (no "type"): importer detects light theme from luminance and derives readable dark text and muted surfaces.
- `CHECK(theme_json_parse(str_make("", 0), str_from_cstr("x"), &theme) != ERR_OK);` — Empty, non-object, missing colors/tokenColors, trailing garbage.
- `CHECK(theme_json_parse(str_make("{\"colors\":{\"\xFF\":\"#000\"}}", 23), str_from_cstr("x"),...` — Invalid UTF-8.
- `char deep[256];` — Nesting deeper than THEME_JSON_MAX_DEPTH (32) must be rejected cleanly.
- `size_t huge_len = THEME_JSON_MAX_BYTES + 16u;` — Oversized input (> 512 KiB) rejected before parsing.
- `CHECK(ui_prefs_parse(str_from_cstr("{\"theme\":\"monokai\",\"zoom_pct\":999}"), &parsed));` — Zoom clamping on out-of-range values.
- `const char *tmp = "/tmp/clack_test_prefs.json";` — Save + load file round-trip.

## `test_totp.c`
- **File overview:** Part 15 unit tests: TOTP two-factor codes (crypto/totp.h) against the RFC 4226 / RFC 6238 test vectors, replay protection, base32, the provisioning URI, and the QR encoder that shows it (core/qr.h).
- **File overview:** HMAC-SHA1 needs OpenSSL: without it the code tests are skipped (and the hub does not offer 2FA), the rest still run.
- `static const struct {` — Appendix B, SHA1 column (8 digits).
- `uint64_t again = 0;` — The same code cannot be used twice.
- `CHECK(totp_verify(RFC_SECRET, code_prev, now, 0, &again) == ERR_OK && again == step_now - 1u);` — One step of drift is accepted, five are not.
- `CHECK(totp_verify(RFC_SECRET, code_prev, now, step_now, &again) == ERR_AUTH_FAILED);` — An older code after a newer one was used is a replay too.
- `char tiny[32];` — 32 characters need 33 bytes.
- `CHECK(small[0] == '\0');` — No partial secret left behind.
- `static const uint16_t QR_FORMAT_M[8] = {0x5412, 0x5125, 0x5E7C, 0x5B4B, 0x45F9, 0x40CE, 0x4F9...` — QR: decode what the encoder drew (format bits and a version 1..2 byte segment), so the test does not trust the encoder's own tables.
- `static const uint16_t QR_FORMAT_M[8] = {0x5412, 0x5125, 0x5E7C, 0x5B4B, 0x45F9, 0x40CE, 0x4F9...` — Level M format words (after the 0x5412 mask), ISO/IEC 18004 table C.1.
- `static void qr_check_format(const QrCode *qr) {` — Both copies of the 15 format bits, most significant first, as {x, y}.
- `CHECK(qr_is_dark(qr, 8, s - 8u));` — The dark module.
- `static void qr_read_codewords(const QrCode *qr, uint8_t *out, size_t count) {` — Reads the first `count` data codewords in the standard zigzag order.
- `right = 5;` — Skip the vertical timing column.
- `CHECK((cw[0] >> 4) == 0x4u);` — Byte mode.
- `CHECK(qr_is_dark(&qr, 0, 0) && qr_is_dark(&qr, 6, 6) && !qr_is_dark(&qr, 1, 1) && qr_is_dark(...` — Finder pattern corners: a dark 7x7 ring with a light ring inside.
- `CHECK(!qr_is_dark(&qr, 7, 7));` — Separator.
- `for (uint32_t i = 8; i < qr.size - 8u; i++) {` — Timing patterns alternate.
- `CHECK(!qr_is_dark(&qr, qr.size, 0));` — Outside the symbol.
- `qr_check_payload("hello clack", 1);` — 1-M holds up to 14 bytes.
- `qr_check_payload("otpauth://totp/a:b?x=1", 2);` — 22 bytes: 2-M holds up to 26.
- `char uri[TOTP_MAX_URI_BYTES];` — A real provisioning URI fits.

## `test_unfurl.c`
- **File overview:** Unit tests for Part 12 client-side link unfurling: URL validation, strict SSRF IPv4/IPv6 blocking, OpenGraph HTML parsing, and entity sanitization.
- `CHECK(!unfurl_parse_url(str_from_cstr("file:` — Rejected URLs: unsafe schemes, userinfo, control chars, bad ports.
- `CHECK(unfurl_ipv4_is_public(v4(93, 184, 216, 34)));` — Public IPv4 allowed.
- `CHECK(!unfurl_ipv4_is_public(v4(127, 0, 0, 1)));` — Loopback, RFC1918, link-local / cloud metadata, CGNAT, multicast, reserved blocked.
- `uint8_t ip6[16];` — IPv6 checks via inet_pton.
- `CHECK(inet_pton(AF_INET6, "::ffff:93.184.216.34", ip6) == 1);` — IPv4-mapped public address is allowed.
- `struct sockaddr_in sin;` — sockaddr wrapper check.
- `UnfurlMetadata meta;` — Live fetch against loopback must fail immediately due to SSRF check.
- `CHECK(strcmp(meta.description, "E2EE threads & 'markdown'!") == 0);` — Bidi stripped & spaces collapsed.
- `const char *fallback_html =` — Fallback to <title> and reject unsafe og:image scheme.

## `test_unicode.c`
- **File overview:** Grapheme clusters, emoji detection, bidi classes and the display sanitizer (Part 4: "Unicode spoofing & rendering DoS").
- `return 9999;` — No progress: a bug.
- `CHECK(is_one_cluster("\U0001F468‍\U0001F469‍\U0001F467‍\U0001F466"));` — Family.
- `CHECK(is_one_cluster("\U0001F44D\U0001F3FD"));` — Skin tone.
- `CHECK(is_one_cluster("\U0001F1E7\U0001F1F7"));` — Flag.
- `CHECK(is_one_cluster("1️⃣"));` — Keycap.
- `CHECK(is_one_cluster("❤️‍\U0001F525"));` — Heart on fire.
- `CHECK(is_one_cluster("\U0001F469\U0001F3FB‍❤️‍\U0001F48B‍\U0001F468\U0001F3FC"));` — Kiss with two skin tones: 10 code points, still one cluster.
- `CHECK(count_clusters("\U0001F1E7\U0001F1F7\U0001F1FA") == 2);` — Three regional indicators: a flag and a lone indicator.
- `CHECK(count_clusters("\U0001F1E7\U0001F1F7\U0001F1FA\U0001F1F8") == 2);` — Two flags back to back stay two flags.
- `CHECK(count_clusters("a‍b") == 2);` — A ZWJ followed by a letter does not glue them.
- `CHECK(count_clusters("é") == 1);` — e + combining acute.
- `CHECK(count_clusters("각") == 1);` — Hangul jamo L V T.
- `CHECK(count_clusters("각") == 1);` — LV syllable + T.
- `CHECK(count_clusters("कि") == 1);` — Devanagari ka + vowel sign i.
- `CHECK(count_clusters("שָׁ") == 1);` — Hebrew shin + points.
- `CHECK(unicode_prev_grapheme(text, len, len - 1) == 1);` — Skips the whole thumbs-up.
- `CHECK(!unicode_cluster_is_emoji(str_from_cstr("❤")));` — Text presentation.
- `CHECK(!unicode_cluster_is_emoji(str_from_cstr("\U0001F600︎")));` — Forced text.
- `CHECK(!unicode_cluster_is_emoji(str_from_cstr("\U0001F1E7")));` — Lone indicator.
- `CHECK(!unicode_cluster_is_emoji(str_from_cstr("©")));` — (c) as text.
- `CHECK(unicode_bidi_class(0x05D0) == BIDI_RTL);` — Alef (Hebrew).
- `CHECK(unicode_bidi_class(0x0627) == BIDI_RTL);` — Alef (Arabic).
- `CHECK(unicode_bidi_class(0x4E2D) == BIDI_LTR);` — CJK.
- `const char *spoof = "invoice" "\xE2\x80\xAE" "txt.exe";` — "Trojan Source"-style: an RLO makes "txt.exe" look like "exe.txt".
- `char zalgo[1 + 200 * 2 + 1];` — "Zalgo": 200 combining marks on one letter.
- `zalgo[2 + i * 2] = (char)(0x80 + (i % 0x30));` — U+0300..U+032F.
- `const char *vietnamese = "Việt Nam ế";` — Legit text keeps its marks.
- `char chain[100 * 7 + 1];` — 100 faces joined by ZWJ are one cluster; it is cut to the cap.
- `const char *kiss = "\U0001F469\U0001F3FB‍❤️‍\U0001F48B‍\U0001F468\U0001F3FC";` — Standard sequences are untouched.
- `CHECK(n == 2);` — 2 + 4 bytes do not fit in 5: the emoji is dropped whole.
- `CHECK(!unicode_is_break_anywhere(0xAC00));` — Hangul keeps words together.
- `static void test_emoji_table_entries_are_valid(void) {` — --- Emoji table -------------------------------------------------------------
- `CHECK(emoji_find(str_from_cstr(e->name)) == (int32_t)i);` — Names are unique: looking one up finds this very entry.
- `CHECK(emoji_find(str_from_cstr("Smile")) == -1);` — Names are lowercase.
- `CHECK(emoji_find(str_make("smilex", 5)) == smile);` — Length-tracked.
- `CHECK(!emoji_name_is_valid(str_from_cstr("abcdefghijklmnopqrstuvwxyz0123456")));` — 33.
- `CHECK(unicode_bidi_type(0x05D0) == BIDI_T_R);` — Hebrew Alef.
- `CHECK(unicode_bidi_type(0x0627) == BIDI_T_AL);` — Arabic Alef.
- `CHECK(unicode_bidi_type(0x0665) == BIDI_T_AN);` — Arabic-Indic 5.

## `test_unread_divider.c`
- **File overview:** Part 14A: "New messages" divider, mark-unread cursor math, unread channel cycling, plus the pure typing / pins / receipts tables behind them.
- `CHECK(unread_divider_index(&w, 10, SELF) == 1);` — Above id 11.
- `CHECK(unread_divider_index(&w, 11, SELF) == 3);` — Own message 12 skipped.
- `CHECK(unread_divider_index(&w, 13, SELF) == UNREAD_NO_DIVIDER);` — All read.
- `CHECK(unread_divider_index(&w, 0, SELF) == 0);` — Nothing read yet.
- `w.has_older = true;` — The first unread lies above the loaded slice: no divider in the window.
- `CHECK(unread_divider_index(&w, 9, SELF) == 0);` — Watermark + 1 == first id.
- `w.has_older = false;` — Only our own messages after the watermark: no divider.
- `char nonce_body[] = "pending";` — Pending (unconfirmed) rows never carry the divider.
- `CHECK(unread_next_channel(counts, 5, 3, true) == 1);` — Wraps.
- `CHECK(unread_next_channel(counts, 5, 1, false) == 3);` — Wraps backward.
- `CHECK(unread_next_channel(only_current, 3, 1, true) == SIZE_MAX);` — Skips current.
- `CHECK(typing_expire(&t, 6000));` — PEER expires after 5 s.
- `CHECK(typing_on_message(&t, 5, 3));` — Posting clears immediately.
- `CHECK(typing_should_send(&t, 5, 10000));` — Own throttle: at most once per 3 s per channel; sending resets it.
- `CHECK(typing_should_send(&t, 6, 13001));` — New channel.
- `for (uint64_t u = 10; u < 10 + 3 * TYPING_MAX_ENTRIES; u++) {` — Flooding peers cannot grow the table past its cap.
- `const char *accent[] = {"\xC3\xA9\xC3\xA9\xC3\xA9"};` — Truncation never splits a multi-byte UTF-8 sequence.
- `const char *accent[] = {"\xC3\xA9\xC3\xA9\xC3\xA9"};` — "ééé"
- `size_t len = typing_format_line(accent, 1, out, 4);` — Room for 3 bytes.
- `pins_apply(&t, &a, true);` — Re-applying an existing pin does not add a row.
- `CHECK(receipts_seen_by(&t, 5, 20, SELF, users, 4) == 1 && users[0] == PEER);` — Self excluded.
- `peer.last_read_id = 10;` — Mark unread moves a cursor backward; the newer value replaces the old.

## `test_update_manifest.c`
- **File overview:** Part 22: the updater must refuse a tampered, re-signed, downgraded, replayed or oversized manifest before anything touches disk.
- `size_t body_len = strlen(BODY);` — Flip every byte of the body in turn: each one must break the signature.
- `char evil[sizeof(BODY) + 8];` — Redirecting the download to another host is a body change too.
- `CHECK(m.artifact_count == 0);` — Untouched on failure.
- `char good[UPDATE_MAX_MANIFEST_BYTES];` — Claiming the pinned key's id with the attacker's signature fails too.
- `CHECK(update_manifest_verify(bytes_make((const uint8_t *)good, len), NULL, 0, &m) == ERR_CRYP...` — No pinned keys at all: nothing is trusted.
- `policy = stable_policy();` — A genuine but old manifest replayed after sequence 8 was seen.
- `policy = stable_policy();` — Freeze: the same manifest served after it expired.
- `CHECK(verify(raw, len, &release, &m) == ERR_MALFORMED_PACKET);` — Authentic, yet still parsed strictly.
- `expect_body_refused(body);` — Not https.
- `expect_body_refused(body);` — Over the artifact cap.
- `expect_body_refused(body);` — Platform is a strict name.
- `expect_body_refused(body);` — Short digest.
- `expect_body_refused(body);` — Unknown key.
- `expect_body_refused(body);` — Duplicate key.
- `expect_body_refused(body);` — Unknown format.
- `expect_body_refused(body);` — No artifacts.
- `expect_body_refused(body);` — CR is a control byte.
- `CHECK(verify(raw, len - 1u, &release, &m) == ERR_MALFORMED_PACKET);` — No final LF.
- `char extra[UPDATE_MAX_MANIFEST_BYTES];` — Text after the signature line is never accepted.

## `test_updater.c`
- **File overview:** Part 22: updater policy, rollback state and verified download sink. Network-free: drives the same functions updater_check / _download use.
- `len = make_manifest(sk, "0.3.0", 9, digest, raw, sizeof(raw));` — An older, genuinely signed manifest replayed later is refused, and does not lower the stored sequence.
- `uint8_t other_pk[UPDATE_PUBLIC_KEY_BYTES];` — A manifest from another key never reaches policy and writes nothing.
- `UpdaterConfig keyless = cfg;` — A build with no pinned key fails closed before any network.
- `CHECK(strstr(path, hex) != NULL);` — Named by digest, never the URL.
- `CHECK(updater_sink_open(dir, &a, &sink) == ERR_OK);` — Tampered bytes of the right size: deleted, not renamed.
- `CHECK(updater_sink_open(dir, &a, &sink) == ERR_OK);` — More bytes than signed: refused at the write.
- `CHECK(updater_sink_open(dir, &a, &sink) == ERR_OK);` — Short download.
- `CHECK(plat_rmdir(dir) == 0);` — Nothing partial is left behind.

## `test_virtual_list.c`
- `VirtualRange r = virtual_list_range(h, 100, 400.0f, 100.0f, 0.0f);` — Viewport 100 px at scroll 400: rows 20..24 are visible.
- `r = virtual_list_range(h, 100, 400.0f, 100.0f, 40.0f);` — Overscan adds rows on both sides.
- `VirtualRange r = virtual_list_range(h, 3, 0.0f, 1000.0f, 0.0f);` — Everything fits.
- `r = virtual_list_range(h, 3, 15.0f, 5.0f, 0.0f);` — Inside the tall middle row.
- `CHECK(r.end - r.first < 80);` — Layout cost depends on the viewport, not the count.
- `CHECK(virtual_list_index_at(h, 4, 999.0f, &top) == 3 && top == 60.0f);` — Clamped.

## `test_workspace_manager.c`
- **File overview:** Part 13: the client's workspace list (ui/model/settings/workspace.c): the saved file is hostile input, no credential is ever written, one entry per (hub identity, user id), and clack://invite links.
- `char dir[TEST_TMP_PATH_BYTES];` — Through the file system (atomic save).
- `"clack-workspaces v1\nalice h:1 0 0\n",` — Too few fields.
- `"clack-workspaces v1\n../x h:1 0 0 - \n",` — Bad user.
- `"clack-workspaces v1\nalice h/x:1 0 0 - \n",` — Bad host.
- `"clack-workspaces v1\nalice ::1:1 0 0 - \n",` — Unbracketed v6.
- `"clack-workspaces v1\nalice h:1 2 0 - \n",` — TLS flag.
- `"clack-workspaces v1\nalice h:1 0 -5 - \n",` — User id.
- `"clack-workspaces v1\nalice h:1 0 99999999999999999999 - \n",` — Overflow.
- `"clack-workspaces v1\nalice h:1 0 0 0123 \n",` — Short identity.
- `"clack-workspaces v1\nalice h:1 0 0 " FP_A "X \n",` — Long identity.
- `"clack-workspaces v1\nalice h:1 0 0 - a\x01b\n",` — Control char in name.
- `"clack-workspaces v1\nalice h:1 0 0 - \nalice h:1 0 0 - \n",` — Duplicate endpoint.
- `"clack-workspaces v1\nalice h:1 0 7 " FP_A " \nbob h:2 0 7 " FP_A " \n",` — Same identity twice.
- `"clack-workspaces v1\nalice h:1 0 0 - \xff\n",` — Invalid UTF-8.
- `char text[WORKSPACE_FILE_MAX_BYTES];` — More than WORKSPACE_MAX entries.
- `WorkspaceEntry alias = entry("alice", "10.0.0.5", 7200, 42, FP_A);` — The same account on the same hub, reached through another address.
- `WorkspaceEntry other_hub = entry("alice", "b.example", 7200, 42, FP_B);` — Same user id on a different hub is a different workspace.
- `WorkspaceEntry bob = entry("bob", "a.example", 7200, 43, FP_A);` — Another user on the first hub too.
- `snprintf(a.name, sizeof(a.name), "Renamed");` — Updating an entry in place keeps its slot.
- `for (uint32_t i = 0; list.count < WORKSPACE_MAX; i++) {` — A full list refuses more.
- `AccountRef a = {.port = 7200};` — Two workspaces never share a database (nor its "-media" cache next to it).

## `test_card.c`, `test_bot_auth.c`, `test_slack_payload.c`, `test_slash_command.c`
- **File overview:** Card limits and normalization, token and webhook secrets and callback signatures, Slack payload conversion, and splitting composer text into a command.

## `test_screen_frame.c`
- **File overview:** Captured frames with wrong sizes, strides, lengths and crops are refused; good ones keep their shape and colors.

## `test_sso_flow.c`
- **File overview:** The browser sign-in flow against `tests/fake_idp.h`, which checks the PKCE verifier against the challenge as a provider would. Covers wrong `state`, refusals, timeouts, cancel, bad provider replies and unsafe URLs.

## `test_saml_response.c`
- **File overview:** SAML answers signed by `tests/saml_signer.h`, which writes canonical XML by hand and so checks libxml2's canonicalization independently. Covers algorithms, certificates, every claim, clocks, tampering, signature wrapping and hostile XML.
- `static void test_real_keycloak_response(void) {` — A recorded answer from Keycloak 26 (a throwaway realm). Flipping bits in it must never change who signs in. Some flips are still accepted, for example in the ignored KeyInfo.
