# `tests/integration/` Notes

Extracted code comments for `tests/integration/`, anchored by file and nearby symbol.

## `test_client_abi.c`
- **File overview:** Part 22: libclack_client through its public header only, against a real in-process hub: register, receive #general, message another client, resume with the session token, and refuse a hub with the wrong identity.
- `typedef struct {` — What one companion has seen so far.
- `CHECK(clack_client_connect(c, &bad) == CLACK_E_INVALID_ARG);` — Old / wrong struct_size.
- `uint8_t token[CLACK_SESSION_TOKEN_BYTES];` — Resume with the session token, pinning the identity seen first.
- `CHECK(clack_client_session_token(alice, token) == CLACK_E_NOT_CONNECTED);` — Handed over once.
- `uint8_t wrong[CLACK_IDENTITY_BYTES];` — A different pinned identity: the hub is refused before signing in.

## `test_auth_refused.c`
- **File overview:** A refused first sign-in with a translated UI. Resetting the unused account reloads the language catalog, so the refusal text (a pointer into the old catalog) must be copied first; under ASan the old code aborts with a heap-use-after-free.
- `static void test_key_change_is_explained_without_sign_in(SDL_Renderer *renderer) {` — A changed hub key must be explained when only the chats are open, not just on the sign-in screen; an ordinary disconnect shows nothing. The banner is found through its text render command, because Clay keeps element data from earlier frames.
- `static void test_no_keychain_notice_in_ui(SDL_Renderer *renderer) {` — Verifies that the welcome screen (wide and narrow, sign-in and register) and the Account settings tab render `app_auth_ephemeral_cache_notice` whenever `--no-keychain` is active (or no OS keychain is available), omit it when the keychain is used, and produce zero Clay layout errors.
- `static void test_no_keychain_starts_with_empty_cache(void) {` — Opens a `--no-keychain` encrypted local database twice at the same path and verifies the second launch replaces the unreadable cache with a fresh empty one.

## `test_cache_rollback.c`
- **File overview:** The local database replaced by an older copy, run through the client's real open and close. The file defines the `keychain_*` functions itself, so the linker never takes the real backend and no test touches the user's keychain.
- `static uint32_t run_session(Fixture *f, uint64_t new_message_id) {` — One launch: open, count the stored messages, optionally add one, close. Returns the count found at open; the notice flag is put back after the close for the caller to check.
- `static void test_normal_restarts_keep_history(void) {` — Includes a session that ends without the closing step, like a crash: it must not be reported.
- `static void test_copies_without_a_generation_are_older(void) {` — A plaintext file with a forged high generation is still refused.
- `static void test_deleted_file_starts_over_quietly(void) {` — Deleting the file resets nothing in the keychain, so a copy from before the deletion is still caught.

## `test_key_change.c`
- **File overview:** A DM contact's key changes, run through the client's real handlers. Send must keep the draft and show the reason, the Forward and Snippet dialogs must stay open with it, and accepting the key must release queued messages. The transport is started but never connected: its queue only has to accept the commands.

- `static void check_group_names_unreachable_members(AppState *state) {` — Channel members we cannot give our key to must be named, three at most, until the key is published or accepted. Ourselves, bots and deleted accounts are never listed. The catalog is cleared first, because app_init picks the language of the machine.
- `static void check_dismissal(AppState *state) {` — Dismissing covers the members present at that moment: a later keyless member and a changed key must still be shown.
- `static void test_late_accept_unlocks_group_and_dm(SDL_Renderer *renderer) {` — Verifies that SKDMs and group/DM POST + EDIT envelopes arriving while a peer's key change is unaccepted are buffered, then immediately installed/replayed into both `MessageWindow` and SQLite (including FTS5) when accepting via `KEY_NOTICE_TRUST_KEY_ID` or `ACCT_ACT_PROFILE_TRUST_KEY`, and that subsequent messages on the same epoch decrypt cleanly.
- `static void test_sender_retires_own_chain_when_peer_key_changes(SDL_Renderer *renderer) {` — Verifies that receiving a changed peer identity key retires any outgoing `own` Sender Key chain distributed to that peer's old key, skips them while untrusted, and distributes to their new key once trusted.
- `static void test_restart_resync_recovers_locked_history(SDL_Renderer *renderer) {` — Simulates restarting with locked placeholders on disk (`e2ee_needs_resync = true`) and verifies that accepting the key triggers a filtered resync that replaces locked messages without corrupting pre-key-change messages.

## `test_unreads_view.c`
- **File overview:** Clicks routed by element id through the real hit classifier and click handler: All Unreads opens a page, a row opens its conversation, a message behind the page counts as unread, and opening one centre page closes the others.

## `test_dm_replay.c`
- **File overview:** A hostile hub re-sending old DM envelopes, run through the client's real handler (app_e2ee_on_message) with a real store. It links the client's own object files, because the original bug was a tested check that nothing called.
- `static AppState *open_bob(const char *path) {` — Opening the same path twice stands in for restarting the app. The channel is muted so no desktop notification is raised.
- `for (uint64_t id = 13u; id < 113u; id++) {` — More messages than the old 64-entry window held.
- `static void test_forgery_does_not_burn_the_original(const char *path) {` — A tampered copy delivered first must not make the genuine envelope look like a replay.

## `test_hub.c`
- **File overview:** Integration tests: a real hub on localhost with real client transports.
- **File overview:** Session tokens: first login issues one; reclaiming a name requires it. Authorization: non-members cannot post, sync or invite. Load: 50 concurrent clients posting to 5 channels; every client must see every channel in the same, strictly increasing order with no gaps. Backfill: a client offline for a while gets exactly the missed messages on reconnect, with no duplicates. Set CLACK_BACKFILL_GAP_S=60 to run the full 60-second scenario from the plan (default: 1 s). Rate limiting, presence, and hostile raw-socket clients. Attachments (Part 3): upload/download over the data link, digest verification, proof of possession and membership-based access. Accounts and profiles (Part 5): register/login with passwords, signed expiring tokens (tampered and expired ones are refused), lockout after repeated wrong passwords, sign-out revocation, hub identity pinning, live profile updates, and avatar cache invalidation by content digest (unchanged avatars keep their digest; metadata is stripped).
- `#define LOAD_PER_CHANNEL  10u` — Messages each client posts to each channel.
- `#define BACKFILL_MESSAGES 600u` — More than two SYNC pages.
- `#define TEST_PASSWORD     "correct horse battery"` — Every test account uses this password unless a test says otherwise.
- `typedef struct {` — Hub runner
- `int64_t session_ttl_ms;` — 0 = the hub default; set before runner_start.
- `const char *db_path;` — NULL = in memory; a file survives a restart.
- `static bool runner_make_blob_dir(HubRunner *r) {` — Every hub gets a fresh, private blob directory under $TMPDIR.
- `int n = snprintf(cmd, sizeof(cmd), "rm -rf '%s'", r->blob_dir);` — Only ever a directory this test created with mkdtemp.
- `config.password_cost = AUTH_COST_MIN;` — Cheap Argon2id and no registration throttle: tests create many accounts.
- `typedef struct {` — Client harness (mirrors the app's sync/dedupe rules)
- `uint64_t last_id;` — Dedupe watermark: ids <= this are duplicates.
- `uint64_t order_hash;` — Fingerprint of the id sequence.
- `char password[PASSWORD_MAX_BYTES + 1];` — Part 5: how to sign in when there is no token.
- `bool is_registered;` — LOGIN instead of REGISTER.
- `bool has_reset_code;` — RESET with this code (wins over the rest).
- `bool has_identity;` — The hub key pinned on first contact.
- `uint32_t new_identities;` — SECURED events that reported a first-use key.
- `uint64_t watch_profile_id;` — Profiles: the last one seen for watch_profile_id.
- `uint64_t watch_user_id;` — Presence of this user is tracked below.
- `int watch_online;` — -1 unknown, 0 offline, 1 online.
- `uint32_t uploads_done;` — Attachments.
- `uint8_t *fetched;` — Last fetched blob (owned).
- `uint32_t emotes_seen;` — Emoji (Part 4).
- `uint32_t reactions_active;` — Events with is_active, minus removals.
- `uint32_t call_rings;` — Calls (Part 6).
- `uint32_t acks_seen;` — Optimistic send ACK (Part 7).
- `while (transport_send(c->transport, cmd) == ERR_QUEUE_FULL) {` — A full command queue is back-pressure, not an error: retry.
- `if (ch != NULL && !ch->is_syncing) {` — At most one sync in flight per channel (same rule as the app).
- `ch->order_hash = (ch->order_hash ^ id) * 1099511628211ull;` — FNV-1a step.
- `c->fetched = evt->data.blob.bytes;` — Take ownership.
- `static void client_connect(Client *c, uint16_t port) {` — Token if we have one, else LOGIN (known account) or REGISTER (new one).
- `typedef bool (*Cond)(Client *clients, size_t count, const void *arg);` — Pumps every client until cond() holds or the timeout expires.
- `static bool cond_all_synced(Client *cs, size_t n, const void *arg) {` — arg: const size_t * = channels every client must have, all synced.
- `static bool cond_refused_or_welcomed(Client *cs, size_t n, const void *arg) {` — Tests
- `static void attempt(Client *c, uint16_t port) {` — Connects a client and waits until it is welcomed or refused for good.
- `static ErrCode try_sign_in(uint16_t port, const char *name, const char *password, bool is_reg...` — One sign-in attempt with these credentials; returns the refusal (ERR_OK when welcomed). Copies token and pin back so later attempts can use them.
- `CHECK(alice.has_token && alice.user_id != 0);` — REGISTER issued a session token.
- `CHECK(alice.new_identities == 1);` — First contact: the hub key was reported for pinning.
- `CHECK(try_sign_in(hub.port, "alice", "another password", true, NULL) == ERR_NAME_TAKEN);` — The name is taken; registering it again never touches the account.
- `CHECK(try_sign_in(hub.port, "alice", "wrong password!", false, NULL) == ERR_AUTH_FAILED);` — Wrong password and unknown account get the same answer.
- `Client again = {0};` — The right password signs in as the same account, with a fresh token.
- `Client forger = {0};` — A forged token is refused.
- `static void test_login_lockout(void) {` — Repeated wrong passwords lock the account for a while, even against the right password; the lock is per account, not per connection.
- `sleep_ms(2200);` — The first lock lasts 2 s.
- `static void test_tokens_tampered_and_expired(void) {` — Tokens are signed and expire: any changed byte, or an expired token, is refused.
- `Client fresh = alice;` — The untouched token works before it expires.
- `static void test_sign_out_revokes_session(void) {` — Signing out revokes the session on the hub: every connection that used it is closed and the token stops working; other sessions are unaffected.
- `cs[1] = cs[0];` — A second connection with the same token.
- `Client other = {0};` — A separate password sign-in: its own session.
- `static void test_token_refresh_slides_expiry(void) {` — A token past half its lifetime is renewed on use: WELCOME carries a new token for the same session, the old one stops working, and the new one outlives the original expiry. A young token is not renewed.
- `Client young = first;` — Its token changes only if WELCOME brings a new one.
- `sleep_ms(1200);` — 800 ms left of 2000: due for a refresh.
- `Client old = first;` — The replaced secret no longer matches.
- `sleep_ms(1000);` — Past the first token's expiry, inside the new one's.
- `static void test_password_reset_with_code(void) {` — An operator-issued code sets a new password once: every session of the account is revoked and its open connections closed; the code cannot be reused and a wrong code is refused.
- `attempt(&online, hub.port);` — Stays connected with the old session.
- `Client stale = online;` — Its session was revoked by the reset.
- `static void test_hub_identity_is_pinned(void) {` — A client that pinned one hub's key refuses a different hub at that address before sending any credential, and stops retrying.
- `Client back = alice;` — Same hub again: the pin matches, not "new".
- `HubRunner impostor = {0};` — A fresh hub has a fresh identity key.
- `static void test_token_reclaims_identity(void) {` — Full reclaim flow on a fresh hub, keeping the token in one Client struct.
- `client_connect(&alice, hub.port);` — has_token is still set.
- `client_send(&cs[1], secret, "let me in");` — Bob is not a member: every channel operation is refused.
- `client_invite(&cs[0], secret, "bob");` — After an invite he receives the channel and its history.
- `static void client_open_dm(Client *c, uint64_t user_id) {` — Direct messages (protocol v6)
- `static Tracked *client_dm(Client *c, uint64_t a, uint64_t b) {` — The DM between a and b as `c` sees it (NULL when it has none).
- `static bool cond_dm_synced(Client *cs, size_t n, const void *arg) {` — arg: Client * pair whose DM must be synced on both sides.
- `uint32_t errors = cs[0].error_count + 1u;` — Even a member cannot widen a DM.
- `client_open_dm(&cs[0], cs[1].user_id);` — The first OPEN_DM creates it for both people.
- `client_open_dm(&cs[1], cs[0].user_id);` — Opening it again, from either side, never makes a second one.
- `client_open_dm(&cs[0], cs[0].user_id);` — Notes to self, and an unknown user.
- `for (size_t i = 0; i < 3; i++) {` — A restarted hub knows the DM, its members and its history.
- `CHECK(client_dm_count(&again[1]) == 1);` — Alice's notes are hers alone.
- `size_t want = 1 + LOAD_CHANNELS;` — #general + the load channels.
- `client_pump(&cs[i]);` — Keep event queues moving while posting.
- `client_stop(&bob);` — Bob goes offline, keeping his watermark and token.
- `Tracked *ch = client_channel_named(&bob, "general");` — Reconnect: the server must send exactly what is above bob's watermark.
- `CHECK(runner_start(&hub, 5, 1));` — Burst of 5, then one per second.
- `CHECK(wait_for(cs, 1, cond_watch_online, NULL));` — Bootstrap shows walker online.
- `CHECK(wait_for(cs, 1, cond_watch_offline, NULL));` — Live presence update.
- `static int raw_connect(uint16_t port) {` — --- Hostile clients ---------------------------------------------------------
- `static bool raw_expect_closed(int fd) {` — True once the server has closed the socket (EOF), skipping its HELLO.
- `static void test_packets_before_auth_are_rejected(uint16_t port) {` — Completes the encrypted handshake, then skips AUTH and posts directly.
- `clack_write_u32_le(huge, UINT32_MAX);` — 4 GiB length prefix.
- `hostile_case(hub.port, weak_key, sizeof(weak_key));` — All-zero (low-order) X25519 key.
- `Client honest = {0};` — After all that abuse an honest client still gets in.
- `static Attachment make_attachment(const uint8_t *data, size_t len, const char *name) {` — --- Attachments (Part 3) ----------------------------------------------------
- `static void client_upload(Client *c, uint64_t channel_id, const Attachment *att, const uint8_...` — Uploads `data` described by `att` (which may lie about the digest).
- `CHECK(copy == NULL);` — Ownership moved into the command.
- `size_t len = 3u * PROTO_BLOB_CHUNK_BYTES + 7u;` — Several chunks plus a partial one.
- `client_upload(&cs[0], general, &att, data);` — Re-posting a blob alice already uploaded skips the bytes and still posts.
- `static void client_react(Client *c, uint64_t channel_id, uint64_t message_id, const char *nam...` — --- Emotes and reactions (Part 4) -------------------------------------------
- `client_fetch(&cs[1], &att);` — Emote blobs are visible to everyone, not only channel members.
- `client_add_emote(&cs[0], "party_parrot", &att, data);` — Names are unique.
- `Client late[1];` — A client that connects later learns every emote at login.
- `static uint64_t post_and_wait(Client cs[2], uint64_t channel_id) {` — Alice posts in #general; returns its id.
- `client_react(&cs[1], general, msg, "+1", true);` — Adding again changes nothing; removing is seen by both, with a newer seq.
- `client_react(&cs[0], general, msg, "not_an_emoji", true);` — Unknown names are refused; so is a message from another channel.
- `for (size_t i = 0; i < 21; i++) {` — Twenty distinct names per message, then the hub says no.
- `Client late[1];` — A client that syncs later gets the current reactions in its backfill.
- `typedef struct {` — Raw authenticated session for requests the transport would never send.
- `static void raw_send_auth(Link *link, const Client *who, ProtoAuthPurpose purpose, bool with_...` — with_token false sends a made-up token instead of the real one.
- `static ErrCode raw_session(uint16_t port, const Client *who, ProtoAuthPurpose purpose, bool w...` — Handshake, AUTH, then `request` once welcomed. Returns the link's final status: ERR_OK if still open at the deadline or after an error reply.
- `client_fetch(&cs[1], &att);` — Bob is not in #vault: the blob does not exist as far as he can tell.
- `Packet post = {0};` — Knowing the digest is not proof of possession: he cannot post it.
- `uint8_t forged[5000];` — Nor can he claim it by uploading different bytes under its digest.
- `client_invite(&cs[0], vault, "bob");` — Once invited to #vault, the same request succeeds.
- `Packet get = {0};` — Blob packets on a chat connection are a protocol violation.
- `RawCtx no_token = {0};` — A data connection never registers anyone and needs a real token.
- `Packet text = {0};` — Chat packets on a data connection are a protocol violation too.
- `static uint8_t *make_png(uint8_t seed, uint32_t w, uint32_t h, size_t *out_len) {` — --- Profiles and avatars (Part 5) --------------------------------------------
- `static uint8_t *make_png(uint8_t seed, uint32_t w, uint32_t h, size_t *out_len) {` — A w x h RGBA test picture: a gradient whose colors depend on `seed`.
- `static uint32_t png_crc(const uint8_t *data, size_t len) {` — PNG chunk CRC (ISO 3309), only to build a well-formed test file.
- `static uint8_t *png_with_metadata(const uint8_t *png, size_t len, size_t *out_len) {` — Splices a tEXt metadata chunk (like EXIF in a photo) right after IHDR.
- `size_t ihdr_end = 8u + 25u;` — Signature, then IHDR (4 + 4 + 13 + 4).
- `static bool cond_profile_rev(Client *cs, size_t n, const void *arg) {` — arg: const uint64_t * = the profile revision every client must have seen.
- `static void fetch_rendition(Client cs[2], const AvatarRef *ref, uint8_t **out, size_t *out_le...` — Downloads one rendition as bob and checks it against its digest.
- `cs[1].fetched = NULL;` — Ours now.
- `CHECK(!bytes_contain(png, len, TEST_METADATA));` — Metadata never survives.
- `uint64_t rev = 2;` — Accounts start at revision 1 (empty profile).
- `client_init(&cs[2], "carol");` — Someone connecting later gets it in the bootstrap.
- `static void test_avatar_cache_invalidation(void) {` — Avatar changes are announced as new digests; unchanged ones keep theirs, so clients (which cache by digest) download each picture exactly once.
- `client_set_profile(&cs[0], "", "out to lunch", "");` — A text-only change: new revision, same avatar digests (nothing to fetch).
- `size_t other_len = 0;` — A new picture: new digests, and the old renditions are gone.
- `uint8_t junk[3000];` — Something that is not a picture is refused and changes nothing.
- `NetCommand start = {0};` — Alice calls with Relay-Only privacy enabled.
- `CHECK(cs[1].call_relay_only && !client_has_peer_ip(&cs[1]) && cs[1].call_peer_udp_port == 0);` — Privacy invariant: peer IP & port MUST be zeroed in Relay-Only mode.
- `NetCommand acc = {0};` — Bob accepts.
- `CHECK(cs[0].call_relay_only && !client_has_peer_ip(&cs[0]) && cs[0].call_peer_udp_port == 0);` — Caller wanted relay-only, so effective mode MUST stay relay-only with 0 peer IP.
- `CHECK(media_crypto_derive(mc_alice, cs[0].call_id, cs[0].call_peer_pubkey) == ERR_OK);` — Both derive MediaCrypto keys and exchange an encrypted UDP packet through the hub relay!
- `uint8_t hello[CALL_UDP_RELAY_HDR_BYTES] = {CALL_UDP_RELAY_MAGIC};` — Both legs send relay registration keepalive.
- `const uint8_t msg[] = "encrypted voice frame via hub relay";` — Alice seals an encrypted media frame and sends via relay -> Bob receives & decrypts.
- `NetCommand mst = {0};` — Mute state update + hangup.
- `static void test_direct_call_addresses(void) {` — The default dual-stack listener, one caller on IPv6 and one on IPv4: each must be told the address the other connects from.
- `CHECK(cs[1].acks_seen == 0);` — Peer receives the broadcast message without a private ACK.

## `test_part10.c`
- **File overview:** Part 10 integration test: group channel E2EE with Sender Keys through a live hub, with three real transports (alice, bob, carol).
- **File overview:** 1. Alice distributes her Sender Key to bob and carol (pairwise sealed, relayed and stored by the hub) and sends a group message both read. 2. Alice (the creator) removes carol. Everyone gets MEMBER_LEFT; the hub drops any later key addressed to carol and stops fanning out to her. 3. Alice rotates to a new epoch for bob only. Bob reads the next message; carol's old chain cannot decrypt it even given the ciphertext. 4. Bootstrap order: a reconnecting member receives stored Sender Keys before any channel history; the removed member receives none. 5. Permissions: only the creator can remove; anyone can leave. 6. Zero plaintext on the hub's disk (database and segment log).
- `typedef struct {` — A scripted client: records what the hub sends it.
- `uint32_t seq;` — Arrival order among all recorded events.
- `E2eePublicBundle bundles[8];` — Indexed by user id (small in tests).
- `if (c->channel_id == evt->data.channel.channel_id) {` — v15: the hub re-announces a channel when its member epoch changes; history is fetched once (a real client syncs from its cursor).
- `#define PUMP_UNTIL(clients, count, done)                 \` — Pumps until `done` or a 4 s timeout.
- `static void send_key(GroupClient *from, const SkChain *chain, uint64_t to_id) {` — Group crypto helpers (what app_group.c does, without the UI)
- `static bool install_key(GroupClient *reader, uint64_t sender_id, uint32_t epoch, SkReceiver *...` — Installs the newest key `reader` holds from `sender` for `epoch`.
- `static bool file_contains(const char *path, const char *needle) {` — Zero-plaintext check on the hub's files
- `pump(all, 3, 20);` — Let the SYNCs finish.
- `SkChain epoch1;` — 1. Epoch 1 to both members, then one message both read.
- `CHECK(bob.keys[0].seq < bob.msgs[0].seq);` — Key relayed before the message.
- `uint32_t forbidden_before = bob.forbidden_count;` — 2. Bob (not the creator) cannot remove anyone; alice removes carol.
- `sk_chain_wipe(&epoch1);` — 3. Rotation: alice retires epoch 1 and hands epoch 2 to bob. A key addressed to carol now is dropped by the hub.
- `CHECK(carol.msg_count == carol_msgs);` — No fan-out to a removed member.
- `CHECK(!read_text(&carol, &carol_rx1, alice.user_id, bob.msgs[1].ct, bob.msgs[1].ct_len, CANAR...` — Even holding the ciphertext, carol's old chain is useless.
- `uint32_t carol_forbidden = carol.forbidden_count;` — 4. Carol can no longer post there.
- `transport_stop(&bob.t);` — 5. Reconnect: bob's stored keys arrive before history; carol's are gone.
- `NetCommand leave = {.type = NET_CMD_LEAVE_CHANNEL};` — 6. Leaving needs no permission.
- `char seg_dir[320];` — 7. The hub never stored a readable byte of either message.

## `test_part11.c`
- **File overview:** Part 12 integration test (protocol v11): multi-client E2EE threads, "Also send to #channel", author-only edit/delete enforcement on hub & client, hub redaction of deleted ciphertext on sync, FTS5 update/purge in encrypted local SQLite, offline outbox deterministic flush across reconnect, and zero-knowledge hub disk verification.
- `const char *invitees[2] = {"bob", "carol"};` — Invite Bob and Carol.
- `SkChain alice_chain, bob_chain;` — Distribute Sender Keys (Alice -> Bob & Carol, Bob -> Alice & Carol).
- `SkChain alice_copy = {0};` — Bob installs Alice's receiver chain; Alice installs Bob's.
- `transport_stop(&carol.t);` — Disconnect Carol now so later we test Carol reconnecting & syncing AFTER deletion!
- `send_v2(&alice, &alice_chain, 1001u, PROTO_MSG_POST, 0, 0, false, CANARY_ORIG);` — 1. Alice posts root message R, Bob replies in thread (hidden), Alice replies with broadcast=true.
- `uint32_t before_forb = bob.forbidden_count;` — 2. Author-only enforcement on HUB: Bob tries to edit & delete Alice's root message -> ERR_FORBIDDEN!
- `send_v2(&alice, &alice_chain, 1003u, PROTO_MSG_EDIT, 0, root_id, false, CANARY_EDITED);` — 3. Alice edits her own root message & deletes her broadcast reply.
- `char bob_db_path[320];` — Bob opens every event from Alice/Bob and folds into an ENCRYPTED local SQLite DB.
- `SkReceiver bob_rx_self;` — Need a receiver for Bob's own message too.
- `int hits = 0;` — Verify FTS5 in Bob's encrypted SQLite: old pre-edit word & deleted word MUST have 0 hits; edited word has 1 hit!
- `CHECK(page.ids[0] == root_id && page.reply_counts[0] == 1u);` — 2 replies - 1 deleted = 1.
- `carol.msg_count = 0;` — 4. Reconnect Carol and sync from scratch: Hub MUST NOT serve deleted message `bcast_id`'s ciphertext!
- `char alice_db_path[320];` — 5. Offline queue flush across hub restart (deterministic FIFO order).
- `const char *queued_texts[3] = {CANARY_OFF_1, CANARY_OFF_2, CANARY_OFF_3};` — While hub is offline, Alice queues 3 messages in pending_outbox.
- `live_hub_start_in(&lh, false);` — Restart hub on the same persisted directory and reconnect Alice & Bob.
- `uint32_t bob_before_flush = bob.msg_count;` — Flush Alice's pending_outbox in FIFO order.
- `transport_stop(&alice.t);` — 6. Zero-knowledge hub disk check: NO canary plaintext anywhere in server.db or segment logs.
- `Attachment att1 = {0}, att2 = {0}, att_thread = {0};` — 1. Multi-image batch + text: img1 carries caption, img2 has empty text, FIFO order.
- `upload_v2(&alice, &alice_chain, root_id, true, "Thread reply w/ image", "reply.png", 0x33u, &...` — 2. Thread reply with text + attachment + broadcast=true.

## `test_part12.c`
- **File overview:** Part 13 integration tests (protocol v12): 1. Two hubs speaking native TLS 1.3 under the pinned-identity handshake: one on IPv4 127.0.0.1, one on IPv6 [::1]. Untrusted certificates and plaintext clients are refused. 2. The admin listener: GET /healthz (JSON) and GET /metrics (Prometheus), plus bounded handling of junk requests. 3. Invites: invite-only refusal, the bootstrap invite, a valid invite, refusal after max uses and after revocation (operator tools while the hub runs), and a live reload (SIGHUP path) closing registration. 4. --backup and --verify-backup through the clack_server binary, and a tampered backup failing verification. 5. One client with two workspaces (an account on each hub): E2EE DMs on both, independent unread counts, and no cross-workspace leakage: the token, pinned hub key and E2EE keys of one workspace are useless on the other, and neither hub stores any plaintext.
- `static bool write_self_signed(const char *cert_path, const char *key_path) {` — Certificates (generated per run; never checked in)
- `typedef struct {` — Hubs
- `static ErrCode test_reload(void *ctx, HubLiveSettings *out) {` — The hub's reload hook, as server/hub/config/ provides it to clack_server.
- `typedef struct {` — Clients
- `uint32_t e2ee_received;` — The workspace's unread count in this test.
- `NetCommand sync = {.type = NET_CMD_SYNC};` — Live delivery follows a sync.
- `const char *invite;` — NULL = none.
- `const uint8_t *token;` — NET_AUTH_TOKEN.
- `const uint8_t *pinned;` — NULL = trust on first use.
- `static ErrCode register_user(Client *c, const char *name, const Dial *base, const char *invit...` — Registers `name`; returns the error the hub answered with (ERR_OK = in).
- `static size_t http_request(uint16_t port, const char *request, char *out, size_t cap) {` — Admin HTTP
- `static char big[8192];` — An oversized header block is cut off, not buffered.
- `static bool both_have_dm(const Client *c) { return c->dm_channel_id != 0 && c->has_peer_key; }` — E2EE DM between two clients of one workspace
- `static void e2ee_exchange(Client *from, const E2eeIdentity *from_id, Client *to, const E2eeId...` — `from` sends `count` sealed DMs to `to`; `to` decrypts the last one.
- `for (int i = 0; i < 10; i++) {` — Let both syncs of the new DM finish.
- `static int run_server(char *const argv[]) {` — Backup through the binary
- `CHECK(run_server(backup) == 0);` — While the hub runs.
- `CHECK(run_server(backup) != 0);` — Refuses to write into a non-empty directory.
- `DIR *d = NULL;` — Tampering with any file fails verification.
- `static bool is_ipv6_loopback_available(void) {` — The scenario
- `Client plain = {0};` — A plaintext client against a TLS hub: never gets in.
- `Client untrusted = {0};` — A TLS client that does not trust this certificate (system roots only).
- `Client c = {0};` — No invite on an invite-only hub: refused, and told why.
- `CHECK(register_user(&c, "mallory", dial_a, "ABCDEFGHJKMNPQRSTVWX") == ERR_INVALID_INVITE);` — A made-up code.
- `CHECK(register_user(&c, "alice", dial_a, bootstrap) == ERR_OK);` — The bootstrap invite works once.
- `char code[PROTO_INVITE_CODE_CHARS + 1];` — An operator invite with two uses, created while the hub runs.
- `CHECK(register_user(&c, "dave", dial_a, code) == ERR_INVALID_INVITE);` — Used up.
- `CHECK(hub_create_invite(a->db_path, 0, 0, code, &id) == ERR_OK);` — A revoked invite.
- `Client bob = {0};` — bob creates an invite link in-app; frank joins with it.
- `g_reload_registration = PROTO_REGISTRATION_CLOSED;` — SIGHUP path: registration closes without a restart.
- `E2eeIdentity alice_id;` — One per workspace: never shared.
- `sign_in(&wa.alice, "alice", dial_a);` — Workspace A (IPv4, invite-only): alice & bob exist already.
- `CHECK(register_user(&wb.alice, "alice", dial_b, NULL) == ERR_OK);` — Workspace B (IPv6, open): the same person, a separate account.
- `client_drain(&wa.alice);` — Independent unread counts: each workspace saw only its own messages.
- `char hex_a[WORKSPACE_IDENTITY_HEX + 1];` — Distinct hub identities: one (identity, user) pair per workspace entry.
- `CHECK(strstr(text, TEST_PASSWORD) == NULL);` — No credential in the saved list.
- `Client cross = {0};` — No leakage: A's session token is refused by B...
- `d = *dial_b;` — ...and B's hub key is not A's: a client pinned to A never talks to B.
- `uint8_t wrong_key[E2EE_KEY_BYTES];` — A's DM key cannot open B's ciphertext.
- `CHECK(!tree_has(a->dir, "CANARY_WORKSPACE_A_77120") && !tree_has(b->dir, "CANARY_WORKSPACE_B_...` — Zero knowledge on both hubs, and no message of one on the other.
- `char bootstrap[PROTO_INVITE_CODE_CHARS + 1];` — First start of an invite-only hub with no accounts: one bootstrap code, once.
- `CHECK(hub_bootstrap_invite(b.hub, again, &is_created) == ERR_OK && !is_created);` — Open hub: none.

## `test_part14.c`
- **File overview:** Part 14A integration test (protocol v13): pins, typing indicators and read cursors against a live hub.
- **File overview:** Pins sync to every member, survive reconnect (bootstrap replay), are refused for non-members and capped per channel. TYPING fans out to other members only, is rate-limited per connection (extra packets are dropped silently) and is never persisted: it takes no message id and is not replayed on reconnect. READ_CURSOR syncs to the user's own devices (mark read and mark unread), reaches other members only when shared, is replayed on reconnect and is refused for non-members and future ids.
- `#define PIN_CAP       100u` — HUB_MAX_PINS_PER_CHANNEL.
- `uint64_t user_id;` — pinned_by, typing user or cursor owner.
- `NetCommand sync = {.type = NET_CMD_SYNC};` — The hub only fans live messages out to connections that have synced the channel.
- `static void client_reconnect_as(Client *fresh, const Client *from, uint16_t port) {` — A fresh connection for an already registered user (a second device or a reconnect). Only the token and name carry over; every counter restarts.
- `static void pump_until(Client **clients, size_t n, const uint32_t *counter, uint32_t want) {` — Pumps until `*counter` reaches `want` (or ~4 s pass).
- `typedef struct {` — --- Fixture: alice owns the channel, bob is invited, carol is an outsider.
- `static void post_messages(Fixture *f, uint32_t n) {` — Posts `n` messages as alice and waits until bob has them all.
- `static void test_pins_sync_and_reconnect(void) {` — --- Pins ----------------------------------------------------------------
- `send_pin(&f.bob, f.channel_id, m1, true);` — Bob pins; both members see it, the outsider does not.
- `send_pin(&f.alice, f.channel_id, m1, true);` — Pinning twice is a no-op: no second fan-out.
- `send_pin(&f.carol, f.channel_id, m1, false);` — Non-member and bogus targets are refused; nothing fans out.
- `send_pin(&f.alice, f.channel_id, m1, false);` — Unpin m1, then reconnect bob: the bootstrap replays exactly {m2}.
- `static void test_typing_fanout_rate_limit_and_ephemeral(void) {` — --- Typing --------------------------------------------------------------
- `for (int i = 0; i < 10; i++) {` — A burst of typing reaches bob exactly once; never the sender or carol.
- `send_typing(&f.carol, f.channel_id);` — Non-members are dropped silently (no error, no fan-out).
- `test_sleep_us(2100 * 1000);` — After the 2 s window the next one goes through.
- `post_messages(&f, 1);` — Ephemeral: typing consumed no message id and is not replayed.
- `static void test_read_cursor_sync(void) {` — --- Read cursors --------------------------------------------------------
- `Client alice2;` — A second device for alice.
- `send_cursor(&f.alice, f.channel_id, m3, false);` — Mark read (private): alice's other device follows, bob sees nothing.
- `test_sleep_us(600 * 1000);` — Mark unread from m1: the cursor moves backward on every device.
- `test_sleep_us(600 * 1000);` — Stay clear of the per-connection cursor bucket.
- `test_sleep_us(600 * 1000);` — Shared receipts reach the other member.
- `send_cursor(&f.carol, f.channel_id, m1, true);` — Refusals: outsider, and a cursor past the newest message id.
- `client_stop(&alice2);` — Reconnect: alice gets her own cursor back; bob gets alice's shared one.
- `static int64_t test_wall_now_ms(void) {` — --- Part 14B: Scheduled E2EE, Bookmark/Reminder Sync & Forwarding ---------
- `NetCommand list_cmd = {.type = NET_CMD_SCHEDULED_LIST};` — List confirms both items.
- `NetCommand cancel_cmd = {.type = NET_CMD_SCHEDULED_CANCEL};` — Cancel s1 before delivery; wait past s2's deliver_at_ms for timer tick.
- `CHECK(f.carol.e2ee_count == 0u);` — Non-member carol never receives the scheduled frame.
- `NetCommand kick = {.type = NET_CMD_KICK};` — Alice kicks Bob BEFORE deliver_at_ms expires.
- `pump(all, 3, 110);` — Pump well past deliver_at_ms (~550ms total).
- `CHECK(f.bob.bsync_count == 0u && f.carol.bsync_count == 0u);` — Other users never receive Alice's personal sync blob.
- `Client alice2;` — Second device / reconnect receives sealed blob on bootstrap and opens it.
- `NetCommand create2 = {.type = NET_CMD_CREATE_CHANNEL};` — Create destination channel and invite Bob.
- `E2eeIdentity alice_id = {0};` — Format forwarded message and seal with Sender Keys for forward-dst.

## `test_part15.c`
- **File overview:** Part 15 integration test (protocol v14) against a live hub.
- **File overview:** Multi-device: two sessions of one account; presence is the aggregate of both (DND wins), and others see it change. @groups reach every user; reserved names are refused. SAS device pairing is relayed only between the account's own devices, and the identity arrives intact (crypto/device_link.h end to end). Key backups are stored opaque and announced in WELCOME's flags. Emoji statuses clear themselves at their expiry time. Mentions are decided by the receiving client after delivery. Changing the password hands this device a new token and signs every other device out; the old token stops working. 2FA: enrolment, the sign-in challenge, replay refusal, one-time recovery codes. Deleting an account signs it out and marks it deactivated for others.
- `typedef struct {` — Clients
- `uint32_t mention_count;` — Messages that mention this client (decided locally).
- `if (evt->data.totp.state == PROTO_TOTP_STATE_PENDING) {` — Only PENDING carries the secret.
- `static void client_second_device(Client *fresh, const Client *from, uint16_t port) {` — Another device of an already registered user: only name and token carry over.
- `static void pump_until(Client **clients, size_t n, const uint32_t *counter, uint32_t want) {` — Pumps until `*counter` reaches `want` (or ~5 s pass).
- `typedef struct {` — Fixture: alice (two devices) and bob.
- `static void test_multi_device_presence(Fixture *f) {` — Tests
- `set_presence(&f->alice, PROTO_PRESENCE_AWAY);` — One device away, the other active: still online.
- `set_presence(&f->alice2, PROTO_PRESENCE_AWAY);` — Both away: away.
- `set_presence(&f->alice2, PROTO_PRESENCE_DND);` — DND on any device wins.
- `CHECK(f->alice2.group_count >= 1u);` — Every session hears about it.
- `uint32_t errors = f->bob.error_count;` — A second group with the same name is refused.
- `CHECK(net_command_make_user_group_set(0, false, str_from_cstr("everyone"), ids, 2, &cmd) != E...` — Reserved names never reach the hub.
- `CHECK(f->alice.mention_count == 1u);` — Both of alice's devices get both messages; each decides on its own that exactly one mentions her. Bob's own message never counts.
- `DeviceLink fresh = {0};` — alice2 plays the new device.
- `DeviceLink existing = {0};` — alice holds the identity.
- `CHECK(fresh.sas == existing.sas);` — What both people compare.
- `CHECK(f->bob.link_count == bob_links);` — Never another account's business.
- `send_link(&f->bob, link_id, PROTO_LINK_OFFER, bytes_make(offer_pk, sizeof(offer_pk)));` — Bob cannot inject into alice's (finished or live) link.
- `CHECK(net_command_make_key_backup(PROTO_KEY_BACKUP_GET, (ByteSlice){0}, &cmd) == ERR_OK);` — Another device fetches it and opens it with the key.
- `before = f->bob.backup_count;` — Bob has none.
- `pump_until(all, 3, &f->bob.profile_count, before + 2u);` — The hub clears it at the expiry time, with no traffic to wake it.
- `pump_until(all, 3, &f->alice2.disconnect_count, drops + 1u);` — The other device is signed out...
- `Client stale = {0};` — ...and its token no longer works.
- `Client fresh = {0};` — The new password signs in; the old one does not.
- `static uint32_t login_with_2fa(Fixture *f, uint32_t code, const char *recovery) {` — Signs in with the password and answers the 2FA challenge.
- `CHECK(c.challenge_count == 1u && c.welcome_count == 0u);` — No WELCOME before the second factor.
- `CHECK(login_with_2fa(f, code, "") == 0u);` — The code used to confirm cannot be replayed to sign in; the next step's can.
- `char recovery[RESET_CODE_CHARS + 1];` — A recovery code works once.
- `Client again = {0};` — The name stays taken, and the password no longer signs in.

## `test_part16.c`
- **File overview:** Part 16 integration test (protocol v15) against live hubs.
- **File overview:** Public channels are listed and self-joinable (private ones are not), and a Sender Key reaches someone who joined on their own. An archived channel is read-only until its creator unarchives it. A group DM of three becomes a private channel, keeping its id. A guest sees only its channel and the people in it, and may not browse, join or create. Two hubs federate one shared channel: people, Sender Keys and posts cross the signed link, and the ciphertext binds the shared crypto_id and global ids so it opens on the other hub.
- `#define MAX_IDS       16u` — User ids stay small in these tests.
- `typedef struct {` — Live hubs
- `cfg.live.allow_member_invites = true;` — Guest invites.
- `static void live_hub_identity(LiveHub *lh, uint8_t out[AUTH_IDENTITY_PUBLIC_BYTES]) {` — Creates the hub once (no thread) just to mint its identity key.
- `typedef struct {` — Clients
- `bool is_known[MAX_IDS];` — Indexed by user id.
- `ChannelRecord channels[MAX_CHANNELS];` — Latest announcement per id.
- `NetCommand sync = {.type = NET_CMD_SYNC};` — Live posts reach connections that have synced the channel.
- `#define PUMP_UNTIL(clients, count, done)                              \` — Pumps until `done` or a ~6 s timeout.
- `static void client_start(Client *c, const char *name, uint16_t port, const char *invite_code) {` — Registers, publishes an identity and waits for the welcome.
- `typedef struct {` — Group crypto (what app_group.c does, with explicit bindings)
- `uint64_t channel;` — Local id: what the hub routes by.
- `static bool install_key(const Client *reader, const Binding *b, uint64_t sender_id, uint64_t...` — Opens the newest key from `sender_id` as `reader`.
- `typedef struct {` — One hub: alice, bob, carol
- `static void check_discovery_and_join(Fixture *f) {` — Discovery, self-join and a Sender Key to the newcomer. Leaves bob in #lobby (public) and alice alone in #secret (private).
- `CHECK(directory_id(&f->bob, "secret") == 0);` — Private channels are never listed.
- `join_channel(&f->bob, secret_id);` — Not listed, and not joinable either.
- `CHECK(f->alice.member_count > members_before);` — Alice learns bob joined.
- `CHECK(client_channel(&f->carol, lobby_id) == NULL);` — Carol never joined.
- `Binding alice_b = local_binding(&f->alice, lobby_id);` — Alice hands the newcomer her Sender Key; bob opens it and reads her post.
- `CHECK(guest.is_known[f->alice.user_id] && guest.is_known[f->bob.user_id]);` — It sees the lobby's people, and nobody else.
- `CHECK(f->carol.is_known[guest.user_id] && f->carol.is_guest[guest.user_id]);` — Members see the guest, marked as one.
- `update_channel(&f->bob, lobby_id, PROTO_CHUPD_ARCHIVE);` — Not the creator.
- `CHECK(f->alice.msg_count == alice_msgs);` — Nothing was stored or relayed.
- `send_cmd(&f->carol, &convert);` — Any member may convert.
- `CHECK(team->visibility == PROTO_VISIBILITY_PRIVATE);` — Same people, same id, still private.
- `#define SHARED_NAME "shared"` — Two hubs: alice on A, bob on B, sharing #shared
- `static uint64_t join_shared(Client *c, Client **all, size_t n) {` — Lists the public channels and joins #shared; returns its local id.
- `HubConfig cfg_b = live_hub_config(&hub_b);` — B accepts; A dials B once B's port is known.
- `PUMP_UNTIL(all, 2, user_named(&alice, "bob@b") != 0 && user_named(&bob, "alice@a") != 0);` — Each side learns the other's person, identity and global id.
- `const ChannelRecord *ch_a = client_channel(&alice, shared_a);` — Both hubs call the channel by the same crypto id.
- `SkReceiver wrong = {0};` — Bound to the local ids instead, the same ciphertext does not open.
- `SkChain bob_chain = {0};` — And back: bob's post reaches alice, from bob's shadow on A, once.
- `uint32_t alice_before = alice.msg_count;` — Her own post echoes to her.
- `CHECK(bob.msg_count == 2);` — His own echo; alice's post did not bounce back.

## `test_part18.c`
- **File overview:** Part 18 integration test (protocol v16) against a live hub.
- **File overview:** 1. Multi-file E2EE message (3 encrypted attachments + caption) over a live hub. 2. Mid-upload disconnect & resumable BLOB_PUT from verified resume_offset + quota reporting. 3. Paginated PACKET_BACKFILL_ALL across channels into an encrypted local SQLite FTS5 DB followed by structured Power Search queries. 4. Multi-window pop-out state synchronization.
- `typedef struct {` — Lightweight synchronous raw Link client for exact wire-level tests
- `RawClient dc1 = {0};` — Session 1: upload 32768 bytes, then abruptly disconnect.
- `link_destroy(&dc1.link);` — Simulate abrupt disconnect!
- `RawClient dc2 = {0};` — Session 2: reconnect and verify hub reports resume_offset == 32768.
- `size_t off = 32768u;` — Send remaining chunks starting from 32768.
- `Packet sync = {.type = PACKET_SYNC, .data.sync.channel_id = alice->general_id};` — Sync general for both so fan-out reaches Bob.
- `const char *names[3] = {"photo.png", "spec.pdf", "clip.ogg"};` — Prepare 3 encrypted attachments + caption.
- `uint8_t dec_buf[4096];` — Bob opens the envelope and verifies all 3 attachments + caption!
- `Packet create = {.type = PACKET_CREATE_CHANNEL};` — Create a second channel #dev and post messages in both #general and #dev.
- `RawClient reader = {0};` — Fresh client session requests paginated PACKET_BACKFILL_ALL (max_messages = 2).
- `char enc_db_path[300];` — Insert backfilled messages into an encrypted local SQLite DB and run structured FTS5 search!
- `CHECK(popout_registry_open(&reg, 10u, 0u, str_from_cstr("#dev"), &dup_idx, &already) == ERR_OK);` — Duplicate open focuses existing slot.
- `CHECK(popout_registry_open(&reg, 10u, 555u, str_from_cstr("Thread in #dev"), &idx2, &already)...` — Pop out a thread inside the same channel.
- `CHECK(popout_registry_sync_channel(&reg, 10u, 777u) == 2u);` — New message in channel 10 marks both pop-outs dirty and updates synced msg id.

## `test_part19.c`
- **File overview:** Part 19 integration test (protocol v17) against a live hub.
- **File overview:** 1. 6-participant encrypted Group Huddle over the hub SFU UDP relay: Drop-in join, unique per-participant relay tokens, huddle thread linkage. Pairwise X25519 Group Media Key exchange via PACKET_HUDDLE_KEY. Encrypted audio + screen-share (MEDIA_FLAG_SCREEN) + live annotation vector (CALL_MEDIA_ANNOTATE) relay under simulated 5% packet loss. Active-speaker switching via MultiJitterPool. 2. Mandatory Recording disclosure broadcast via PACKET_HUDDLE_STATE. 3. Participant drop & rejoin with immediate Group Media Key rotation (departed peer cannot decrypt post-leave epoch). 4. SFU per-sender video rate limiting drops excessive video floods cleanly.
- `uint8_t probe[CALL_UDP_RELAY_HDR_BYTES];` — Send 17-byte NAT registration keepalive to the hub SFU relay.
- `for (int iter = 0; iter < 400; iter++) {` — Wait for all 6 clients to authenticate and see #general.
- `uint8_t alice_pub[PROTO_KEY_BYTES];` — 1. Alice starts the huddle in #general with linked thread_id = 777.
- `CHECK_ERR(group_media_crypto_create(1u, peers[0].user_id, &peers[0].gmc), ERR_OK);` — Temporary placeholder key until huddle_id is assigned; we re-create crypto with the authoritative huddle_id right after START (or use a pre-key). Even simpler: alice starts, gets huddle_id, then joins/creates crypto.
- `for (uint32_t i = 1; i < NUM_PEERS; i++) {` — Note: hub's first huddle_id is 1 (matching peers[0].gmc!). Now Bob..Frank drop into the huddle!
- `for (int iter = 0; iter < 300; iter++) {` — Wait until all 6 see member_count == 6 and have their relay tokens.
- `distribute_all_keys(peers, NUM_PEERS);` — 2. Pairwise X25519 Group Media Key exchange among all 6 participants.
- `for (uint32_t i = 0; i < NUM_PEERS; i++) {` — 3. Register all 6 UDP sockets with the hub SFU relay.
- `MultiJitterPool *bob_jitter = NULL;` — 4. Send encrypted audio + screen-share + live annotation packets through SFU with simulated 5% packet loss and verify active-speaker switching.
- `NetCommand st = {0};` — Alice announces screen sharing + recording banner via PACKET_HUDDLE_STATE.
- `uint32_t rng = 0x12345678u;` — Send 20 encrypted audio packets from Alice & Carol (skipping 1 in 20 = 5% loss).
- `continue;` — Simulated 5% packet loss.
- `const uint8_t screen_payload[] = "vp8-screen-keyframe-chunk";` — Alice sends an encrypted screen-share frame and a live annotation vector!
- `uint32_t bob_audio_rx = 0;` — Bob receives and decrypts audio, screen-share, and annotation packets via SFU.
- `NetCommand leave = {0};` — 5. Frank leaves -> remaining 5 rotate Group Media Keys -> Frank cannot decrypt epoch 2!
- `for (uint32_t i = 0; i < 5; i++) {` — Remaining 5 remove Frank, rotate to epoch 2, and distribute keys.
- `const uint8_t post_leave[] = "post-leave-epoch-2";` — Alice seals an epoch-2 packet: Bob opens it, Frank (still holding epoch 1) CANNOT!
- `for (uint32_t i = 0; i < NUM_PEERS; i++) {` — Cleanup

## `test_part20.c`
- **File overview:** Part 20 integration test: 1. Multi-channel hub-to-hub federation carrying top-level posts, threads, edits, deletes, reactions, and encrypted attachments across two shared channels plus immediate remote identity-key rotation. 2. Group DM offline reload from encrypted SQLite (schema v13). 3. Interactive screen-share annotation drag + wire round-trip. 4. Bookmarks Bar folders & file/canvas targets + Canvas checklists/code/embeds.
- `FedEnvelope env = {0};` — 1. Multi-channel sync with history scope.
- `env = (FedEnvelope){.type = FED_THREAD_REPLY, .seq = ++seq, .sent_at_ms = now_ms};` — 2. Thread reply.
- `env = (FedEnvelope){.type = FED_EDIT, .seq = ++seq, .sent_at_ms = now_ms};` — 3. Edit, Delete, Reaction, Attachment, Doc Op, Key Rotate.
- `CHECK(db_open(db_path, &db) == ERR_OK);` — Reopen offline and verify Group DM loads immediately without hub sync.
- `Arena arena;` — 1. Feed @mention and clickable #channel link tokenization.
- `CanvasDoc doc = {0};` — 2. Canvas checklists, fenced code, embeds + toggle.
- `BookmarksBar bar;` — 3. Bookmarks Bar folders + file/canvas targets.
- `SidebarLayout sl;` — 4. Sidebar drag-and-drop custom ordering.

## `test_moderation_warning.c`
- **File overview:** End-to-end client moderation warning test: receiving `PROTO_MODERATION_WARNING` (without allocating `AppAdmin`), stripping hostile bidi characters from notes, queuing multiple warnings with "(N more)" count, jumping to the reported message from another view without dismissing, dismissing through real Clay `ui_hit_for_element` -> `app_handle_click` routing, unknown admin/channel fallback, burst cap, and local SQLite persistence across restarts until dismissed.

## `test_attachment_errors.c`
- **File overview:** End-to-end attachment staging and upload error test: drives real `MediaWorker` + `MediaCache` through `app_media_stage_path` / `app_media_drain`, Clay layout (`input_bar_transfers_for`), and `ui_hit_for_element` -> `app_handle_click` dismiss routing. Covers > 25 MB sparse files, exact 25 MiB files failing on E2EE overhead, 0-byte files, directories, missing files, unreadable (`chmod 000`) files, mixed good + bad batches (keeping valid cards ready while reporting `(1 more)`), > 10 staged files limit, main vs. thread composer isolation and dismiss, `NET_EVT_UPLOAD_FAILED` (`ERR_LIMIT_REACHED` quota), and channel-switch clearing.

## `test_part21.c`
- **File overview:** Part 21 integration test (protocol v19) against a live hub.
- **File overview:** The first account is the Owner; it promotes an Admin. A member's admin requests are refused (and audited); an Admin can neither demote the Owner nor export the whole workspace. An Admin warns a member both while online (live `PACKET_MODERATION`) and while offline (queued in `pending_warnings`, delivered during `BOOT_WARNINGS` once on reconnect, and not re-delivered on a later reconnect). An Admin deactivates a member: every session of theirs is closed, they leave their channels (MEMBER_LEFT, member epoch bump -> Sender Key rotation) and cannot sign in again. An announcement channel (posting: managers only) refuses a regular member's post and accepts the owner's and an admin's. Retention reclaims expired segments and an orphaned blob, keeping recent messages. A full workspace export verifies end to end (every file's SHA-256 and the message count in its manifest).
- `typedef struct {` — Live hub
- `typedef struct {` — Seeding history the hub will find on boot: an old channel whose records are all past retention, and a blob nothing references.
- `HubConfig cfg = live_hub_config(lh);` — A first start creates the schema, the hub identity and #general.
- `uint8_t token_hash[SDB_TOKEN_HASH_BYTES] = {3};` — A deactivated former employee: never eligible to become the owner.
- `typedef struct {` — Clients
- `uint32_t result_count;` — The newest ADMIN_RESULT.
- `case 2:  c->audit_role_changed++; break;` — AUDIT_ROLE_CHANGED
- `case 3:  c->audit_deactivated++; break;` — AUDIT_USER_DEACTIVATED
- `case 24: c->audit_denied++; break;` — AUDIT_AUTHZ_DENIED
- `#define PUMP_UNTIL(clients, count, done)                           \` — Pumps until `done` or a ~10 s timeout.
- `static ErrCode admin(Client *c, Client **all, size_t count, ProtoAdminOp op, uint64_t target,...` — Sends one admin request and waits for its ADMIN_RESULT.
- `static bool admin_list(Client *c, Client **all, size_t count, ProtoAdminOp op, uint32_t value) {` — A list request is answered with rows and ADMIN_LIST_DONE (a refusal with ADMIN_RESULT): true when the list arrived.
- `static const uint8_t OPAQUE[48] = {1, 2, 3};` — The hub never reads E2EE ciphertext.
- `typedef struct {` — Scenario
- `Client alice;` — Owner (first account).
- `Client bob;` — Promoted to Admin.
- `Client carol;` — Member; deactivated.
- `CHECK(!admin_list(carol, f->all, 3, PROTO_ADMIN_LIST_USERS, 0));` — A member may not run any admin operation, even listing.
- `CHECK(admin(alice, f->all, 3, PROTO_ADMIN_SET_ROLE, bob->user_id, PROTO_ROLE_ADMIN) == ERR_OK);` — The owner promotes bob; everyone sees the new role.
- `CHECK(admin(bob, f->all, 3, PROTO_ADMIN_SET_ROLE, alice->user_id, PROTO_ROLE_MEMBER) == ERR_F...` — An admin can neither touch the owner nor export everything.
- `uint32_t carol_errors = carol->error_count;` — A member may not post in it...
- `post(alice, announcements, 102);` — ...but the owner and an admin may.
- `CHECK(carol->disconnect_count > 0);` — Every session closed.
- `uint32_t by_bob = 0;` — Removed from each shared channel by bob; the member epoch moved, so the remaining members rotate their Sender Keys.
- `Client again = {.name = "carol"};` — Signing in again is refused.
- `f->all[2] = &f->alice;` — carol is gone; keep the pump list valid.
- `CHECK(alice->audit_denied >= 7);` — Every refusal above.
- `CHECK(alice->result_target == SEEDED_RECORDS);` — records removed
- `CHECK(alice->result_value > 0);` — bytes reclaimed
- `CHECK(admin(alice, f->all, 3, PROTO_ADMIN_RUN_RETENTION, 0, 0) == ERR_OK);` — A second run has nothing left to do.
- `CHECK(files >= 5);` — users, channels, groups, dms, mpims + day files.
- `FILE *zip = fopen(path, "r+b");` — A flipped byte anywhere is caught.
- `test_export(&f, 4);` — Two announcements, two in #general.

## `test_part8.c`
- **File overview:** Part 8 Integration, Load/Concurrency, Crash Recovery & Quota Tests: 1. TCP_NODELAY verified on client and server sockets. 2. Per-user byte quota enforced BEFORE disk append (messages + blobs) and preserved across server restarts via boot segment scan. 3. Real SIGKILL crash recovery mid-burst on the clack_server binary with CRC32 tail-corruption truncation and 100% history preservation. 4. 250 concurrent encrypted clients across 20 active channels measuring end-to-end fan-out latency (target: p99 < 5 ms) and deterministic order.
- `static int64_t now_ns(void) {` — Utilities
- `static int dial_loopback_nonblocking(uint16_t port) {` — Connects a non-blocking TCP socket to 127.0.0.1:port with TCP_NODELAY.
- `static int dial_loopback_blocking(uint16_t port, int timeout_ms) {` — Blocking connect helper (then configured non-blocking + TCP_NODELAY) for simple tests.
- `typedef struct {` — In-process Hub runner
- `typedef struct {` — Lightweight single-link client helper (for quota, nodelay, SIGKILL tests)
- `uint64_t acked_ids[512];` — Track ACKed & synced messages (for SIGKILL test).
- `static void test_tcp_nodelay_enabled(void) {` — Test 1: TCP_NODELAY on client and server sockets
- `static void test_user_byte_quota_before_disk_append(void) {` — Test 2: Per-user byte quota enforced BEFORE disk append & across restart
- `CHECK(runner_start(&r, 2048u, 0));` — Tight 2048-byte per-user storage quota.
- `char payload[201];` — Send 200-byte messages until Alice hits her 2048-byte quota.
- `uint64_t seg_bytes_before = dir_total_bytes(r.seg_dir);` — Further over-quota posts must NEVER grow segment files on disk.
- `MiniClient alice_data = {0};` — Blob upload exceeding remaining quota is also rejected BEFORE writing to disk.
- `Packet bob_msg = {0};` — Bob has his own quota and can post freely.
- `CHECK(runner_start(&r, 2048u, 0));` — Restart hub with same quota: Alice's stored_bytes must be rebuilt on boot so she remains capped without a free quota reset.
- `static pid_t spawn_clack_server(uint16_t port, const char *db_path, const char *blob_dir,` — Test 3: Real SIGKILL crash recovery mid-burst on clack_server binary
- `char *argv[] = {` — Silence child stderr noise in passing runs? Keep stderr open for errors.
- `"--registration", "open",` — v12 binaries default to invite_only.
- `static bool inject_torn_tail(const char *seg_dir) {` — Appends simulated torn mid-write record bytes to the highest-seq segment file in `seg_dir` to guarantee CRC32 tail truncation is exercised on reboot.
- `bool killed = false;` — Burst 200 messages; once >= 60 are ACKed mid-burst, SIGKILL clack_server!
- `for (uint32_t extra = 1; extra <= 5 && i + extra <= 200; extra++) {` — Queue a few more frames so traffic is actively in flight during SIGKILL.
- `CHECK(inject_torn_tail(seg_dir));` — Also inject torn trailing bytes to exercise CRC32 tail truncation on reboot.
- `port = pick_free_port();` — Reboot clack_server against the exact same database and segment directory.
- `CHECK(after.synced_count >= acked_before_kill);` — Every ACKed message before SIGKILL must be intact, in strict ascending order.
- `uint64_t highest_recovered = after.synced_ids[after.synced_count - 1u];` — New messages after recovery receive strictly greater ids.
- `typedef struct {` — Test 4: 250 concurrent clients across 20 active channels (p99 < 5 ms)
- `if (p->data.message.text.len >= 3 && p->data.message.text.ptr[0] == 'S' &&` — Parse "S:<seq>:" tag to compute exact end-to-end fan-out latency.
- `uint64_t deliveries_per_round = 0;` — Precompute membership counts across the 20 channels.
- `for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {` — Client 0 is the creator of all 20 channels; everyone else belongs to CHANNELS_PER_USER.
- `const uint32_t wave_size = 32u;` — Phase 1: Connect and authenticate all 250 clients concurrently in waves of 32 so we stay within macOS somaxconn (128) and the hub's 64-slot Argon2id registration worker queue, while keeping all 250 connections open together.
- `for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {` — Phase 2: Client 0 creates 20 active channels.
- `for (uint32_t c = 0; c < LOAD_CHANNELS; c++) {` — Invite each channel's members in batches so Client 0's TX buffer stays comfortable.
- `deadline = now_ns() + 30000LL * 1000000LL;` — Phase 3: Wait until all 250 clients have synced all of their channels.
- `uint32_t seq = 0;` — Phase 4: Concurrent multi-channel fan-out latency benchmark. In each round, 20 distinct clients post simultaneously across all 20 active channels while all 250 clients remain connected and receiving.
- `uint32_t sender = (round * LOAD_CHANNELS + c) % LOAD_CLIENTS;` — Rotate sender among members of channel c across rounds.
- `CHECK(h->errors == 0u);` — Verify deterministic per-channel ordering and zero duplicates/errors.

## `test_part9.c`
- **File overview:** Part 9 integration tests: 1. End-to-end 1:1 DM E2EE text + encrypted file attachment between two real clients through a live Hub (`clackd`). 2. Zero-plaintext verification: inspects the server's SQLite database, append-only SegmentLog `.seg` files, and blob store files to confirm ZERO occurrences of plaintext DM text, attachment filename, or attachment contents. 3. Reconnect bootstrap & E2EE backfill, plus MITM key-substitution detection and invalid-signature rejection.
- `return false;` — Linux lets fopen() open a directory; skip those.
- `NetCommand pub_a = {.type = NET_CMD_PUBLISH_IDENTITY};` — 1. Both users publish their signed Ed25519 + X25519 identity bundles.
- `char sn_a[E2EE_SAFETY_NUMBER_CHARS], sn_b[E2EE_SAFETY_NUMBER_CHARS];` — Verify identical 60-digit Safety Numbers on both sides.
- `NetCommand dm = {.type = NET_CMD_OPEN_DM};` — 2. Alice opens DM with Bob.
- `test_sleep_us(50000);` — Allow SYNC_DONE to complete so both are synced on the DM.
- `const char *secret_text = "SUPER_SECRET_CANARY_DM_99421";` — 3. Alice encrypts and sends a secret 1:1 DM text message.
- `uint8_t opened[E2EE_MAX_INNER_PAYLOAD];` — Bob authenticates & decrypts Alice's DM.
- `const char *secret_file = "CONFIDENTIAL_ATTACHMENT_BYTES_88310_PAYROLL_DATA";` — 4. Alice encrypts a secret file client-side, uploads ciphertext blob, and sends decryption key + filename inside E2EE DM payload.
- `NetCommand fetch = {.type = NET_CMD_FETCH_BLOB};` — Bob fetches the encrypted blob and decrypts it with the key from the E2EE payload.
- `E2eeClient bob2 = {0};` — 5. Reconnect bootstrap: a fresh connection for Bob receives Alice's identity key via BOOT_IDENTITIES and backfills both E2EE messages from SegmentLog.
- `CHECK(!dir_contains_needle(lh.dir, secret_text));` — 6. Zero-plaintext server storage inspection: neither SQLite DB, WAL, SegmentLog `.seg` files, nor blob store may contain any plaintext canary.
- `NetCommand bad_pub = {.type = NET_CMD_PUBLISH_IDENTITY};` — 7. Invalid Ed25519 bundle signature is rejected by the hub (drops connection).

## `test_apps.c`
- **File overview:** Bots end to end against an in-process hub: who may manage them, a command and a card press through `libclack_client`, forged cards, answer limits, scopes, webhooks over a real socket, a restart, token rotation and revocation.

## `test_plain_client.c`
- **File overview:** Verifies that the desktop client's `app_on_message` drops unencrypted `NET_EVT_MESSAGE` from non-bot authors, unknown authors, and any author (even bots) in 1:1 DMs or group DMs without persisting or showing them, while accepting bot messages in named channels.

## `test_no_plaintext.c`
- **File overview:** End-to-end enforcement of E2EE for people: verifies `clack_server` rejects `PACKET_SEND_TEXT` and `PACKET_SEND_ATTACHMENT` from people in `#general`, created named channels, 1:1 DMs, and group DMs with `ERR_FORBIDDEN` and zero plaintext on disk, while still allowing bot accounts to post text and attachments in named channels; also spawns `clack_loadgen` against a live hub and verifies an invited human client decrypts every Sender Keys message with zero plaintext stored on the hub.

## `test_reminder_restore.c`
- **File overview:** End-to-end UI layout, real pointer hit-testing (`Clay_SetPointerState` + `ui_hit_test`), click dispatch (`app_handle_click`), and SQLite persistence for restoring archived reminders in the Later Archived tab: verifies **Restore** renders only in Archived, future restores return to `REMINDER_PENDING` (`Scheduled for`), past-due restores immediately become `REMINDER_DUE` (`[DUE]` + due banner), non-archived/out-of-range restores are no-ops, and SQLite persists `state == 0`.

## `test_canvas_sync.c`
- **File overview:** The app layer against a fake hub that stores, loses or echoes DOC_OPs: offline edits, a channel switch before reconnecting (with and without a member leaving), sends and key shares lost with the connection, resending, canvases over the editor's size, archived channels. The hub's log is replayed with the document keys to see what other members read.

## `test_huddle_calls.c`
- **File overview:** Two real client states and engines in a huddle on a live hub. SDL's disk audio driver plays a file as the microphone. Checks that the joiner hears the starter, that the recording holds sound, that captions show the starter's name and text, that a shared screen reaches a texture, and that leaving and a refused join clean up.
- `static void check_captions(Client *alice, Client *bob, const char *dir) {` — A script named `whisper-cli`, first in PATH, answers with fixed text. Also covers a missing model, a failing program and turning captions off.
- `static void write_pulsing_tone(const char *path) {` — The noise suppressor removes a steady tone, so the tone goes on and off.
- `static void send_screen_as(Client *client, uint16_t relay_port) {` — Screen capture needs an OS permission, so this sends one encoded frame with the client's own keys and token after its engine stopped.

## `test_clicks.c`
- `static void check_huddle_panel(ClickHarness *h) {` — Sets up a joined huddle by hand: a sharer's tile, a call that rings meanwhile, mute and leave.
- `static void check_shared_screen_drawing(ClickHarness *h) {` — Puts the call in the active state by hand, without an engine or hardware: the pencil, a drag past the edge, a drag longer than one stroke, Clear, a share that ends mid-drag, and the sharer's side.
- `static void check_controls_survive_a_long_session(ClickHarness *h) {` — Lays out more different ids than Clay's table holds; the newest must still get a box.
- **File overview:** Full-window automated click test driving `ui_build_layout` -> hover frame (`Clay_SetPointerState`) -> `app_handle_pointer_press` / `app_handle_pointer_drag` / `app_handle_pointer_release` (`ui_hit_test` + `app_handle_click` / rich text hit / text field hit / sidebar drag-and-drop) and checking `ui_hit_for_element` agreement and zero Clay layout errors. Covers slash-command popup completion and invocation (`/deploy`, `/ping`, `/remind`, offline ephemeral reply + dismiss, and popup footer blocking feed click-through), bot card buttons across rows, select dropdown toggle + option pick, card link and title URL clicks, card markdown link click, non-bot forged card rejection, scrolled-off card buttons not stealing composer clicks, activity bar workspace tile and user avatar overlay passthrough, sidebar/header navigation, sidebar drag-and-drop (threshold check, before/after reordering, E2EE `SIDEBAR_SYNC` seal/open roundtrip, no-op adjacent drops, DM/channel default-group boundaries, empty and collapsed custom section header drops, Starred drop, tail drop, Escape and out-of-sidebar cancel, All Unreads non-drag clicks, and custom sort toggle cycling), hovered feed toolbar + overflow menu, composer format/mention/autocomplete/emoji/send-later popups, modal/viewer z-order capture, canvas checklist rows (toggle with unsaved typing, code fences skipped, a simulated peer that opens the sealed ops, refusals of an unknown item and in an archived channel), the avatar crop editor with a real media worker (pan, wheel, slider, buttons, save, abandoned crop), exhaustive `UiHitKind` element classification, and `app_click_dispatch` handler coverage across all non-OS-dialog hit kinds.

## `test_screen_share_linux.c`
- **File overview:** Linux screen sharing against a real PipeWire daemon. The test plays the desktop portal on the session bus and the compositor that produces frames. Exits with 77 (skipped) without a daemon or a bus; run it with `tools/ci/screen_share.sh`.
- `data->chunk->size = is_first ? SRC_BYTES : 0u;` — One picture, then empty buffers, as when only the pointer moves: the share must keep showing the picture.
- `static GDBusMessage *portal_filter(GDBusConnection *bus,` — Counts `Close` calls on request and session paths, which have no registered object.
- `static void test_closed_window_ends_the_share(uint8_t *out) {` — The source disappears without a `Closed` signal; the stream must not move to another source.

## `test_idle_wayland.c`
- **File overview:** Wayland idle time against a real headless Sway, with `wtype` as the keyboard. Exits with 77 (skipped) outside Sway; run it with `tools/ci/idle_wayland.sh`.
- `static void test_stop_right_after_start(void) {` — Stops the thread at whatever point of connecting it has reached.
- `static void test_compositor_exit(void) {` — Last on purpose: it ends the session. The idle time must become unknown, not freeze.

## `test_toast_win.c`
- **File overview:** Windows toasts. It includes `plat_toast_win.c` to reach the static click handler, because no API can click a toast.
- `CHECK(log.count == 0);` — The click must wait for the main thread to dispatch messages.
- `CHECK(handler->lpVtbl->Invoke(handler, NULL, NULL) == S_OK);` — A click that arrives after shutdown.
- `fprintf(stderr, "  SKIP: this Windows session has no notification service\n");` — Wine and some CI sessions.

## `test_server_win.c`
- **File overview:** What `clack_server` needs from Windows: private data folders and `--reload`. `tools/ci/smoke.sh` runs the same reload through the real program.
- `static void test_acl_rules(void) {` — The access-list rules in memory, so they also run under Wine.
- `static bool is_wine(void) {` — Wine derives permissions from the Unix mode. On real Windows the on-disk test is never skipped.

## `test_sso_sign_in.c`
- **File overview:** Browser sign-in through the app layer, a real hub and `tests/fake_idp.h`. The `on_open_url` hook plays the browser. Also covers an SSO-only hub, a wrong user name, a refused email domain, Cancel, and a hub without SSO.

- `static void test_hub_with_saml(SDL_Renderer *renderer) {` — The same client flow against a SAML hub. `tests/fake_saml_idp.h` plays both the browser and the provider, and posts each answer twice: the second must fail.
