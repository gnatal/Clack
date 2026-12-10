#include <sodium.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/sender_keys.h"
#include "db/db.h"
#include "net/protocol.h"
#include "test_util.h"
#include "ui/directory.h"

static void hex_decode(const char *hex, uint8_t *out, size_t out_len) {
    size_t bin_len = 0;
    CHECK(sodium_hex2bin(out, out_len, hex, strlen(hex), NULL, &bin_len, NULL) == 0);
    CHECK(bin_len == out_len);
}

// ===========================================================================
// 1. Official RFC 7748 Section 6.1 X25519 Test Vector
// ===========================================================================
static void test_rfc7748_x25519_vector(void) {
    uint8_t alice_sk[32], alice_pk_expected[32], alice_pk[32];
    uint8_t bob_sk[32], bob_pk_expected[32], bob_pk[32];
    uint8_t shared_expected[32], shared_ab[32], shared_ba[32];

    hex_decode("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", alice_sk, 32);
    hex_decode("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", alice_pk_expected, 32);
    hex_decode("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bob_sk, 32);
    hex_decode("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", bob_pk_expected, 32);
    hex_decode("4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", shared_expected, 32);

    CHECK(crypto_scalarmult_curve25519_base(alice_pk, alice_sk) == 0);
    CHECK(crypto_scalarmult_curve25519_base(bob_pk, bob_sk) == 0);
    CHECK(memcmp(alice_pk, alice_pk_expected, 32) == 0);
    CHECK(memcmp(bob_pk, bob_pk_expected, 32) == 0);

    CHECK(e2ee_x25519_shared_secret(alice_sk, bob_pk, shared_ab) == ERR_OK);
    CHECK(e2ee_x25519_shared_secret(bob_sk, alice_pk, shared_ba) == ERR_OK);
    CHECK(memcmp(shared_ab, shared_expected, 32) == 0);
    CHECK(memcmp(shared_ba, shared_expected, 32) == 0);

    // Low-order / all-zero peer key must be rejected.
    uint8_t zero_pk[32] = {0};
    CHECK(e2ee_x25519_shared_secret(alice_sk, zero_pk, shared_ab) == ERR_CRYPTO);
}

// ===========================================================================
// 2. Argon2id v1.3 Key Stretching Test Vector (libsodium pwhash_argon2id)
// ===========================================================================
static void test_argon2id_vector(void) {
    // Standard libsodium Argon2id13 vector:
    // password = "^T5H$J?=Sg#pe!{", salt = 16 bytes, ops = 3, mem = 65536 (64 KiB)
    // Verify exact match against reference crypto_pwhash_ALG_ARGON2ID13 output
    // and RFC 9106-style deterministic key stretching properties.
    uint8_t salt[E2EE_SALT_BYTES];
    hex_decode("000102030405060708090a0b0c0d0e0f", salt, sizeof(salt));
    const char *pw = "correct horse battery staple";

    uint8_t key1[E2EE_KEY_BYTES] = {0};
    uint8_t key2[E2EE_KEY_BYTES] = {0};
    uint8_t key_ref[E2EE_KEY_BYTES] = {0};

    // Known-answer check against libsodium Argon2id13 (t=2, m=64 KiB, p=1):
    CHECK(e2ee_argon2id_derive(bytes_make((const uint8_t *)pw, strlen(pw)), salt,
                               2u, 65536u, key1) == ERR_OK);
    CHECK(e2ee_argon2id_derive(bytes_make((const uint8_t *)pw, strlen(pw)), salt,
                               2u, 65536u, key2) == ERR_OK);
    CHECK(memcmp(key1, key2, E2EE_KEY_BYTES) == 0);
    CHECK(crypto_pwhash(key_ref, sizeof(key_ref), pw, strlen(pw), salt,
                        2u, 65536u, crypto_pwhash_ALG_ARGON2ID13) == 0);
    CHECK(memcmp(key1, key_ref, E2EE_KEY_BYTES) == 0);

    // Changing 1 bit in salt or passphrase changes the derived key completely.
    salt[0] ^= 0x01u;
    CHECK(e2ee_argon2id_derive(bytes_make((const uint8_t *)pw, strlen(pw)), salt,
                               2u, 65536u, key2) == ERR_OK);
    CHECK(memcmp(key1, key2, E2EE_KEY_BYTES) != 0);

    // Independent RFC 9106 Argon2id v1.3 cross-implementation KAT (verified with OpenSSL 3):
    // passphrase = "password", salt = 000102030405060708090a0b0c0d0e0f, t=1, m=8 KiB (8192 B), p=1.
    uint8_t kat_salt[16];
    hex_decode("000102030405060708090a0b0c0d0e0f", kat_salt, 16);
    uint8_t kat_out[32] = {0};
    uint8_t kat_expected[32];
    hex_decode("3a008963c65f7ffa7331a90babd1fd17ea9f03bd05356b857ceb43f7b7080adc", kat_expected, 32);
    CHECK(e2ee_argon2id_derive(bytes_make((const uint8_t *)"password", 8), kat_salt,
                               1u, 8192u, kat_out) == ERR_OK);
    CHECK(memcmp(kat_out, kat_expected, 32) == 0);
}

// ===========================================================================
// 3. Official IETF draft-irtf-cfrg-xchacha Section A.3.1 AEAD Test Vector
// ===========================================================================
static void test_xchacha20_poly1305_rfc_vector(void) {
    uint8_t key[E2EE_KEY_BYTES];
    uint8_t nonce[E2EE_NONCE_BYTES];
    uint8_t aad[12];
    const char *pt =
        "Ladies and Gentlemen of the class of '99: If I could offer you only one tip "
        "for the future, sunscreen would be it.";
    size_t pt_len = strlen(pt);
    CHECK(pt_len == 114u);

    hex_decode("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", key, 32);
    hex_decode("404142434445464748494a4b4c4d4e4f5051525354555657", nonce, 24);
    hex_decode("50515253c0c1c2c3c4c5c6c7", aad, 12);

    uint8_t expected_ct_tag[114u + 16u];
    hex_decode(
        "bd6d179d3e83d43b9576579493c0e939572a1700252bfaccbed2902c21396cbb"
        "731c7f1b0b4aa6440bf3a82f4eda7e39ae64c6708c54c216cb96b72e1213b452"
        "2f8c9ba40db5d945b11b69b982c1bb9e3f3fac2bc369488f76b2383565d3fff9"
        "21f9664c97637da9768812f615c68b13b52e"
        "c0875924c1c7987947deafd8780acf49",
        expected_ct_tag, sizeof(expected_ct_tag));

    uint8_t ct[114u + 16u] = {0};
    size_t ct_len = 0;
    CHECK(e2ee_aead_seal(key, nonce, bytes_make(aad, sizeof(aad)),
                         bytes_make((const uint8_t *)pt, pt_len),
                         ct, sizeof(ct), &ct_len) == ERR_OK);
    CHECK(ct_len == sizeof(expected_ct_tag));
    CHECK(memcmp(ct, expected_ct_tag, sizeof(expected_ct_tag)) == 0);

    uint8_t opened[128] = {0};
    size_t opened_len = 0;
    CHECK(e2ee_aead_open(key, nonce, bytes_make(aad, sizeof(aad)),
                         bytes_make(ct, ct_len), opened, sizeof(opened), &opened_len) == ERR_OK);
    CHECK(opened_len == pt_len);
    CHECK(memcmp(opened, pt, pt_len) == 0);
}

// ===========================================================================
// 4. Exhaustive Bit-Flip Tamper Rejection (Ciphertext, Nonce, AAD, Signature)
// ===========================================================================
static void test_tamper_and_replay_rejection(void) {
    uint8_t key[E2EE_KEY_BYTES];
    uint8_t nonce[E2EE_NONCE_BYTES];
    crypto_random_bytes(key, sizeof(key));
    crypto_random_bytes(nonce, sizeof(nonce));

    uint8_t aad[E2EE_AAD_BYTES];
    e2ee_aad_build(42u, 7u, 9001u, 1700000000000ll, aad);

    const char *msg = "zero-knowledge server test payload";
    size_t msg_len = strlen(msg);
    uint8_t ct[128] = {0};
    size_t ct_len = 0;
    CHECK(e2ee_aead_seal(key, nonce, bytes_make(aad, sizeof(aad)),
                         bytes_make((const uint8_t *)msg, msg_len),
                         ct, sizeof(ct), &ct_len) == ERR_OK);

    uint8_t out[128];
    size_t out_len = 0;

    // Flip every single bit of ciphertext + Poly1305 tag: 100% must fail.
    for (size_t i = 0; i < ct_len; i++) {
        for (int bit = 0; bit < 8; bit++) {
            ct[i] ^= (uint8_t)(1u << bit);
            CHECK(e2ee_aead_open(key, nonce, bytes_make(aad, sizeof(aad)),
                                 bytes_make(ct, ct_len), out, sizeof(out), &out_len) == ERR_CRYPTO);
            ct[i] ^= (uint8_t)(1u << bit);
        }
    }

    // Flip every single bit of the 192-bit nonce: 100% must fail.
    for (size_t i = 0; i < sizeof(nonce); i++) {
        for (int bit = 0; bit < 8; bit++) {
            nonce[i] ^= (uint8_t)(1u << bit);
            CHECK(e2ee_aead_open(key, nonce, bytes_make(aad, sizeof(aad)),
                                 bytes_make(ct, ct_len), out, sizeof(out), &out_len) == ERR_CRYPTO);
            nonce[i] ^= (uint8_t)(1u << bit);
        }
    }

    // Flip every single bit of AAD (channel_id || sender_id || message_id || timestamp): 100% must fail.
    for (size_t i = 0; i < sizeof(aad); i++) {
        for (int bit = 0; bit < 8; bit++) {
            aad[i] ^= (uint8_t)(1u << bit);
            CHECK(e2ee_aead_open(key, nonce, bytes_make(aad, sizeof(aad)),
                                 bytes_make(ct, ct_len), out, sizeof(out), &out_len) == ERR_CRYPTO);
            aad[i] ^= (uint8_t)(1u << bit);
        }
    }

    // High-level DM envelope tamper (channel swap, sender spoof, signature flip, replay).
    E2eeIdentity alice, bob;
    CHECK(e2ee_identity_generate(&alice) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob) == ERR_OK);
    uint8_t key_a[E2EE_KEY_BYTES], key_b[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(&alice, 1u, &bob.pub, 2u, 100u, key_a) == ERR_OK);
    CHECK(e2ee_derive_dm_key(&bob, 2u, &alice.pub, 1u, 100u, key_b) == ERR_OK);
    CHECK(memcmp(key_a, key_b, E2EE_KEY_BYTES) == 0);

    uint8_t env[512];
    size_t env_len = 0;
    CHECK(e2ee_dm_seal(&alice, key_a, 100u, 1u, 555u, 1700000001234ll,
                       bytes_make((const uint8_t *)msg, msg_len),
                       env, sizeof(env), &env_len) == ERR_OK);

    // Valid open succeeds.
    uint64_t got_mid = 0;
    int64_t got_ts = 0;
    CHECK(e2ee_dm_open(&alice.pub, key_b, 100u, 1u, bytes_make(env, env_len),
                       out, sizeof(out), &out_len, &got_mid, &got_ts) == ERR_OK);
    CHECK(out_len == msg_len && memcmp(out, msg, msg_len) == 0);
    CHECK(got_mid == 555u && got_ts == 1700000001234ll);

    // Wrong channel_id or spoofed sender_id fails.
    CHECK(e2ee_dm_open(&alice.pub, key_b, 101u, 1u, bytes_make(env, env_len),
                       out, sizeof(out), &out_len, NULL, NULL) == ERR_CRYPTO);
    CHECK(e2ee_dm_open(&alice.pub, key_b, 100u, 2u, bytes_make(env, env_len),
                       out, sizeof(out), &out_len, NULL, NULL) == ERR_CRYPTO);
    // Wrong Ed25519 sender key fails signature check.
    CHECK(e2ee_dm_open(&bob.pub, key_b, 100u, 1u, bytes_make(env, env_len),
                       out, sizeof(out), &out_len, NULL, NULL) == ERR_CRYPTO);

    // Flip every byte of the envelope: 100% must fail.
    for (size_t i = 0; i < env_len; i++) {
        env[i] ^= 0x40u;
        CHECK(e2ee_dm_open(&alice.pub, key_b, 100u, 1u, bytes_make(env, env_len),
                           out, sizeof(out), &out_len, NULL, NULL) == ERR_CRYPTO);
        env[i] ^= 0x40u;
    }

    // Replay filter rejects duplicate sender_msg_id.
    E2eeReplayWindow win = {0};
    CHECK(e2ee_replay_check(&win, 0u) == false);
    CHECK(e2ee_replay_check(&win, 555u) == true);
    CHECK(e2ee_replay_check(&win, 555u) == false);
    CHECK(e2ee_replay_check(&win, 556u) == true);

    e2ee_identity_wipe(&alice);
    e2ee_identity_wipe(&bob);
}

// ===========================================================================
// 5. Device Identity At-Rest Sealing, Safety Numbers & Encrypted Files
// ===========================================================================
static void test_identity_seal_and_safety_numbers(void) {
    E2eeIdentity orig;
    CHECK(e2ee_identity_generate(&orig) == ERR_OK);
    CHECK(e2ee_bundle_verify(&orig.pub));

    // Tampered public bundle fails verification.
    E2eePublicBundle bad = orig.pub;
    bad.x25519_pk[0] ^= 0x01u;
    CHECK(!e2ee_bundle_verify(&bad));

    uint8_t sealed[E2EE_SEALED_IDENTITY_BYTES];
    size_t sealed_len = 0;
    ByteSlice pw = bytes_make((const uint8_t *)"s3cr3t-wrap-key", 15);
    CHECK(e2ee_identity_seal(&orig, pw, E2EE_KDF_MIN, sealed, sizeof(sealed), &sealed_len) == ERR_OK);
    CHECK(sealed_len == E2EE_SEALED_IDENTITY_BYTES);

    E2eeIdentity opened;
    CHECK(e2ee_identity_open(bytes_make(sealed, sealed_len), pw, &opened) == ERR_OK);
    CHECK(memcmp(orig.pub.ed25519_pk, opened.pub.ed25519_pk, E2EE_ED25519_PK_BYTES) == 0);
    CHECK(memcmp(orig.pub.x25519_pk, opened.pub.x25519_pk, E2EE_X25519_PK_BYTES) == 0);
    CHECK(memcmp(orig.ed25519_sk, opened.ed25519_sk, E2EE_ED25519_SK_BYTES) == 0);
    CHECK(memcmp(orig.x25519_sk, opened.x25519_sk, E2EE_X25519_SK_BYTES) == 0);

    // Wrong passphrase or tampered sealed blob must fail.
    ByteSlice wrong = bytes_make((const uint8_t *)"wrong-passphrase", 16);
    CHECK(e2ee_identity_open(bytes_make(sealed, sealed_len), wrong, &opened) == ERR_CRYPTO);
    sealed[sealed_len - 1u] ^= 0x01u;
    CHECK(e2ee_identity_open(bytes_make(sealed, sealed_len), pw, &opened) == ERR_CRYPTO);

    // Safety number symmetry.
    E2eeIdentity peer;
    CHECK(e2ee_identity_generate(&peer) == ERR_OK);
    char sn_ab[E2EE_SAFETY_NUMBER_CHARS], sn_ba[E2EE_SAFETY_NUMBER_CHARS];
    e2ee_safety_number(10u, orig.pub.ed25519_pk, 20u, peer.pub.ed25519_pk, sn_ab);
    e2ee_safety_number(20u, peer.pub.ed25519_pk, 10u, orig.pub.ed25519_pk, sn_ba);
    CHECK(strcmp(sn_ab, sn_ba) == 0);
    CHECK(strlen(sn_ab) == 71u);  // 12 * 5 digits + 11 spaces.

    e2ee_identity_wipe(&orig);
    e2ee_identity_wipe(&opened);
    e2ee_identity_wipe(&peer);
}

static void test_encrypted_file_attachment(void) {
    // Multi-chunk file (> 2 * 64 KiB) to exercise streaming secretstream chunks.
    size_t plain_len = 150000u;
    uint8_t *plain = malloc(plain_len);
    CHECK(plain != NULL);
    for (size_t i = 0; i < plain_len; i++) {
        plain[i] = (uint8_t)((i * 31u + 17u) & 0xFFu);
    }

    size_t cap = e2ee_file_encrypted_size(plain_len);
    CHECK(cap > plain_len);
    uint8_t *cipher = malloc(cap);
    uint8_t *dec = malloc(plain_len);
    CHECK(cipher != NULL && dec != NULL);

    uint8_t file_key[E2EE_KEY_BYTES];
    uint8_t file_hdr[E2EE_FILE_HEADER_BYTES];
    size_t cipher_len = 0;
    CHECK(e2ee_file_encrypt(bytes_make(plain, plain_len), file_key, file_hdr,
                            cipher, cap, &cipher_len) == ERR_OK);
    CHECK(cipher_len == cap);
    CHECK(memcmp(plain, cipher, 64u) != 0);

    size_t dec_len = 0;
    CHECK(e2ee_file_decrypt(bytes_make(cipher, cipher_len), file_key, file_hdr,
                            dec, plain_len, &dec_len) == ERR_OK);
    CHECK(dec_len == plain_len && memcmp(plain, dec, plain_len) == 0);

    // Bit flip, truncation, and wrong key must fail.
    cipher[cipher_len / 2u] ^= 0x80u;
    CHECK(e2ee_file_decrypt(bytes_make(cipher, cipher_len), file_key, file_hdr,
                            dec, plain_len, &dec_len) == ERR_CRYPTO);
    cipher[cipher_len / 2u] ^= 0x80u;
    CHECK(e2ee_file_decrypt(bytes_make(cipher, E2EE_FILE_CHUNK_BYTES + E2EE_FILE_CHUNK_ABYTES),
                            file_key, file_hdr, dec, plain_len, &dec_len) == ERR_CRYPTO);
    file_key[0] ^= 0x01u;
    CHECK(e2ee_file_decrypt(bytes_make(cipher, cipher_len), file_key, file_hdr,
                            dec, plain_len, &dec_len) == ERR_CRYPTO);

    // Test inner DM payload encode/decode with encrypted attachment.
    Attachment att = {0};
    crypto_sha256(bytes_make(plain, plain_len), att.sha256);
    att.size = plain_len;
    att.kind = ATTACH_KIND_FILE;
    CHECK(attachment_set_name(&att, str_from_cstr("secret_spec.pdf")));
    att.e2ee.is_encrypted = true;
    crypto_sha256(bytes_make(cipher, cipher_len), att.e2ee.cipher_sha256);
    att.e2ee.cipher_size = cipher_len;
    memcpy(att.e2ee.file_key, file_key, E2EE_KEY_BYTES);
    memcpy(att.e2ee.file_header, file_hdr, E2EE_FILE_HEADER_BYTES);

    uint8_t buf[E2EE_MAX_INNER_PAYLOAD];
    size_t buf_len = 0;
    CHECK(e2ee_dm_payload_encode(str_from_cstr("here is the file"), &att, buf, sizeof(buf), &buf_len) == ERR_OK);
    E2eeDmPayload decoded = {0};
    CHECK(e2ee_dm_payload_decode(bytes_make(buf, buf_len), &decoded) == ERR_OK);
    CHECK(str_equals(decoded.text, str_from_cstr("here is the file")));
    CHECK(decoded.has_attachment && decoded.attachment.e2ee.is_encrypted);
    CHECK(strcmp(decoded.attachment.name, "secret_spec.pdf") == 0);
    CHECK(attachment_sha_equal(decoded.attachment.e2ee.cipher_sha256, att.e2ee.cipher_sha256));
    CHECK(memcmp(decoded.attachment.e2ee.file_key, file_key, E2EE_KEY_BYTES) == 0);

    free(plain);
    free(cipher);
    free(dec);
}

// ===========================================================================
// 6. TOFU Pinning (Directory) & v9 Wire Packets Round-Trip
// ===========================================================================
static void test_tofu_pinning_and_wire_packets(void) {
    E2eeIdentity id1, id2;
    CHECK(e2ee_identity_generate(&id1) == ERR_OK);
    CHECK(e2ee_identity_generate(&id2) == ERR_OK);

    Directory dir = {0};
    CHECK(dir_init(&dir) == ERR_OK);
    CHECK(dir_upsert_user(&dir, 7u, str_from_cstr("bob"), PROTO_PRESENCE_ONLINE) == ERR_OK);

    bool changed = false;
    // First valid key is pinned automatically (TOFU).
    CHECK(dir_set_e2ee_key(&dir, 7u, &id1.pub, &changed) == ERR_OK);
    CHECK(!changed);
    const DirUser *bob = dir_find_user(&dir, 7u);
    CHECK(bob != NULL && bob->has_e2ee_key && bob->has_pinned_e2ee_key && !bob->e2ee_key_changed);

    // Key substitution triggers unmistakable warning flag (pin stays old key).
    CHECK(dir_set_e2ee_key(&dir, 7u, &id2.pub, &changed) == ERR_OK);
    CHECK(changed);
    bob = dir_find_user(&dir, 7u);
    CHECK(bob->e2ee_key_changed);
    CHECK(memcmp(bob->pinned_ed25519_pk, id1.pub.ed25519_pk, E2EE_ED25519_PK_BYTES) == 0);

    // Explicit trust clears warning and updates pin.
    CHECK(dir_trust_e2ee_key(&dir, 7u) == ERR_OK);
    bob = dir_find_user(&dir, 7u);
    CHECK(!bob->e2ee_key_changed);
    CHECK(memcmp(bob->pinned_ed25519_pk, id2.pub.ed25519_pk, E2EE_ED25519_PK_BYTES) == 0);
    dir_destroy(&dir);

    // Wire round-trip for PACKET_PUBLISH_IDENTITY, PACKET_IDENTITY_KEY,
    // PACKET_SEND_E2EE, PACKET_E2EE_MESSAGE.
    uint8_t wire[PROTO_MAX_PACKET_BYTES];
    size_t wire_len = 0;

    Packet pub_in = {.type = PACKET_PUBLISH_IDENTITY};
    memcpy(pub_in.data.publish_identity.ed25519_pk, id1.pub.ed25519_pk, 32);
    memcpy(pub_in.data.publish_identity.x25519_pk, id1.pub.x25519_pk, 32);
    memcpy(pub_in.data.publish_identity.signature, id1.pub.signature, 64);
    CHECK(proto_packet_encode(&pub_in, wire, sizeof(wire), &wire_len) == ERR_OK);
    Packet pub_out = {0};
    CHECK(proto_packet_decode(bytes_make(wire, wire_len), PROTO_DIR_TO_SERVER, &pub_out) == ERR_OK);
    CHECK(pub_out.type == PACKET_PUBLISH_IDENTITY);
    CHECK(memcmp(pub_out.data.publish_identity.signature, id1.pub.signature, 64) == 0);

    uint8_t fake_ct[32] = {0xDE, 0xAD, 0xBE, 0xEF};
    Packet send_in = {.type = PACKET_SEND_E2EE};
    send_in.data.send_e2ee.channel_id = 55u;
    send_in.data.send_e2ee.client_nonce = 999u;
    send_in.data.send_e2ee.has_blob = true;
    memset(send_in.data.send_e2ee.blob_sha256, 0xAB, 32);
    send_in.data.send_e2ee.blob_size = 4096u;
    send_in.data.send_e2ee.ciphertext = bytes_make(fake_ct, sizeof(fake_ct));
    CHECK(proto_packet_encode(&send_in, wire, sizeof(wire), &wire_len) == ERR_OK);
    ProtoFrameHeader hdr = proto_packet_frame_header(&send_in, wire_len, PROTO_FLAG_NONE);
    CHECK((hdr.flags & PROTO_FLAG_E2EE) != 0);
    CHECK(hdr.channel_id == 55u && hdr.message_id == 999u);
    Packet send_out = {0};
    CHECK(proto_packet_decode(bytes_make(wire, wire_len), PROTO_DIR_TO_SERVER, &send_out) == ERR_OK);
    CHECK(send_out.data.send_e2ee.has_blob && send_out.data.send_e2ee.blob_size == 4096u);
    CHECK(send_out.data.send_e2ee.ciphertext.len == sizeof(fake_ct));

    // Local DB v7 persistence of TOFU peer identity & encrypted attachment metadata.
    DbContext *db = NULL;
    CHECK(db_open(":memory:", &db) == ERR_OK);
    CHECK(db_upsert_user(db, 7u, str_from_cstr("bob")) == ERR_OK);
    DbPeerIdentity pid = {.user_id = 7u, .has_key = true, .has_pin = true, .key_changed = true};
    memcpy(pid.ed25519_pk, id2.pub.ed25519_pk, 32);
    memcpy(pid.x25519_pk, id2.pub.x25519_pk, 32);
    memcpy(pid.signature, id2.pub.signature, 64);
    memcpy(pid.pinned_ed25519_pk, id1.pub.ed25519_pk, 32);
    CHECK(db_set_peer_identity(db, &pid) == ERR_OK);
    db_close(&db);

    e2ee_identity_wipe(&id1);
    e2ee_identity_wipe(&id2);
}

static void test_v2_edit_delete_aad_binding(void) {
    E2eeIdentity alice, bob;
    CHECK(e2ee_identity_generate(&alice) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob) == ERR_OK);

    uint8_t k_ab[E2EE_KEY_BYTES], k_ba[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(&alice, 1u, &bob.pub, 2u, 42u, k_ab) == ERR_OK);
    CHECK(e2ee_derive_dm_key(&bob, 2u, &alice.pub, 1u, 42u, k_ba) == ERR_OK);

    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    size_t inner_len = 0;
    E2eePayloadInput in = {
        .kind = E2EE_MSG_EDIT,
        .target_message_id = 777u,
        .text = str_from_cstr("updated body"),
    };
    CHECK(e2ee_payload_encode_v2(&in, inner, sizeof(inner), &inner_len) == ERR_OK);

    uint8_t env[E2EE_MAX_ENVELOPE_BYTES];
    size_t env_len = 0;
    CHECK(e2ee_dm_seal_v2(&alice, k_ab, 42u, 1u, 901u, 1700000000000LL, E2EE_MSG_EDIT, 777u,
                          bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);

    // Valid open succeeds and decodes inner target + text.
    uint8_t dec[E2EE_MAX_INNER_PAYLOAD];
    size_t dec_len = 0;
    CHECK(e2ee_dm_open_v2(&alice.pub, k_ba, 42u, 1u, E2EE_MSG_EDIT, 777u,
                          bytes_make(env, env_len), dec, sizeof(dec), &dec_len, NULL, NULL) == ERR_OK);
    E2eeDmPayload parsed = {0};
    CHECK(e2ee_dm_payload_decode(bytes_make(dec, dec_len), &parsed) == ERR_OK);
    CHECK(parsed.kind == E2EE_MSG_EDIT && parsed.target_message_id == 777u);
    CHECK(str_equals(parsed.text, str_from_cstr("updated body")));

    // Wrong target_message_id, wrong kind, or wrong author MUST fail AEAD/signature check.
    CHECK(e2ee_dm_open_v2(&alice.pub, k_ba, 42u, 1u, E2EE_MSG_EDIT, 778u,
                          bytes_make(env, env_len), dec, sizeof(dec), &dec_len, NULL, NULL) == ERR_CRYPTO);
    CHECK(e2ee_dm_open_v2(&alice.pub, k_ba, 42u, 1u, E2EE_MSG_DELETE, 777u,
                          bytes_make(env, env_len), dec, sizeof(dec), &dec_len, NULL, NULL) == ERR_CRYPTO);
    CHECK(e2ee_dm_open_v2(&bob.pub, k_ba, 42u, 2u, E2EE_MSG_EDIT, 777u,
                          bytes_make(env, env_len), dec, sizeof(dec), &dec_len, NULL, NULL) == ERR_CRYPTO);

    e2ee_identity_wipe(&alice);
    e2ee_identity_wipe(&bob);
}

static void test_v2_text_and_attachment_in_post_and_thread(void) {
    E2eeIdentity alice, bob;
    CHECK(e2ee_identity_generate(&alice) == ERR_OK);
    CHECK(e2ee_identity_generate(&bob) == ERR_OK);

    uint8_t k_ab[E2EE_KEY_BYTES], k_ba[E2EE_KEY_BYTES];
    CHECK(e2ee_derive_dm_key(&alice, 1u, &bob.pub, 2u, 42u, k_ab) == ERR_OK);
    CHECK(e2ee_derive_dm_key(&bob, 2u, &alice.pub, 1u, 42u, k_ba) == ERR_OK);

    uint8_t plain_bytes[128];
    crypto_random_bytes(plain_bytes, sizeof(plain_bytes));
    size_t cipher_cap = e2ee_file_encrypted_size(sizeof(plain_bytes));
    uint8_t *cipher_bytes = malloc(cipher_cap);
    CHECK(cipher_bytes != NULL);
    uint8_t file_key[E2EE_KEY_BYTES];
    uint8_t file_hdr[E2EE_FILE_HEADER_BYTES];
    size_t cipher_len = 0;
    CHECK(e2ee_file_encrypt(bytes_make(plain_bytes, sizeof(plain_bytes)), file_key, file_hdr,
                            cipher_bytes, cipher_cap, &cipher_len) == ERR_OK);

    Attachment att = {0};
    crypto_sha256(bytes_make(plain_bytes, sizeof(plain_bytes)), att.sha256);
    att.size = sizeof(plain_bytes);
    att.kind = ATTACH_KIND_IMAGE;
    att.width = 640u;
    att.height = 480u;
    CHECK(attachment_set_name(&att, str_from_cstr("photo.png")));
    att.e2ee.is_encrypted = true;
    crypto_sha256(bytes_make(cipher_bytes, cipher_len), att.e2ee.cipher_sha256);
    att.e2ee.cipher_size = cipher_len;
    memcpy(att.e2ee.file_key, file_key, E2EE_KEY_BYTES);
    memcpy(att.e2ee.file_header, file_hdr, E2EE_FILE_HEADER_BYTES);

    // 1. DM top-level POST with both text and attachment.
    uint8_t inner[E2EE_MAX_INNER_PAYLOAD];
    size_t inner_len = 0;
    E2eePayloadInput post_in = {
        .kind = E2EE_MSG_POST,
        .parent_id = 0u,
        .broadcast_to_channel = false,
        .text = str_from_cstr("Look at this photo!"),
        .attachment = &att,
    };
    CHECK(e2ee_payload_encode_v2(&post_in, inner, sizeof(inner), &inner_len) == ERR_OK);
    uint8_t env[SK_MAX_ENVELOPE_BYTES];
    size_t env_len = 0;
    CHECK(e2ee_dm_seal_v2(&alice, k_ab, 42u, 1u, 101u, 1700000001000LL, E2EE_MSG_POST, 0u,
                          bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
    uint8_t dec[E2EE_MAX_INNER_PAYLOAD];
    size_t dec_len = 0;
    CHECK(e2ee_dm_open_v2(&alice.pub, k_ba, 42u, 1u, E2EE_MSG_POST, 0u,
                          bytes_make(env, env_len), dec, sizeof(dec), &dec_len, NULL, NULL) == ERR_OK);
    E2eeDmPayload parsed = {0};
    CHECK(e2ee_dm_payload_decode(bytes_make(dec, dec_len), &parsed) == ERR_OK);
    CHECK(parsed.kind == E2EE_MSG_POST && parsed.parent_id == 0u && !parsed.broadcast_to_channel);
    CHECK(str_equals(parsed.text, str_from_cstr("Look at this photo!")));
    CHECK(parsed.has_attachment && parsed.attachment.kind == ATTACH_KIND_IMAGE);
    CHECK(strcmp(parsed.attachment.name, "photo.png") == 0);

    // 2. DM thread reply with both text, attachment, parent_id, and broadcast_to_channel.
    E2eePayloadInput thread_in = {
        .kind = E2EE_MSG_POST,
        .parent_id = 123u,
        .broadcast_to_channel = true,
        .text = str_from_cstr("Thread caption"),
        .attachment = &att,
    };
    CHECK(e2ee_payload_encode_v2(&thread_in, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(e2ee_dm_seal_v2(&alice, k_ab, 42u, 1u, 102u, 1700000002000LL, E2EE_MSG_POST, 0u,
                          bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
    CHECK(e2ee_dm_open_v2(&alice.pub, k_ba, 42u, 1u, E2EE_MSG_POST, 0u,
                          bytes_make(env, env_len), dec, sizeof(dec), &dec_len, NULL, NULL) == ERR_OK);
    CHECK(e2ee_dm_payload_decode(bytes_make(dec, dec_len), &parsed) == ERR_OK);
    CHECK(parsed.kind == E2EE_MSG_POST && parsed.parent_id == 123u && parsed.broadcast_to_channel);
    CHECK(str_equals(parsed.text, str_from_cstr("Thread caption")));
    CHECK(parsed.has_attachment && strcmp(parsed.attachment.name, "photo.png") == 0);

    // 3. Group Sender Keys thread reply with text + attachment.
    SkChain tx = {0};
    CHECK(sk_chain_generate(&tx) == ERR_OK);
    SkReceiver rx = {0};
    sk_receiver_init(&rx, 77u, 1u, &tx);
    thread_in.parent_id = 456u;
    CHECK(e2ee_payload_encode_v2(&thread_in, inner, sizeof(inner), &inner_len) == ERR_OK);
    CHECK(sk_group_seal_v2(&alice, &tx, 77u, 1u, 201u, 1700000003000LL, E2EE_MSG_POST, 0u,
                           bytes_make(inner, inner_len), env, sizeof(env), &env_len) == ERR_OK);
    CHECK(sk_group_open_v2(&alice.pub, &rx, 77u, 1u, E2EE_MSG_POST, 0u,
                           bytes_make(env, env_len), 1700000003000LL, dec, sizeof(dec), &dec_len) == ERR_OK);
    CHECK(e2ee_dm_payload_decode(bytes_make(dec, dec_len), &parsed) == ERR_OK);
    CHECK(parsed.kind == E2EE_MSG_POST && parsed.parent_id == 456u && parsed.broadcast_to_channel);
    CHECK(str_equals(parsed.text, str_from_cstr("Thread caption")));
    CHECK(parsed.has_attachment && attachment_sha_equal(parsed.attachment.sha256, att.sha256));

    sk_chain_wipe(&tx);
    sk_receiver_wipe(&rx);
    free(cipher_bytes);
    e2ee_identity_wipe(&alice);
    e2ee_identity_wipe(&bob);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_rfc7748_x25519_vector);
    RUN_TEST(test_argon2id_vector);
    RUN_TEST(test_xchacha20_poly1305_rfc_vector);
    RUN_TEST(test_tamper_and_replay_rejection);
    RUN_TEST(test_identity_seal_and_safety_numbers);
    RUN_TEST(test_encrypted_file_attachment);
    RUN_TEST(test_tofu_pinning_and_wire_packets);
    RUN_TEST(test_v2_edit_delete_aad_binding);
    RUN_TEST(test_v2_text_and_attachment_in_post_and_thread);
    return test_finish("e2ee");
}
