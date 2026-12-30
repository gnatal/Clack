# `src/crypto/` Notes

Extracted code comments for `src/crypto/`, anchored by file and nearby symbol.

## `auth.c`
- `enum {` — Byte offsets of the token fields.
- `static void auth_cost_limits(AuthCost cost, unsigned long long *ops, size_t *mem) {` — --- Passwords -------------------------------------------------------------
- `if (crypto_pwhash_str_alg(out_hash, password.ptr, password.len, ops, mem, crypto_pwhash_ALG_A...` — crypto_pwhash_str is Argon2id (the libsodium default since 1.0.15).
- `return ERR_OUT_OF_MEMORY;` — The only failure: the memory limit could not be met.
- `if (memchr(hash, '\0', AUTH_PASSWORD_HASH_CHARS) == NULL) {` — The stored string must be NUL-terminated within its buffer size.
- `static void put_u64(uint8_t *out, uint64_t value) {` — --- Session tokens --------------------------------------------------------
- `if (token[TOKEN_OFF_VERSION] != AUTH_TOKEN_VERSION ||` — Constant-time mac check before trusting a single field.
- `crypto_generichash(out_hash, AUTH_SECRET_HASH_BYTES, secret, AUTH_TOKEN_SECRET_BYTES, NULL, 0);` — A fast hash is right here: the secret is uniformly random.
- `void auth_reset_code_generate(char out_code[RESET_CODE_CHARS + 1]) {` — --- Password reset codes ----------------------------------------------------
- `out_code[i] = RESET_CODE_ALPHABET[random[i] % sizeof(RESET_CODE_ALPHABET)];` — 256 is a multiple of the alphabet's 32 symbols: no modulo bias.
- `void auth_invite_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]) {` — --- Workspace invite codes (Part 13) ---------------------------------------
- `static const unsigned char context[] = "clack-invite-code-v1";` — Keyed by a fixed context so an invite hash can never equal the hash of the same string used as a reset code (different tables, same alphabet).
- `void auth_identity_generate(uint8_t out_public[AUTH_IDENTITY_PUBLIC_BYTES],` — --- Hub identity ------------------------------------------------------------
- `static void policy_digest(const uint8_t *signed_bytes, size_t len, uint8_t out[32]) {` — Part 21: the workspace compliance policy. Its own domain, so neither a hello nor a federation signature can ever be replayed as a policy.
- `out[pos] = '\0';` — 32 hex + 7 spaces + NUL = 40.

## `auth.h`
- `#define AUTH_PASSWORD_HASH_CHARS 128u` — Accounts (Part 5): password hashing, signed session tokens and the hub's long-term identity key. Thin wrappers over libsodium; nothing is invented here. See documentation/auth_and_profiles.md for the whole lifecycle.
- `#define AUTH_PASSWORD_HASH_CHARS 128u` — --- Passwords: Argon2id -------------------------------------------------
- `#define AUTH_PASSWORD_HASH_CHARS 128u` — Encoded hash string ("$argon2id$v=19$m=...") including its NUL.
- `AUTH_COST_INTERACTIVE,` — libsodium's interactive limits (64 MiB, 2 passes).
- `AUTH_COST_MIN,` — The smallest allowed cost: tests only.
- `ErrCode auth_password_hash(StrSlice password, AuthCost cost, char out_hash[AUTH_PASSWORD_HASH...` — Hashes with a fresh random salt; the salt and the cost travel in the string, so verification needs nothing else.
- `ErrCode auth_password_verify(const char *hash, StrSlice password);` — ERR_OK on a match, ERR_AUTH_FAILED otherwise (also for a malformed hash).
- `#define AUTH_TOKEN_VERSION     1u` — --- Session tokens --------------------------------------------------------
- `#define AUTH_TOKEN_VERSION     1u` — version(1) | session_id(8) | user_id(8) | expires_ms(8) | secret(16) | mac(32)
- `#define AUTH_TOKEN_VERSION     1u` — The mac (HMAC-SHA-512/256 under a key only the hub knows) makes the token tamper-evident: changing the expiry or the user id breaks it, and it can be checked before any database lookup. The secret's hash is stored with the session row, so a leaked database yields no usable tokens and deleting the row (sign-out) revokes the token even though its mac is still valid.
- `uint64_t expires_ms;` — Unix time in milliseconds.
- `ErrCode auth_token_verify(const uint8_t key[AUTH_TOKEN_KEY_BYTES], const uint8_t token[AUTH_T...` — ERR_AUTH_FAILED: unknown version or bad mac (tampered, or not ours). ERR_SESSION_EXPIRED: authentic but now_ms >= expires_ms.
- `void auth_reset_code_generate(char out_code[RESET_CODE_CHARS + 1]);` — --- Password reset codes ----------------------------------------------------
- `void auth_reset_code_generate(char out_code[RESET_CODE_CHARS + 1]);` — One-time codes (core/profile.h: RESET_CODE_*) the hub's operator issues. The hub stores only their hash, like session secrets.
- `void auth_reset_code_generate(char out_code[RESET_CODE_CHARS + 1]);` — A fresh code in canonical form, NUL-terminated.
- `void auth_reset_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);` — BLAKE2b-256 of the canonical code. A fast hash is enough: the code carries 100 random bits, and the hub locks the account after repeated misses.
- `void auth_invite_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);` — --- Workspace invite codes (Part 13) ---------------------------------------
- `void auth_invite_code_hash(StrSlice code, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);` — Same alphabet and length as reset codes (generate them with auth_reset_code_generate); hashed under a separate context so the two kinds of code can never be confused. The hub stores only this hash.
- `#define AUTH_IDENTITY_PUBLIC_BYTES 32u` — --- Hub identity: Ed25519 ---------------------------------------------------
- `#define AUTH_IDENTITY_PUBLIC_BYTES 32u` — The hub signs its ephemeral key-exchange key with a long-term identity key. Clients pin that key on first use, so a later man-in-the-middle (who cannot sign) is detected before any password or token is sent.
- `#define AUTH_FINGERPRINT_CHARS     40u` — "ab12 cd34 ..." : 8 groups of 4 hex digits, spaces, NUL.
- `void auth_hello_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t kx_key[32],` — Signs the domain-separated hello ("clack-hello-v5" || kx_key).
- `void auth_fed_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed_by...` — Part 16: hub-to-hub federation envelopes. The hub identity signs BLAKE2b-256("clack-fed-v1" || envelope bytes before the signature), so a hello signature can never be replayed as an envelope and vice versa.
- `void auth_policy_sign(const uint8_t secret[AUTH_IDENTITY_SECRET_BYTES], const uint8_t *signed...` — Part 21: the workspace compliance policy (net/protocol.h, proto_policy_signed_bytes), under its own signature domain.
- `void auth_identity_fingerprint(const uint8_t identity[AUTH_IDENTITY_PUBLIC_BYTES],` — Short human-comparable form of an identity key (first 16 bytes of its BLAKE2b hash, in hex groups).

## `bot_auth.c`
- **File overview:** Bot token text form, the key that signs interactions, and webhook secrets. libsodium only.
- `void bot_callback_key_from_hash(const uint8_t secret_hash[AUTH_SECRET_HASH_BYTES],` — The hub stores only the hash of a session secret, and the bot can compute that hash from its token. Both derive the same key without storing another secret. The domain string keeps it apart from every other use of the hash.
- `bool bot_hook_secret_hash(StrSlice secret, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]) {` — A webhook secret is 256 random bits, so one keyed hash is enough; a slow password hash would only help an attacker flood the hub.

## `crypto.c`
- `return (sodium_init() < 0) ? ERR_CRYPTO : ERR_OK;` — sodium_init is idempotent and thread-safe; -1 means unusable RNG.
- `CryptoSession *session = sodium_malloc(sizeof(*session));` — sodium_malloc adds guard pages and keeps key material out of swap.
- `sodium_free(*session);` — Zeroes the memory before releasing it.
- `return (rc == 0) ? ERR_OK : ERR_CRYPTO;` — rc != 0 means the peer key was a low-order point (malicious peer).
- `sodium_memzero(session->secret_key, sizeof(session->secret_key));` — Long-term use of the X25519 secret is over; wipe it early.
- `const uint8_t *client_key = session->public_key;` — Hash both keys in a canonical order (client key first) so both peers compute the same code.
- `size_t pos = 0;` — 6 groups of 4 decimal digits, each from 2 digest bytes (mod 10000).
- `static const uint8_t context[] = "clack-token-hash-v1";` — Domain-separated key so a token hash can never collide with another BLAKE2b use in this codebase. BLAKE2b keys must be 16..64 bytes.
- `void crypto_sha256(ByteSlice data, uint8_t out[CRYPTO_SHA256_BYTES]) {` — SHA-256

## `crypto.h`
- `#define CRYPTO_PUBLIC_KEY_BYTES    32u` — Thin wrapper over libsodium. No primitives are implemented here: the session combines crypto_kx (X25519 key exchange -> per-direction keys) with crypto_secretstream_xchacha20poly1305 (authenticated, ordered stream that rejects tampering, reordering, replay and truncation of messages).
- `#define CRYPTO_PUBLIC_KEY_BYTES    32u` — Keys are ephemeral (fresh per connection), which gives forward secrecy but NOT authentication: an active man-in-the-middle is only detected if both users compare the safety code out of band (see documentation/protocol_v1.md).
- `#define CRYPTO_SAFETY_CODE_CHARS   30u` — "1234 5678 ..." : 6 groups of 4 digits + spaces + NUL.
- `CRYPTO_ROLE_CLIENT,` — The peer that dialled out.
- `CRYPTO_ROLE_SERVER,` — The peer that accepted the connection.
- `ErrCode crypto_init(void);` — Must be called once (from any thread) before any other crypto function.
- `void crypto_session_destroy(CryptoSession **session);` — Wipes keys.
- `ErrCode crypto_session_derive(CryptoSession *session,` — Step 1: derive directional keys from the peer's public key and produce the header that must be sent to the peer to start our outbound stream.
- `ErrCode crypto_session_accept_header(CryptoSession *session,` — Step 2: initialise our inbound stream from the header the peer sent.
- `ErrCode crypto_session_encrypt(CryptoSession *session, ByteSlice plain,` — out_cap must be >= plain.len + CRYPTO_STREAM_ABYTES.
- `ErrCode crypto_session_decrypt(CryptoSession *session, ByteSlice cipher,` — Returns ERR_CRYPTO if the ciphertext was forged, altered or replayed.
- `#define CRYPTO_TOKEN_BYTES      32u` — --- Session tokens (Part 2 hub authentication) --------------------------- Tokens are 256-bit values from the OS CSPRNG. The server stores only their BLAKE2b hash, so a leaked server database does not reveal usable tokens. A fast hash is appropriate here (unlike passwords) because the input is uniformly random and cannot be brute-forced.
- `bool crypto_bytes_equal(const uint8_t *a, const uint8_t *b, size_t len);` — Constant-time comparison (no early exit that would leak timing).
- `void crypto_wipe(void *ptr, size_t len);` — Zeroes memory in a way the compiler may not optimise away.
- `ErrCode crypto_base64url_encode(ByteSlice data, char *out, size_t cap);` — Without padding, NUL-terminated.
- `ErrCode crypto_base64_decode(StrSlice text, uint8_t *out, size_t cap, size_t *out_len);` — Standard alphabet with padding. Line breaks and spaces are skipped, because XML signatures and SAML forms wrap their base64.
- `#define CRYPTO_SHA256_BYTES 32u` — --- SHA-256 (Part 3: content addressing of attachments) ------------------ Blobs are named by their SHA-256 digest on the hub and in the client cache, so a file's identity never depends on a name chosen by the sender.
- `typedef struct CryptoSha256 CryptoSha256;` — Incremental hashing for data that arrives in chunks.
- `void crypto_sha256_final(CryptoSha256 *state, uint8_t out[CRYPTO_SHA256_BYTES]);` — Writes the digest; the state must not be updated afterwards.
- `void crypto_session_safety_code(const CryptoSession *session,` — Human-comparable code derived from both public keys. Identical on both ends of an un-tampered connection. Valid after crypto_session_derive.

## `device_link.c`
- `static ErrCode dlink_derive(DeviceLink *link) {` — K and the SAS both come from one transcript hash, so the digits commit to exactly the keys that will protect the payload.
- `void dlink_recovery_key_generate(char out[DLINK_RECOVERY_KEY_CHARS]) {` — Recovery keys
- `out[0] = '\0';` — Unreachable: the buffer is exactly sized.

## `device_link.h`
- `#define DLINK_KEY_BYTES 32u` — Multi-device E2EE (Part 15). Every device of an account holds the SAME identity key pair, so peers, DMs and Sender Keys need no changes. A new device gets the identity in one of two ways:
- `#define DLINK_KEY_BYTES 32u` — 1. Pairing with a signed-in device (short authentication string): new -> REQUEST commitment = H(pk_new) existing -> OFFER pk_existing new -> REVEAL pk_new (existing checks the commitment) Both sides derive K = BLAKE2b(X25519 || pk_new || pk_existing || link_id) and show 6 digits taken from it. Only when the person confirms that both screens show the same digits does the existing device send PAYLOAD = XChaCha20-Poly1305_K(identity secrets). The commitment stops a relay (the hub) from picking its key after seeing the other's, so a man in the middle shows two different codes.
- `#define DLINK_KEY_BYTES 32u` — 2. A recovery-key backup: the identity sealed (Argon2id + XChaCha20-Poly1305) under a random 160-bit recovery key that the person writes down. The hub stores the opaque blob (KEY_BACKUP).
- `#define DLINK_KEY_BYTES 32u` — Every buffer holding a secret is wiped by dlink_wipe / on error.
- `#define DLINK_SAS_CHARS 8u` — "123 456" + NUL.
- `#define DLINK_PAYLOAD_BYTES (E2EE_NONCE_BYTES + E2EE_IDENTITY_SECRETS_BYTES + E2EE_TAG_BYTES)` — nonce(24) + identity secrets(96) + tag(16).
- `#define DLINK_RECOVERY_RAW_BYTES   20u` — A recovery key: 20 random bytes as base32, shown in 8 groups of 4.
- `#define DLINK_RECOVERY_KEY_CHARS   40u` — "XXXX-XXXX-...-XXXX" (39) + NUL.
- `bool is_requester;` — The new device.
- `uint8_t my_sk[DLINK_KEY_BYTES];` — SECRET.
- `uint8_t commitment[DLINK_KEY_BYTES];` — Requester: its own. Responder: received.
- `uint8_t session_key[DLINK_KEY_BYTES];` — SECRET, valid once has_session.
- `uint32_t sas;` — 0..999999.
- `ErrCode dlink_request_begin(uint64_t link_id, DeviceLink *out, uint8_t out_commitment[DLINK_K...` — New device: fresh key pair; *out_commitment goes in REQUEST.
- `ErrCode dlink_offer_begin(uint64_t link_id, const uint8_t commitment[DLINK_KEY_BYTES], Device...` — Signed-in device: answers a REQUEST; *out_pk goes in OFFER.
- `ErrCode dlink_on_offer(DeviceLink *link, const uint8_t offer_pk[DLINK_KEY_BYTES], uint8_t out...` — New device: got OFFER. Derives the session; *out_pk goes in REVEAL.
- `ErrCode dlink_on_reveal(DeviceLink *link, const uint8_t reveal_pk[DLINK_KEY_BYTES]);` — Signed-in device: got REVEAL. ERR_AUTH_FAILED when it does not match the commitment.
- `void dlink_sas_format(const DeviceLink *link, char out[DLINK_SAS_CHARS]);` — The digits both people compare ("123 456").
- `ErrCode dlink_seal_identity(const DeviceLink *link, const E2eeIdentity *id, uint8_t out[DLINK...` — Signed-in device, after the person confirmed the codes match.
- `ErrCode dlink_open_identity(const DeviceLink *link, ByteSlice payload, E2eeIdentity *out_id);` — New device: opens PAYLOAD into a full identity.
- `void dlink_recovery_key_generate(char out[DLINK_RECOVERY_KEY_CHARS]);` — Recovery keys and backups.
- `bool dlink_recovery_key_normalize(StrSlice typed, char out[DLINK_RECOVERY_CANON_CHARS + 1]);` — Accepts any case, spaces and dashes; writes the 32-char canonical form.
- `ErrCode dlink_backup_open(ByteSlice blob, StrSlice recovery_key, E2eeIdentity *out_id);` — ERR_CRYPTO for a wrong key or a damaged blob.

## `doc_keys.c`
- **File overview:** Part 16: document keys, key shares, sealed and signed document ops, and the sealed sidebar layout. See doc_keys.h for the design.
- `void doc_key_generate(uint32_t epoch, DocKey *out_key) {` — Keys
- `static ErrCode doc_share_key(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBund...` — Shares
- `static void doc_op_aad(const DocOpContext *ctx, uint8_t out[DOC_OP_AAD_BYTES]) {` — Document ops
- `static void doc_op_digest(const uint8_t aad[DOC_OP_AAD_BYTES], uint32_t key_id, const uint8_t...` — BLAKE2b(aad || key_id || nonce || ciphertext): what the author signs.
- `static ErrCode doc_sidebar_key(const E2eeIdentity *self, uint64_t self_id, uint8_t out[E2EE_K...` — Sidebar layout

## `doc_keys.h`
- **File overview:** Part 16: end-to-end encryption of channel documents (canvases, lists, the bookmarks bar) and of the personal sidebar layout. libsodium only.
- `#include <stdbool.h>` — Design (documentation/protocol_v15.md, "Documents"): Each channel has a keyring of random 256-bit document keys, each with a random non-zero key_id and the channel member_epoch it was made for. A member who sees a newer member_epoch than the newest key's makes a fresh key before writing, so people who left never read new edits. A key travels as a "share": sealed for one member with a key derived from the pairwise X25519 DM key (domain-separated), AAD binding the channel, sender, recipient and key_id. Only those two can open it. A document op is sealed with a document key (XChaCha20-Poly1305) and signed by its author's Ed25519 identity, so a member holding the key still cannot forge another member's edits, and the hub cannot reorder ops between documents, channels or kinds without detection.
- `#include <stdbool.h>` — Ids are whatever the channel binds: local user ids, or global ids and the crypto_id in a shared (federated) channel.
- `#define DOC_SHARE_SEALED_BYTES (1u + 24u + 4u + 4u + DOC_KEY_BYTES + 16u)` — version(1) + nonce(24) + [key_id(4) + epoch(4) + key(32)] + tag(16).
- `#define DOC_OP_OVERHEAD        (1u + 24u + 64u + 16u)` — version(1) + nonce(24) + signature(64) + tag(16).
- `#define DOC_OP_MAX_PLAIN_BYTES (16384u - DOC_OP_OVERHEAD)` — What fits in a DOC_OP once sealed (PROTO_MAX_DOC_OP_BYTES).
- `#define DOC_SIDEBAR_OVERHEAD   (1u + 24u + 16u)` — version(1) + nonce(24) + tag(16).
- `uint32_t key_id;` — Non-zero.
- `uint32_t epoch;` — The channel member_epoch it was made for.
- `uint8_t key[DOC_KEY_BYTES];` — SECRET.
- `typedef struct {` — Where an op belongs; bound into its AAD and signature.
- `uint8_t doc_kind;` — ProtoDocKind.
- `void doc_key_generate(uint32_t epoch, DocKey *out_key);` — A fresh random key (key_id random and non-zero).
- `ErrCode doc_share_seal(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *re...` — Seals `key` for `recipient` (may be ourselves: our other devices).
- `ErrCode doc_share_open(const E2eeIdentity *self, uint64_t self_id, const E2eePublicBundle *se...` — Opens a share addressed to us. `key_id` is the one the frame carried; a mismatch with the sealed one is ERR_CRYPTO.
- `ErrCode doc_op_open(const E2eePublicBundle *author, const DocOpContext *ctx, const DocKey *ke...` — Verifies the author's signature, then decrypts. ERR_CRYPTO on any mismatch.
- `ErrCode doc_sidebar_seal(const E2eeIdentity *self, uint64_t self_id, uint64_t version, ByteSl...` — The personal sidebar layout: sealed for ourselves (all our devices share the identity), bound to our id and the layout version.

## `e2ee.c`
- `static bool is_all_zero(const uint8_t *buf, size_t len) {` — Helpers
- `ErrCode e2ee_identity_generate(E2eeIdentity *out_id) {` — Device Identity & Argon2id At-Rest Sealing
- `ErrCode e2ee_x25519_shared_secret(const uint8_t my_sk[E2EE_X25519_SK_BYTES],` — Key Exchange & Safety Numbers
- `if (crypto_scalarmult_curve25519(out_shared, my_sk, peer_pk) != 0) {` — crypto_scalarmult_curve25519 returns -1 if the resulting shared secret is all zeros (low-order / contributory-free peer point).
- `bool self_first = (self_user_id < peer_user_id) ||` — Order the two participants canonically by (user_id, ed25519_pk) so Alice and Bob always hash the exact same transcript.
- `size_t pos = 0;` — 12 groups of 5 decimal digits (each derived from 5 bytes -> 40 bits mod 100000).
- `void e2ee_aad_build(uint64_t channel_id, uint64_t sender_id, uint64_t message_id,` — Raw XChaCha20-Poly1305 AEAD & AAD Binding
- `static bool e2ee_msg_kind_is_valid(uint8_t raw) {` — Inner DM Plaintext Payload Serialization
- `static void dm_sig_hash(const uint8_t aad[E2EE_AAD_BYTES], const uint8_t nonce[E2EE_NONCE_BYT...` — 1:1 DM Envelope (XChaCha20-Poly1305 + Ed25519 Authenticity)
- `uint8_t nonce[E2EE_NONCE_BYTES];` — 192-bit random nonce from OS CSPRNG: eliminates nonce-reuse risk.
- `uint8_t sig_digest[64];` — Authenticate (AAD || nonce || ciphertext) with sender's Ed25519 identity key.
- `uint8_t sig_digest[64];` — 1. Verify Ed25519 sender signature BEFORE decrypting.
- `ErrCode err = e2ee_aead_open(dm_key, nonce, bytes_make(aad, sizeof(aad)), ciphertext,` — 2. Decrypt and authenticate XChaCha20-Poly1305 AEAD bound to AAD.
- `size_t e2ee_file_encrypted_size(size_t plain_len) {` — Client-Side Encrypted File Attachments (Streaming XChaCha20-Poly1305)
- `if (!saw_final || in_pos != cipher.len) {` — Reject truncated streams or trailing unauthenticated bytes after TAG_FINAL.
- `#define E2EE_PERSONAL_VERSION  1u` — Encrypted Personal Sync (Part 14B: Later bookmarks & Reminders)

## `e2ee.h`
- `#define E2EE_ED25519_PK_BYTES       32u` — End-to-End Encryption primitives for Part 9 (Cryptographic Identity & 1:1 DM E2EE). Built exclusively on libsodium (zero custom crypto): Long-term Ed25519 signing identity + X25519 key-exchange keypair Signed public key bundles verified by peers and pinned via TOFU Argon2id (v1.3) + XChaCha20-Poly1305 encryption of private keys at rest Pairwise 1:1 DM session keys via X25519 + domain-separated BLAKE2b-256 XChaCha20-Poly1305 AEAD (192-bit CSPRNG nonces) with AAD binding (channel_id || sender_id || message_id || timestamp_ms) + Ed25519 signature 60-digit comparable Safety Numbers Streaming client-side file attachment encryption (random 256-bit key)
- `#define E2EE_SEALED_IDENTITY_BYTES  (1u + 1u + E2EE_SALT_BYTES + E2EE_NONCE_BYTES + \` — Sealed identity at rest: version(1) + cost(1) + salt(16) + nonce(24) + ciphertext(64 + 32) + tag(16) = 154 bytes.
- `#define E2EE_AAD_BYTES              43u` — AAD v1: "clack-dm-v1"(11) + channel_id(8) + sender_id(8) + msg_id(8) + ts_ms(8) = 43 bytes.
- `#define E2EE_AAD_V2_BYTES           52u` — AAD v2 (Part 12 / protocol_v11): binds msg_kind(1) and target_message_id(8) alongside channel_id and author_user_id (sender_id) so edits/deletes cannot be retargeted or forged.
- `#define E2EE_ENVELOPE_HEADER_BYTES  (1u + 1u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_BYTES)` — DM envelope header v1: version(1) + flags(1) + sender_msg_id(8) + sender_ts_ms(8) + nonce(24) + ed25519_sig(64) = 106 bytes; plus AEAD tag (16) = 122 bytes overhead.
- `#define E2EE_ENVELOPE_V2_HEADER_BYTES (1u + 1u + 8u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_SIG_B...` — DM envelope header v2: version(1) + msg_kind(1) + sender_msg_id(8) + sender_ts_ms(8) + target_message_id(8) + nonce(24) + ed25519_sig(64) = 114 bytes; + tag(16) = 130 bytes.
- `#define E2EE_MAX_TEXT_BYTES         8192u` — Inner plaintext payload maximum size (v3, Part 18): version(1) + msg_kind(1) + flags(1) + parent_id(8) + target_message_id(8) + text_len(2) + text(8192) + att_count(1) + 10 * attachment(274) = 10954 bytes.
- `#define E2EE_SAFETY_NUMBER_CHARS    72u` — 12 groups of 5 decimal digits separated by 11 spaces + NUL = 72 bytes.
- `#define E2EE_FINGERPRINT_CHARS      40u` — Compact Ed25519 fingerprint: 8 groups of 4 hex digits + 7 spaces + NUL = 40 bytes.
- `E2EE_KDF_INTERACTIVE = 0,` — Production Argon2id interactive parameters.
- `E2EE_KDF_MIN         = 1,` — Fast minimum cost for unit/integration tests.
- `typedef struct {` — Public key bundle published to the hub key directory and verified by peers.
- `uint8_t signature[E2EE_SIG_BYTES];` — Detached Ed25519 signature over ("clack-e2ee-id-v1" || ed25519_pk || x25519_pk).
- `typedef struct {` — Full device identity held in memory only while the account is unlocked.
- `uint8_t ed25519_sk[E2EE_ED25519_SK_BYTES];` — SECRET.
- `uint8_t x25519_sk[E2EE_X25519_SK_BYTES];` — SECRET.
- `typedef enum {` — Inner encrypted message operation tag (Part 12 / protocol_v11).
- `E2EE_MSG_POST   = 0,` — MSG_POST: new message or thread reply.
- `E2EE_MSG_EDIT   = 1,` — MSG_EDIT: author edit of target_message_id.
- `E2EE_MSG_DELETE = 2,` — MSG_DELETE: author tombstone deleting target_message_id.
- `typedef struct {` — Input descriptor for encoding a v2/v3 inner plaintext payload.
- `uint64_t parent_id;` — MSG_POST only: 0 for top-level, non-zero for thread reply.
- `bool broadcast_to_channel;` — MSG_POST thread reply only: "Also send to #channel".
- `uint64_t target_message_id;` — MSG_EDIT / MSG_DELETE only: non-zero target message id.
- `StrSlice text;` — Required for EDIT; empty for DELETE; optional for POST w/ attachment.
- `const Attachment *attachment;` — MSG_POST only; primary attachment, may be NULL.
- `const Attachment *extra_attachments;` — Part 18 (v16): optional additional attachments [1..extra_attachment_count] (requires attachment != NULL).
- `uint8_t extra_attachment_count;` — 0..(ATTACH_MAX_PER_MESSAGE - 1).
- `typedef struct {` — Decoded inner plaintext payload of a 1:1 DM or group E2EE message (v1, v2, or v3).
- `StrSlice text;` — Slice into caller's decode buffer (may be empty if has_attachment or DELETE).
- `Attachment attachment;` — Validated, with e2ee.is_encrypted == true (attachment 0).
- `uint8_t attachment_count;` — Part 18 (v16): total attachments (0..ATTACH_MAX_PER_MESSAGE) and extra attachments [1..N-1].
- `const Attachment *e2ee_payload_attachment(const E2eeDmPayload *p, uint8_t index);` — Returns attachment at `index` (0..p->attachment_count-1), or NULL if out of range.
- `ErrCode e2ee_identity_generate(E2eeIdentity *out_id);` — --- Device Identity & Argon2id At-Rest Sealing ----------------------------
- `ErrCode e2ee_argon2id_derive(ByteSlice passphrase, const uint8_t salt[E2EE_SALT_BYTES],` — Direct Argon2id v1.3 key derivation (crypto_pwhash_ALG_ARGON2ID13).
- `ErrCode e2ee_identity_seal(const E2eeIdentity *id, ByteSlice passphrase, E2eeKdfCost cost,` — Encrypts/decrypts the identity's private keys using Argon2id + XChaCha20-Poly1305.
- `#define E2EE_IDENTITY_SECRETS_BYTES (E2EE_ED25519_SK_BYTES + E2EE_X25519_SK_BYTES)` — Rebuilds a full identity (public bundle re-derived and re-signed) from its secret halves: ed25519_sk(64) || x25519_sk(32). Part 15 device linking.
- `ErrCode e2ee_x25519_shared_secret(const uint8_t my_sk[E2EE_X25519_SK_BYTES],` — --- Key Exchange & Safety Numbers -----------------------------------------
- `ErrCode e2ee_x25519_shared_secret(const uint8_t my_sk[E2EE_X25519_SK_BYTES],` — Raw X25519 scalar multiplication; returns ERR_CRYPTO on low-order/all-zero output.
- `ErrCode e2ee_derive_dm_key(const E2eeIdentity *self_id, uint64_t self_user_id,` — Derives the symmetric 256-bit 1:1 DM key via X25519 + domain-separated BLAKE2b. Verifies peer_bundle first. Canonical ordering ensures both peers (and notes-to-self) derive the exact same key for channel_id.
- `void e2ee_safety_number(uint64_t user_a, const uint8_t ed25519_a[E2EE_ED25519_PK_BYTES],` — Comparable 60-digit Safety Number (12 groups of 5 digits). Symmetric: both peers always produce the identical string regardless of argument order.
- `void e2ee_aad_build(uint64_t channel_id, uint64_t sender_id, uint64_t message_id,` — --- Raw XChaCha20-Poly1305 AEAD & AAD Binding -----------------------------
- `ErrCode e2ee_dm_payload_encode(StrSlice text, const Attachment *encrypted_att_or_null,` — --- 1:1 DM Envelope (XChaCha20-Poly1305 + Ed25519 Authenticity) -----------
- `ErrCode e2ee_payload_encode_v2(const E2eePayloadInput *input,` — Part 12 (v2): encodes MSG_POST (with optional parent_id + broadcast_to_channel), MSG_EDIT (target_message_id + new text), or MSG_DELETE (target_message_id tombstone).
- `ErrCode e2ee_dm_payload_decode(ByteSlice data, E2eeDmPayload *out_payload);` — Decodes both v1 and v2 inner payloads.
- `ErrCode e2ee_dm_seal(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],` — Seals `plain_payload` under `dm_key` with a fresh 192-bit CSPRNG nonce, binds (channel_id, sender_id, sender_msg_id, sender_ts_ms) in AAD, and signs (AAD || nonce || ciphertext) with `sender_id_keys->ed25519_sk`.
- `ErrCode e2ee_dm_seal_v2(const E2eeIdentity *sender_keys, const uint8_t dm_key[E2EE_KEY_BYTES],` — Part 12 (v2): binds msg_kind and target_message_id together with author_id (sender_id) into the AEAD AAD and Ed25519 signature so edits/deletes are cryptographically bound.
- `ErrCode e2ee_dm_open(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_BYT...` — Verifies the Ed25519 signature against `sender_bundle->ed25519_pk`, reconstructs the AAD using the authenticated routing fields (channel_id, sender_id) plus envelope (sender_msg_id, sender_ts_ms), and unlocks XChaCha20-Poly1305. Optionally returns sender_msg_id and sender_ts_ms for replay tracking.
- `ErrCode e2ee_dm_open_v2(const E2eePublicBundle *sender_bundle, const uint8_t dm_key[E2EE_KEY_...` — Opens a v2 DM envelope verifying expected (kind, target_message_id, author_id) in AAD and signature. Also accepts v1 envelopes when expected_kind == E2EE_MSG_POST && expected_target_id == 0.
- `ErrCode e2ee_dm_replay_key(uint64_t channel_id, uint64_t author_id, ByteSlice envelope, uint64_t *out_key);` — Names one sealed DM envelope: BLAKE2b over (channel, author, envelope nonce), cut to 63 bits so it fits a SQLite INTEGER. Call it only on an envelope that e2ee_dm_open_v2 accepted: the nonce is covered by the signature, so the hub cannot change it, and it is random per seal, so two real messages never share one. sender_msg_id is not used because it is a per-session counter that can repeat.
- `#define E2EE_PERSONAL_OVERHEAD (1u + E2EE_NONCE_BYTES + E2EE_TAG_BYTES)` — --- Encrypted Personal Sync (Part 14B: Later bookmarks & Reminders) ------- Sealed blob: version(1) + nonce(24) + ciphertext + tag(16).
- `size_t e2ee_file_encrypted_size(size_t plain_len);` — --- Client-Side Encrypted File Attachments --------------------------------
- `size_t e2ee_file_encrypted_size(size_t plain_len);` — Exact ciphertext length produced by e2ee_file_encrypt for `plain_len` bytes. Returns 0 on invalid/overflowing plain_len.
- `ErrCode e2ee_file_encrypt(ByteSlice plain, uint8_t out_key[E2EE_KEY_BYTES],` — Encrypts `plain` with a freshly generated 256-bit `out_key` and 192-bit secretstream `out_header`. Writes ciphertext to `out` (must hold at least e2ee_file_encrypted_size(plain.len) bytes).
- `ErrCode e2ee_file_decrypt(ByteSlice cipher, const uint8_t key[E2EE_KEY_BYTES],` — Decrypts and authenticates `cipher` with `key` and `header`. Verifies the final TAG_FINAL boundary so truncated files are rejected with ERR_CRYPTO.

## `keychain.h`
- `#define KEYCHAIN_SERVICE           "app.clack.session"` — Session tokens live in the OS keychain (Part 5), never in the SQLite file or a config file: the keychain encrypts them at rest and ties access to this user's login. Items are generic passwords keyed by (service, account); the account is "user@host:port", so each identity gets its own item.
- `#define KEYCHAIN_SERVICE           "app.clack.session"` — Backends (Part 17): macOS Keychain (keychain_macos.c), Windows Credential Manager (keychain_win32.c) and the Linux Secret Service via libsecret (keychain_linux.c). Where none is present (no libsecret at build time, or no Secret Service running) every call returns ERR_UNAVAILABLE and the client keeps the token in memory only (sign in on each launch).
- `#define KEYCHAIN_DB_SERVICE        "app.clack.db"` — Part 10: local cache master key.
- `#define KEYCHAIN_DB_GUARD_SERVICE  "app.clack.db.generation"` — Newest generation recorded for a local database file, 8 bytes little-endian. Kept apart from the master key: on macOS a save deletes the old item first, and a crash there must not lose the key.
- `ErrCode keychain_save(const char *service, StrSlice account, ByteSlice secret);` — Creates or replaces the item.
- `ErrCode keychain_load(const char *service, StrSlice account, uint8_t *out, size_t out_cap, si...` — ERR_NOT_FOUND if there is no item; ERR_BUFFER_TOO_SMALL if it does not fit (never truncated). *out_len is 0 on every failure.
- `ErrCode keychain_delete(const char *service, StrSlice account);` — Deleting an item that does not exist is not an error.

## `keychain_linux.c`
- `#define KEYCHAIN_MIME "application/octet-stream"` — Linux: the freedesktop Secret Service over D-Bus (GNOME Keyring, KWallet, KeePassXC), through libsecret (Part 17). Items live in the default collection, which the desktop unlocks with the login password.
- `#define KEYCHAIN_MIME "application/octet-stream"` — Minimal window managers and headless sessions often run no Secret Service. keychain_is_available() then says no, once, with a warning, and the client keeps sessions in memory only. There is deliberately no file fallback.
- `static atomic_int g_available;` — 0 = not probed, 1 = yes, 2 = no.
- `static bool keychain_account_cstr(StrSlice account, char out[KEYCHAIN_MAX_ACCOUNT_BYTES + 1u]) {` — Attribute values are NUL-terminated strings; the account is a slice.
- `(void)secret_password_clear_sync(&g_schema, NULL, &error, "service", service, "account", name...` — Returns FALSE both for "nothing matched" and for errors: only the error tells them apart.
- `SecretValue *value = secret_value_new((const gchar *)secret.ptr, (gssize)secret.len, KEYCHAIN...` — SecretValue copies the bytes into libsecret's non-pageable memory.
- `gboolean ok = secret_password_store_binary_sync(&g_schema, SECRET_COLLECTION_DEFAULT, label,...` — Storing again with the same attributes replaces the item.
- `err = ERR_BUFFER_TOO_SMALL;` — Never truncated.
- `secret_value_unref(value);` — Wipes its secure memory.

## `keychain_macos.c`
- `static bool account_is_valid(StrSlice account) {` — macOS: generic-password items through the SecItem API. The secret is never logged; error paths report only the OSStatus class.
- `static CFMutableDictionaryRef keychain_query(const char *service, StrSlice account) {` — Builds the (class, service, account) query shared by every call. The caller adds its own keys and releases the dictionary.
- `ErrCode err = keychain_delete(service, account);` — Replace, not update: simpler, and the item's attributes never change.
- `CFDictionarySetValue(query, kSecAttrAccessible, kSecAttrAccessibleWhenUnlockedThisDeviceOnly);` — Readable only while this Mac is unlocked, and never synced or migrated to another device by a backup.

## `keychain_none.c`
- `bool keychain_is_available(void) {` — Platforms without a supported keychain: tokens are never persisted, so the person signs in on each launch. Deliberately no file fallback, which would store a credential in plaintext.

## `keychain_win32.c`
- `#define KEYCHAIN_TARGET_CHARS 512` — Windows: generic credentials in the Credential Manager (Part 17). The vault encrypts them with the user's logon secret (DPAPI); other accounts on the machine cannot read them.
- `#define KEYCHAIN_TARGET_CHARS 512` — One credential per (service, account), named "<service>/<account>". It is kept on this machine only (CRED_PERSIST_LOCAL_MACHINE), never roamed with a domain profile, matching the macOS "this device only" item.
- `static bool keychain_target(const char *service, StrSlice account, wchar_t out[KEYCHAIN_TARGE...` — Builds the UTF-16 target name. Fails on invalid UTF-8 rather than letting Windows substitute characters (two accounts must never collide).
- `BYTE blob[KEYCHAIN_MAX_SECRET_BYTES];` — CredWriteW takes a non-const blob pointer but only reads it; copy into a local so no const is cast away, and wipe the copy afterwards.
- `BOOL ok = CredWriteW(&cred, 0);` — CredWriteW replaces an existing credential with the same target.
- `err = ERR_BUFFER_TOO_SMALL;` — Never truncated.

## `media_crypto.c`
- `bool rx_has_packet;` — Replay protection: bit 0 corresponds to rx_highest_seq, bit k to rx_highest_seq - k (for 0 <= k < 64).
- `sodium_free(*mc);` — Zeroes keys before freeing.
- `return ERR_CRYPTO;` — Never wrap a nonce.
- `replay_record(mc, seq);` — Only advance the replay window AFTER authentication succeeds.
- `#define GROUP_KEY_PLAIN_BYTES (8u + 8u + 4u + crypto_aead_xchacha20poly1305_ietf_KEYBYTES)` — Part 19: Group Media Keys (SFU-style E2EE Group Huddles)
- `return ERR_CRYPTO;` — Refuse key downgrade.
- `bool same = sodium_memcmp(peer->rx_key, &plain[20], sizeof(peer->rx_key)) == 0;` — Same epoch re-delivery: verify key matches, keep replay window.

## `media_crypto.h`
- `#define MEDIA_CRYPTO_MAGIC        0xC6u` — End-to-end encrypted UDP datagram transport for real-time voice & video calls (Part 6). Uses libsodium exclusively: Ephemeral X25519 key exchange (crypto_kx) -> directional tx/rx keys. AEAD XChaCha20-Poly1305 per datagram with the 18-byte packet header bound as Additional Authenticated Data (AAD). 64-packet sliding-window replay protection (SRTP-style).
- `#define MEDIA_CRYPTO_MAGIC        0xC6u` — Even when packets traverse the hub's UDP relay ("Relay Only" privacy mode), the hub only sees an outer routing token and cannot decrypt or tamper with audio or video frames.
- `#define MEDIA_CRYPTO_HEADER_BYTES 18u` — magic(1) + flags(1) + call_id(8) + seq(8)
- `#define MEDIA_CRYPTO_TAG_BYTES    16u` — Poly1305 authentication tag.
- `#define MEDIA_FLAG_VIDEO    0x01u` — Flags carried in the authenticated datagram header.
- `#define MEDIA_FLAG_SCREEN   0x04u` — Part 19: screen-share video track.
- `#define MEDIA_FLAG_ANNOTATE 0x08u` — Part 19: ephemeral screen annotation vector.
- `ErrCode media_crypto_create(CryptoRole role, MediaCrypto **out_mc);` — Allocates a fresh ephemeral X25519 keypair in guarded libsodium memory. Caller uses CRYPTO_ROLE_CLIENT; callee uses CRYPTO_ROLE_SERVER.
- `ErrCode media_crypto_derive(MediaCrypto *mc, uint64_t call_id,` — Derives directional AEAD keys from the peer's X25519 public key and binds the session to `call_id` (must be non-zero). Wipes the X25519 secret key.
- `ErrCode media_crypto_seal(MediaCrypto *mc, uint8_t flags, ByteSlice plain,` — Encrypts one datagram with the next monotonic sequence number. out_cap must be >= plain.len + MEDIA_CRYPTO_OVERHEAD.
- `ErrCode media_crypto_open(MediaCrypto *mc, ByteSlice datagram, uint8_t *out_flags,` — Authenticates, checks the replay window, and decrypts one UDP datagram. Returns ERR_CRYPTO on wrong call_id, forged tag, or replayed/stale seq.
- `void media_crypto_safety_code(const MediaCrypto *mc, char out[CRYPTO_SAFETY_CODE_CHARS]);` — Human-comparable call safety code derived from both media keys.
- `#define GROUP_MEDIA_MAGIC            0xC7u` — Part 19: Group Media Keys (SFU-style E2EE Group Huddles)
- `#define GROUP_MEDIA_MAGIC            0xC7u` — Each participant generates a random per-epoch XChaCha20-Poly1305 sender key and distributes it pairwise (authenticated X25519 crypto_box_easy) to every current huddle member. Keys rotate immediately on participant join or leave so departed peers cannot decrypt subsequent media and new joiners cannot decrypt prior media. The hub SFU only sees the unencrypted header and forwards encrypted datagrams verbatim without ever holding media keys.
- `#define GROUP_MEDIA_HEADER_BYTES     30u` — magic(1)+flags(1)+huddle_id(8)+sender_id(8)+epoch(4)+seq(8)
- `#define GROUP_MEDIA_SEALED_KEY_BYTES 92u` — nonce(24) + plain(52) + mac(16)
- `ErrCode group_media_crypto_create(uint64_t huddle_id, uint64_t self_user_id,` — Allocates a fresh ephemeral X25519 keypair + initial sender key (epoch 1) in guarded libsodium memory.
- `ErrCode group_media_crypto_bind(GroupMediaCrypto *gmc, uint64_t huddle_id);` — Moves a new context from a temporary id to the one the hub assigned, keeping the keypair whose public key was already published. Refused once a datagram was sealed: the id is part of every nonce.
- `ErrCode group_media_crypto_rotate(GroupMediaCrypto *gmc);` — Generates a fresh random sender key, bumps tx_epoch, and resets tx_seq. Must be called whenever a participant joins or leaves the huddle.
- `ErrCode group_media_crypto_seal_key(const GroupMediaCrypto *gmc,` — Seals our current (tx_epoch, tx_key) for one peer using authenticated X25519.
- `ErrCode group_media_crypto_install_peer_key(GroupMediaCrypto *gmc, uint64_t sender_id,` — Opens and installs a peer's sender media key for `sender_id`. Rejects stale/downgraded epochs (< currently installed epoch for that peer).
- `void group_media_crypto_remove_peer(GroupMediaCrypto *gmc, uint64_t sender_id);` — Immediately wipes and removes a departed peer's receive key and replay state.
- `ErrCode group_media_crypto_seal(GroupMediaCrypto *gmc, uint8_t flags, ByteSlice plain,` — Encrypts one group media datagram under our current sender key + epoch.
- `ErrCode group_media_crypto_open(GroupMediaCrypto *gmc, ByteSlice datagram,` — Authenticates, checks the per-peer replay window, and decrypts one group media datagram. Outputs sender_id, flags, epoch, and seq.

## `oidc_jwt.c`
- `#define OIDC_MAX_RSA_BYTES     1024u` — 8192-bit moduli at most.
- `#define OIDC_MIN_RSA_BYTES     256u` — 2048 bits at least.
- `#define OIDC_MAX_PART_BYTES    3072u` — A decoded header or payload.
- `OidcAlg alg;` — Implied by kty/crv; a JWK "alg" must agree with it.
- `static bool oidc_b64url_decode(const char *in, size_t len, uint8_t *out, size_t cap, size_t *...` — base64url
- `return false;` — Padding, whitespace and '+' '/' are not base64url.
- `static bool oidc_jwk_bytes(const char *json, const JsonToken *t, size_t count, int32_t key, c...` — A base64url STRING member of a JWK, decoded to exactly (or at most) a size.
- `static bool oidc_member_is(const char *json, const JsonToken *t, size_t count, int32_t obj, c...` — JWKS
- `lead++;` — Some providers encode a leading zero byte.
- `return false;` — An encryption key never verifies a signature.
- `#ifdef CLACK_HAVE_OPENSSL` — Signatures
- `point[0] = 0x04;` — Uncompressed.
- `static bool oidc_es256_der(const uint8_t *sig, size_t len, uint8_t *der, size_t cap, size_t *...` — JWS ES256 signatures are r || s (32 bytes each); OpenSSL wants DER.
- `ECDSA_SIG_free(es);` — Owns r and s once set0 succeeded.
- `typedef struct {` — Tokens
- `return false;` — Exactly three parts (JWE has five).
- `return false;` — "none", HS256 and the rest.
- `return false;` — We understand no critical extensions.
- `static const OidcKey *oidc_select_key(const OidcJwks *jwks, OidcAlg alg, const char *kid) {` — The key a token names: by kid when it has one, else the only key of that algorithm. Never a key of another type.
- `return t[aud].size == 1u || (azp >= 0 && json_string_equals(json, &t[azp], client_id));` — OIDC Core 3.1.3.7: with several audiences, azp must be us.
- `return verified < 0 || json_bool(json, &t[verified], &out->is_email_verified) == ERR_OK;` — Some providers send "true" as a string; only a real boolean counts.
- `return ERR_AUTH_FAILED;` — The payload is not even looked at before this.
- `size_t signed_len = parts.header_len + 1u + parts.payload_len;` — "header.payload"

## `oidc_jwt.h`
- `#define OIDC_MAX_TOKEN_BYTES  4096u` — Part 21: OpenID Connect ID token verification (RFC 7519 JWT, RFC 7515 JWS compact form, RFC 7517 JWKS) for single sign-on.
- `#define OIDC_MAX_TOKEN_BYTES  4096u` — Signatures: RS256 (RSA >= 2048 bits) and ES256 (P-256) through OpenSSL, EdDSA (Ed25519) through libsodium. "none", HMAC algorithms and anything else are refused, and a key is only ever used with the algorithm its type implies, so a public key can never be abused as an HMAC secret. Claims: iss must equal the configured issuer exactly; aud must contain the client id (and azp must be it when there are several audiences); exp, iat and an optional nbf are checked against the clock with a small leeway; the nonce must equal the one the client generated for this sign-in (compared in constant time). Every input is bounded: tokens of at most OIDC_MAX_TOKEN_BYTES, JWKS documents of at most OIDC_MAX_JWKS_BYTES, OIDC_MAX_KEYS keys.
- `#define OIDC_DEFAULT_MAX_AGE_S (10 * 60)` — An ID token older than this is stale.
- `char email[OIDC_MAX_CLAIM_BYTES + 1];` — Empty when absent.
- `const char *nonce;` — NUL-terminated, 1..OIDC_MAX_NONCE_BYTES.
- `int64_t leeway_s;` — 0 = OIDC_DEFAULT_LEEWAY_S.
- `int64_t max_age_s;` — 0 = OIDC_DEFAULT_MAX_AGE_S.
- `ErrCode oidc_jwks_parse(const char *json, size_t len, OidcJwks **out_jwks);` — Keys with an unsupported type or curve are skipped; a document with no usable key at all is ERR_UNSUPPORTED_FORMAT.
- `ErrCode oidc_jwt_verify(const OidcJwks *jwks, const char *token, size_t len, const OidcExpect...` — ERR_AUTH_FAILED for any token that does not verify (signature, claims or shape); *out_claims is filled only on ERR_OK.
- `bool oidc_alg_is_available(OidcAlg alg);` — Whether this build can verify the algorithm (RS256/ES256 need OpenSSL).

## `page_cipher.c`
- `return crypto_aead_xchacha20poly1305_ietf_encrypt_detached(page, tag, NULL, page, body, aad,...` — In-place encryption is supported by libsodium when c == m exactly.
- `sodium_memzero(page + body, PAGE_CIPHER_RESERVE_BYTES);` — SQLite never uses reserved bytes, and its WAL checksums cover them as zeros: hand back exactly what it wrote.

## `page_cipher.h`
- `#define PAGE_CIPHER_KEY_BYTES     32u` — Page-level authenticated encryption for the client's local SQLite file (Part 10: the decrypted-message search index must never sit on disk in plaintext). XChaCha20-Poly1305 (libsodium), a fresh 192-bit random nonce on every write, and the page's file and offset bound as associated data so pages cannot be swapped or replayed into another position undetected.
- `#define PAGE_CIPHER_KEY_BYTES     32u` — Page layout (len bytes, SQLite's reserved tail holds our metadata): [0, len - 40) ciphertext (same length as the plaintext it replaces) [len - 40, len - 16) nonce [len - 16, len) Poly1305 tag
- `#define PAGE_CIPHER_KEY_BYTES     32u` — The function signatures match db/db.h's DbCipher callbacks, so the db/ module never depends on crypto/ (CLAUDE.md §2); app.c wires them together.
- `uint8_t key[PAGE_CIPHER_KEY_BYTES];` — SECRET.
- `ErrCode page_cipher_derive(const uint8_t master[PAGE_CIPHER_KEY_BYTES], PageCipherKey *out_key);` — Derives the page key from a 32-byte master secret (kept in the OS keychain).
- `bool page_cipher_seal(void *ctx, const uint8_t *aad, size_t aad_len, uint8_t *page, size_t pa...` — `ctx` is a PageCipherKey. Both work in place and return false on failure (wrong key, tampering, or a page too small to hold the reserve).

## `replay_set.c`
- `static ReplayEntry *replay_set_slot(ReplayEntry *entries, size_t capacity, uint64_t key) {` — Open addressing with linear probing. message_id 0 marks an empty slot (hub ids start at 1), and capacity is always a power of two that is never full, so the loop ends. Keys are already hash output, so the low bits index directly.

## `replay_set.h`
- **File overview:** Every DM envelope this device has accepted, with the hub message id it first came under. Nothing is ever evicted: a fixed-size window would let a hub replay anything older than the window. Costs 16 bytes per slot, about 21 to 43 bytes per DM.
- `REPLAY_VERDICT_REDELIVERED,` — Same envelope under the same hub id: ordinary re-delivery (an edit fetched again after a restart), safe to apply again.
- `REPLAY_VERDICT_REPLAYED,` — Same envelope under another hub id: must be dropped.
- `ErrCode replay_set_check(ReplaySet *set, uint64_t key, uint64_t message_id, ReplayVerdict *out_verdict);` — Records the key when it is fresh. On an error the caller must not show the message: it could not be checked.

## `report_seal.h`
- `#define REPORT_SEAL_VERSION        1u` — Part 21: the decrypted copy of a reported message, readable only by the workspace admins (the hub stores it but cannot open it).
- `#define REPORT_SEAL_VERSION        1u` — A random 32-byte content key encrypts the plaintext with XChaCha20-Poly1305 (associated data binds the channel and message ids, so a sealed copy cannot be passed off as a report on another message). The key is sealed (crypto_box_seal) to each admin's published X25519 identity key. Layout:
- `#define REPORT_SEAL_VERSION        1u` — u8 version (1) | u8 n | n x (u64 BE user_id | 80-byte sealed key) | 24-byte nonce | ciphertext (plaintext + 16-byte tag)
- `size_t report_sealed_size(size_t recipient_count, size_t plain_len);` — Bytes report_seal writes for n recipients and plain_len bytes.
- `ErrCode report_open(uint64_t my_id, const uint8_t x25519_pk[REPORT_SEAL_X25519_BYTES],` — ERR_NOT_FOUND when the copy was not sealed to my_id; ERR_CRYPTO when it does not open (tampered, or for another message).

## `sender_keys.c`
- `#define SK_DIST_MAX_SEALED     512u` — PROTO_MAX_SENDER_KEY_BYTES
- `#define SK_ENVELOPE_VERSION    0x10u` — Distinct from the DM envelope versions (1, 2) so the two can never be confused.
- `#define SK_OFF_EPOCH        2u` — Envelope field offsets (v1 & shared prefix).
- `#define SK_V2_OFF_TARGET    26u` — Envelope v2 additional offsets.
- `static void sk_kdf(const uint8_t chain_key[SK_CHAIN_KEY_BYTES], const uint8_t *domain, size_t...` — Chains
- `static void sk_kdf(const uint8_t chain_key[SK_CHAIN_KEY_BYTES], const uint8_t *domain, size_t...` — BLAKE2b keyed with the chain key is a PRF: distinct constant inputs give independent outputs (the Signal "KDF_CK" construction, BLAKE2b for HMAC).
- `static void sk_skipped_store(SkReceiver *rx, uint32_t iteration, const uint8_t key[E2EE_KEY_B...` — Caches a skipped key, evicting (and wiping) the oldest when the window is full.
- `sk_skipped_clear(slot);` — One use only: a replay finds nothing.
- `return ERR_CRYPTO;` — Already used, evicted, expired, or never ours.
- `static ErrCode sk_dist_key(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicB...` — Distribution (pairwise sealed Sender Keys)
- `static ErrCode sk_dist_key(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicB...` — The pairwise DM key for this channel (Part 9 derivation), then a domain-separated subkey so it can never decrypt (or be confused with) DMs.
- `if (self == NULL || recipient == NULL || chain == NULL || out == NULL || out_len == NULL ||` — recipient_user_id may be our own id (Part 15): the epoch is sealed to our own identity so our other devices, which share it, can read our posts.
- `err = e2ee_dm_seal(self, key, channel_id, self_user_id, sk_random_nonzero_u64(), 0,` — The DM envelope binds channel_id and sender_id in AAD and signs with our identity; the random message id only keeps envelopes distinct.
- `if (self == NULL || sender == NULL || out_chain == NULL || sealed.ptr == NULL || outer_epoch...` — sender_user_id may be our own id: a key from another of our devices.
- `uint8_t plain[SK_DIST_MAX_SEALED];` — Larger than any valid plaintext.
- `static void sk_aad_build(uint64_t channel_id, uint64_t sender_id, uint32_t epoch, uint32_t it...` — Group messages
- `uint8_t nonce[E2EE_NONCE_BYTES];` — The message key is single-use, but a random 192-bit nonce costs nothing and keeps the construction safe even if a key were ever reused.
- `static ErrCode sk_verify_envelope(const E2eePublicBundle *sender_bundle, uint64_t channel_id,...` — Ed25519 over the envelope's AAD, nonce and ciphertext; fills `aad`.
- `SkReceiver *work = malloc(sizeof(SkReceiver));` — Work on a copy: commit the ratchet only after the AEAD tag verifies.

## `sender_keys.h`
- `#define SK_CHAIN_KEY_BYTES        32u` — Group channel E2EE with Sender Keys (Part 10). See documentation/sender_keys.md.
- `#define SK_CHAIN_KEY_BYTES        32u` — Each member owns one outgoing chain per channel ("Sender Key"): a random 32-byte chain_key tagged with a random 32-bit epoch id. It is handed to every other member once, sealed pairwise (X25519 + BLAKE2b + XChaCha20-Poly1305 + Ed25519, reusing the Part 9 DM primitives). Each message then costs ONE encryption regardless of member count:
- `#define SK_CHAIN_KEY_BYTES        32u` — message_key = BLAKE2b-256(key = chain_key, "clack-sk-msg-v1") chain_key' = BLAKE2b-256(key = chain_key, "clack-sk-chain-v1")
- `#define SK_CHAIN_KEY_BYTES        32u` — Used chain and message keys are wiped immediately (forward secrecy within an epoch). Every envelope is signed with the sender's Ed25519 identity key, because a symmetric chain alone would let any member forge any other member's messages. A member leaving makes everyone else generate a new epoch, so the old chain keys the leaver holds decrypt nothing new.
- `#define SK_CHAIN_KEY_BYTES        32u` — Built only on libsodium (no custom primitives).
- `#define SK_MAX_FORWARD_SKIP       2000u` — Furthest a single message may ratchet a receiver forward. Bounds the work (and the skipped keys) one hostile envelope can cause.
- `#define SK_SKIPPED_WINDOW         64u` — Skipped message keys kept for out-of-order delivery, per receiver chain.
- `#define SK_DIST_PLAIN_BYTES       (1u + 4u + 4u + SK_CHAIN_KEY_BYTES)` — Distribution plaintext: version(1) + epoch(4) + iteration(4) + chain_key(32).
- `#define SK_AAD_BYTES                 52u` — AAD v1: "clack-grp-v1"(12) + channel_id(8) + sender_id(8) + epoch(4) + iteration(4) + sender_msg_id(8) + sender_ts_ms(8) = 52 bytes.
- `#define SK_AAD_V2_BYTES              61u` — AAD v2 (Part 12 / protocol_v11): binds msg_kind(1) + target_message_id(8) alongside author_id.
- `#define SK_ENVELOPE_HEADER_BYTES     (1u + 1u + 4u + 4u + 8u + 8u + E2EE_NONCE_BYTES + E2EE_S...` — Envelope header v1: version(1) + flags(1) + epoch(4) + iteration(4) + sender_msg_id(8) + sender_ts_ms(8) + nonce(24) + ed25519_sig(64) = 114 bytes.
- `#define SK_ENVELOPE_V2_HEADER_BYTES  (1u + 1u + 4u + 4u + 8u + 8u + 8u + E2EE_NONCE_BYTES + E...` — Envelope header v2: + target_message_id(8) = 122 bytes; + tag(16) = 138 bytes.
- `typedef struct {` — One Sender Key chain (ours to send with, or a copy of a peer's).
- `uint32_t epoch;` — Random non-zero id, logged in every envelope header.
- `uint32_t iteration;` — Index of the next message key.
- `uint8_t chain_key[SK_CHAIN_KEY_BYTES];` — SECRET.
- `uint8_t message_key[E2EE_KEY_BYTES];` — SECRET.
- `typedef struct {` — A peer's chain as we receive it, with the out-of-order window.
- `uint32_t skipped_cursor;` — Next slot to (re)use: the oldest one.
- `ErrCode sk_chain_generate(SkChain *out_chain);` — --- Chains ---------------------------------------------------------------
- `ErrCode sk_chain_generate(SkChain *out_chain);` — A fresh chain: random chain_key, random non-zero epoch, iteration 0.
- `ErrCode sk_chain_next_key(SkChain *chain, uint8_t out_message_key[E2EE_KEY_BYTES], uint32_t *...` — The message key for chain->iteration, then ratchets the chain forward and wipes the old chain key. ERR_LIMIT_REACHED when the chain is exhausted (the caller rotates to a new epoch).
- `void sk_receiver_expire(SkReceiver *rx, int64_t now_ms);` — Wipes skipped keys whose timer ran out.
- `uint32_t sk_receiver_skipped_count(const SkReceiver *rx);` — Number of skipped keys currently held (tests and diagnostics).
- `ErrCode sk_receiver_message_key(SkReceiver *rx, uint32_t iteration, int64_t now_ms,` — The message key for `iteration`, ratcheting forward (and caching skipped keys) or consuming a cached skipped key. Each key is handed out at most once: a second request for the same iteration fails with ERR_CRYPTO. Mutates rx; sk_group_open only commits the result after authentication.
- `ErrCode sk_dist_seal(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle...` — --- Distribution (pairwise sealed) ----------------------------------------
- `ErrCode sk_dist_seal(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle...` — Seals `chain` (its CURRENT iteration: a late joiner cannot read anything sent before) for one recipient. Writes SK_DIST_SEALED_BYTES.
- `ErrCode sk_dist_open(const E2eeIdentity *self, uint64_t self_user_id, const E2eePublicBundle...` — Verifies the sender's signature, decrypts, and checks the sealed epoch equals `outer_epoch` (the routing copy the hub saw).
- `ErrCode sk_group_seal(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,` — --- Group messages --------------------------------------------------------
- `ErrCode sk_group_seal(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,` — Seals `plain` with the chain's next message key (ratcheting it) under a fresh 192-bit nonce, binds the routing context in AAD and signs with the sender's Ed25519 identity.
- `ErrCode sk_group_seal_v2(const E2eeIdentity *sender_keys, SkChain *chain, uint64_t channel_id,` — Part 12 (v2): binds msg_kind and target_message_id with author_id (sender_id) into AAD & signature.
- `ErrCode sk_group_peek(ByteSlice envelope, uint32_t *out_epoch, uint32_t *out_iteration);` — Reads the cleartext epoch/iteration so the caller can pick the receiver chain (works for both v1 and v2 group envelopes). Nothing here is trusted until sk_group_open / sk_group_open_v2 succeeds.
- `ErrCode sk_group_open(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t channel...` — Verifies the Ed25519 signature first, then derives the message key on a copy of rx and decrypts; rx is only updated when everything checks out, so a forged or corrupted envelope can never advance (or wipe) a chain.
- `ErrCode sk_group_open_v2(const E2eePublicBundle *sender_bundle, SkReceiver *rx, uint64_t chan...` — Part 12 (v2): verifies expected (kind, target_message_id, author_id) in AAD and signature. Also accepts v1 envelopes when expected_kind == E2EE_MSG_POST && expected_target_id == 0.

## `totp.c`
- `size_t offset = mac[TOTP_SHA1_BYTES - 1u] & 0x0Fu;` — RFC 4226 section 5.3: dynamic truncation.
- `for (uint64_t step = first; step <= now_step + TOTP_WINDOW_STEPS; step++) {` — Every candidate is computed (no early exit), and compared without branching on the digits, so timing does not reveal which step matched.
- `buffer &= (1u << bits) - 1u;` — Keep only the unread bits (at most 4).

## `totp.h`
- `#define TOTP_SECRET_BYTES   20u` — Time-based one-time passwords (RFC 6238 over RFC 4226 HOTP), the variant every authenticator app understands: HMAC-SHA1, 30 second steps, 6 digits.
- `#define TOTP_SECRET_BYTES   20u` — HMAC-SHA1 comes from OpenSSL (libsodium has no SHA-1). A build without OpenSSL reports ERR_UNAVAILABLE from totp_code, and the hub then does not offer 2FA (PROTO_FEATURE_TOTP is clear). Nothing here is home-grown cryptography: only the RFC's truncation and the base32 text encoding.
- `#define TOTP_SECRET_BYTES   20u` — 160 bits, as RFC 4226 recommends.
- `#define TOTP_WINDOW_STEPS   1u` — Steps accepted on either side of now (clock drift between phone and hub).
- `#define TOTP_BASE32_CHARS   32u` — Unpadded base32 of a 20-byte secret: 32 characters.
- `#define TOTP_MAX_URI_BYTES  512u` — otpauth://totp/<issuer>:<name>?secret=...&issuer=... (both percent-encoded).
- `bool totp_is_available(void);` — True when this build can compute codes (OpenSSL present).
- `ErrCode totp_hotp(const uint8_t *secret, size_t secret_len, uint64_t counter, uint32_t digits,` — The HOTP value for `counter`, reduced to `digits` (6..8) decimal digits.
- `ErrCode totp_code(const uint8_t secret[TOTP_SECRET_BYTES], uint64_t step, uint32_t *out_code);` — The 6-digit code for a 30 second step.
- `uint64_t totp_step_at(int64_t unix_seconds);` — The step a Unix time (seconds) falls into.
- `ErrCode totp_verify(const uint8_t secret[TOTP_SECRET_BYTES], uint32_t code, int64_t unix_seco...` — Accepts `code` for any step in [now - window, now + window] that is strictly later than `last_used_step` (so a code can never be replayed). On success out_step is the matching step, to be stored as the new last_used_step.
- `ErrCode totp_base32_encode(const uint8_t *data, size_t len, char *out, size_t out_cap);` — RFC 4648 base32 without padding (A-Z, 2-7). `out` gets ceil(len * 8 / 5) characters plus a NUL; returns ERR_BUFFER_TOO_SMALL otherwise.
- `ErrCode totp_provisioning_uri(const uint8_t secret[TOTP_SECRET_BYTES], StrSlice issuer, StrSl...` — The authenticator provisioning URI (Key Uri Format). `issuer` and `account` are percent-encoded; both must be non-empty valid UTF-8.
- `bool totp_parse_code(StrSlice typed, uint32_t *out_code);` — Parses user input: digits only after removing spaces; 6 digits exactly.

## `update_manifest.c`
- `void update_key_id(const uint8_t public_key[UPDATE_PUBLIC_KEY_BYTES], uint8_t out_id[UPDATE_K...` — Small helpers
- `return -1;` — Lowercase only: one spelling per value.
- `static bool update_parse_u64(StrSlice text, uint64_t max, uint64_t *out) {` — Decimal without sign, leading zeros (except "0") or overflow past max.
- `static void update_split(StrSlice line, StrSlice *out_head, StrSlice *out_rest) {` — Splits `line` at the first space: *out_head is the word, *out_rest the remainder.
- `static bool update_find_sig(ByteSlice raw, StrSlice *out_body, StrSlice *out_sig_line) {` — Signature (step 1)
- `static bool update_find_sig(ByteSlice raw, StrSlice *out_body, StrSlice *out_sig_line) {` — Finds the "sig " line, which must be the last line. *out_body is everything before it.
- `size_t end = raw.len - 1u;` — The final '\n'.
- `return false;` — No body at all.
- `return ERR_CRYPTO;` — The named key did not sign this body.
- `return ERR_CRYPTO;` — Signed by a key this build does not trust.
- `typedef struct {` — Body (step 2): only ever reached for authentic bytes, still parsed strictly
- `return false;` — Unknown keys are refused: a newer format needs a new magic line.
- `for (size_t i = 0; i < line.len; i++) {` — Bytes >= 0x80 are checked as UTF-8 by the notes rule; everywhere else update_copy_name / the hex and decimal parsers refuse them.
- `return false;` — update_find_sig guarantees a trailing '\n'.
- `static const UpdateArtifact *update_pick_artifact(const UpdateManifest *m, const UpdatePolicy...` — Policy (step 3)
- `if (manifest->sequence < policy->min_sequence) {` — An old manifest replayed by a mirror: neither a rollback nor a freeze may succeed, whatever its version says.
- `ErrCode update_manifest_sign(StrSlice body, const uint8_t secret_key[UPDATE_SECRET_KEY_BYTES]...` — Signing (release tool)
- `size_t sig_line = 4u + UPDATE_KEY_ID_BYTES * 2u + 1u + UPDATE_SIGNATURE_BYTES * 2u + 1u;` — "sig " + 16 hex + " " + 128 hex + "\n"

## `update_manifest.h`
- **File overview:** Part 22: Ed25519-signed release manifests for the auto-updater.
- `#include <stdbool.h>` — A manifest is a small text file (documentation/packaging_and_updates.md):
- `#include <stdbool.h>` — clack-update 1 channel stable version 0.2.0 sequence 7 released 1765929600 expires 1768521600 artifact macos-arm64 dmg 48213112 <sha256 hex> https://host/Clack-0.2.0-macos-arm64.dmg notes Faster start and signed installers. sig <key id, 16 hex> <Ed25519 signature, 128 hex>
- `#include <stdbool.h>` — The signature covers every byte before the "sig " line. Security order, all of it before anything touches disk: 1. size cap (UPDATE_MAX_MANIFEST_BYTES), then the signature against the release keys pinned in the binary (never keys from a file or prefs); 2. only then the body is parsed, strictly (ASCII, LF, known keys only); 3. policy: same channel, version newer than the running one, sequence not below the highest one seen (rollback), not past "expires" (freeze), an artifact for this platform; 4. the downloaded artifact must match size and SHA-256 exactly before it is renamed into place under its digest (never its remote name).
- `#define UPDATE_MAX_ARTIFACT_BYTES (1024ull * 1024ull * 1024ull)` — Installers are tens of MB; anything this large is refused before download.
- `char platform[UPDATE_MAX_PLATFORM_BYTES];` — e.g. macos-arm64, windows-x86_64, linux-x86_64.
- `char kind[UPDATE_MAX_KIND_BYTES];` — dmg, exe, msi, appimage, deb, rpm, flatpak.
- `char url[UPDATE_MAX_URL_BYTES];` — https:// only.
- `uint64_t sequence;` — Strictly increasing across every release of a channel.
- `uint8_t key_id[UPDATE_KEY_ID_BYTES];` — Which pinned key signed it.
- `typedef struct {` — What the running client is and has seen.
- `const char *channel;` — e.g. "stable".
- `UpdateVersion current;` — The running version.
- `uint64_t min_sequence;` — Highest sequence accepted before (0 = none yet).
- `const char *platform;` — This build's platform id.
- `const char *const *kinds;` — Acceptable artifact kinds, most preferred first.
- `UPDATE_VERDICT_AVAILABLE,` — Newer and acceptable: *out_artifact is set.
- `UPDATE_VERDICT_UP_TO_DATE,` — Same or older version (not an attack by itself).
- `UPDATE_VERDICT_ROLLBACK,` — Sequence below one already accepted: refused.
- `UPDATE_VERDICT_EXPIRED,` — Past "expires" (a frozen, replayed manifest).
- `UPDATE_VERDICT_NO_ARTIFACT,` — Nothing for this platform / package kind.
- `void update_key_id(const uint8_t public_key[UPDATE_PUBLIC_KEY_BYTES], uint8_t out_id[UPDATE_K...` — The first UPDATE_KEY_ID_BYTES of BLAKE2b-256(public key): names a key in a manifest so release keys can be rotated with two of them pinned.
- `int update_version_compare(UpdateVersion a, UpdateVersion b);` — <0, 0, >0 like strcmp.
- `ErrCode update_manifest_verify(ByteSlice raw, const UpdateKey *keys, size_t key_count, Update...` — Steps 1 and 2 above. ERR_TOO_LARGE, ERR_CRYPTO (no pinned key matches or the signature is wrong) or ERR_MALFORMED_PACKET. *out is untouched on failure.
- `UpdateVerdict update_manifest_evaluate(const UpdateManifest *manifest, const UpdatePolicy *po...` — Step 3. Pure.
- `ErrCode update_manifest_sign(StrSlice body, const uint8_t secret_key[UPDATE_SECRET_KEY_BYTES]...` — For tools/clack_release.c and tests: appends "sig <id> <signature>\n" to `body` (which must end with '\n') signed with an Ed25519 secret key. out_len is the signed manifest's length.
- `ErrCode update_keypair(const uint8_t *seed32, uint8_t out_public[UPDATE_PUBLIC_KEY_BYTES],` — Release keypair for tools/clack_release.c. A NULL seed draws a random one; tests pass a fixed 32-byte seed for reproducible keys.
- `void update_hex_encode(const uint8_t *bytes, size_t len, char *out);` — Lowercase hex helpers shared with the tool and the updater.
- `void update_hex_encode(const uint8_t *bytes, size_t len, char *out);` — out: 2 * len + 1.

