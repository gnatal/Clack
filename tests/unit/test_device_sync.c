// Part 15 unit tests: multi-device E2EE key sync (crypto/device_link.h).
// SAS pairing between a new and a signed-in device, the commitment that
// stops a relay from choosing its key last, and recovery-key backups.

#include <string.h>

#include "core/str.h"
#include "crypto/crypto.h"
#include "crypto/device_link.h"
#include "crypto/e2ee.h"
#include "test_util.h"

static bool identity_equal(const E2eeIdentity *a, const E2eeIdentity *b) {
    return memcmp(a->pub.ed25519_pk, b->pub.ed25519_pk, sizeof(a->pub.ed25519_pk)) == 0 &&
           memcmp(a->ed25519_sk, b->ed25519_sk, sizeof(a->ed25519_sk)) == 0 &&
           memcmp(a->x25519_sk, b->x25519_sk, sizeof(a->x25519_sk)) == 0;
}

// The honest exchange: REQUEST -> OFFER -> REVEAL -> both show the SAS.
static void pair(uint64_t link_id, DeviceLink *fresh, DeviceLink *existing) {
    uint8_t commitment[DLINK_KEY_BYTES];
    uint8_t offer_pk[DLINK_KEY_BYTES];
    uint8_t reveal_pk[DLINK_KEY_BYTES];
    CHECK(dlink_request_begin(link_id, fresh, commitment) == ERR_OK);
    CHECK(dlink_offer_begin(link_id, commitment, existing, offer_pk) == ERR_OK);
    CHECK(dlink_on_offer(fresh, offer_pk, reveal_pk) == ERR_OK);
    CHECK(dlink_on_reveal(existing, reveal_pk) == ERR_OK);
}

static void test_pairing_transfers_identity(void) {
    E2eeIdentity identity = {0};
    CHECK(e2ee_identity_generate(&identity) == ERR_OK);
    DeviceLink fresh = {0};
    DeviceLink existing = {0};
    pair(42, &fresh, &existing);
    CHECK(fresh.has_session && existing.has_session);

    char sas_fresh[DLINK_SAS_CHARS];
    char sas_existing[DLINK_SAS_CHARS];
    dlink_sas_format(&fresh, sas_fresh);
    dlink_sas_format(&existing, sas_existing);
    CHECK(strcmp(sas_fresh, sas_existing) == 0);
    CHECK(strlen(sas_fresh) == 7u && sas_fresh[3] == ' ');

    uint8_t payload[DLINK_PAYLOAD_BYTES];
    CHECK(dlink_seal_identity(&existing, &identity, payload) == ERR_OK);
    E2eeIdentity received = {0};
    CHECK(dlink_open_identity(&fresh, bytes_make(payload, sizeof(payload)), &received) == ERR_OK);
    CHECK(identity_equal(&identity, &received));

    // A flipped bit, or a cut payload, is refused.
    payload[DLINK_PAYLOAD_BYTES / 2u] ^= 0x01u;
    E2eeIdentity tampered = {0};
    CHECK(dlink_open_identity(&fresh, bytes_make(payload, sizeof(payload)), &tampered) != ERR_OK);
    CHECK(dlink_open_identity(&fresh, bytes_make(payload, sizeof(payload) - 1u), &tampered) != ERR_OK);

    dlink_wipe(&fresh);
    CHECK(!fresh.has_session);
    dlink_wipe(&existing);
    crypto_wipe(&identity, sizeof(identity));
    crypto_wipe(&received, sizeof(received));
}

static void test_commitment_and_relay(void) {
    // A relay that answers with a key other than the committed one is caught.
    uint8_t commitment[DLINK_KEY_BYTES];
    uint8_t offer_pk[DLINK_KEY_BYTES];
    uint8_t reveal_pk[DLINK_KEY_BYTES];
    DeviceLink fresh = {0};
    DeviceLink existing = {0};
    DeviceLink relay = {0};
    uint8_t relay_commitment[DLINK_KEY_BYTES];
    CHECK(dlink_request_begin(7, &fresh, commitment) == ERR_OK);
    CHECK(dlink_offer_begin(7, commitment, &existing, offer_pk) == ERR_OK);
    CHECK(dlink_request_begin(7, &relay, relay_commitment) == ERR_OK);
    uint8_t relay_reveal[DLINK_KEY_BYTES];
    CHECK(dlink_on_offer(&relay, offer_pk, relay_reveal) == ERR_OK);
    CHECK(dlink_on_reveal(&existing, relay_reveal) == ERR_AUTH_FAILED);
    CHECK(!existing.has_session);

    // A relay that runs two honest-looking sessions (one per side) gets
    // two different codes, which the person sees do not match.
    DeviceLink fresh2 = {0};
    DeviceLink existing2 = {0};
    pair(8, &fresh2, &existing2);
    DeviceLink fresh3 = {0};
    DeviceLink existing3 = {0};
    pair(8, &fresh3, &existing3);
    CHECK(memcmp(fresh2.session_key, existing3.session_key, DLINK_KEY_BYTES) != 0);

    // A payload sealed in one session does not open in another.
    E2eeIdentity identity = {0};
    CHECK(e2ee_identity_generate(&identity) == ERR_OK);
    uint8_t payload[DLINK_PAYLOAD_BYTES];
    CHECK(dlink_seal_identity(&existing3, &identity, payload) == ERR_OK);
    E2eeIdentity out = {0};
    CHECK(dlink_open_identity(&fresh2, bytes_make(payload, sizeof(payload)), &out) != ERR_OK);
    CHECK(dlink_open_identity(&fresh3, bytes_make(payload, sizeof(payload)), &out) == ERR_OK);

    // Out-of-order and repeated steps are refused.
    CHECK(dlink_on_offer(&fresh3, offer_pk, reveal_pk) == ERR_INVALID_ARG);   // Already has a peer.
    CHECK(dlink_on_reveal(&fresh3, reveal_pk) == ERR_INVALID_ARG);            // Not the responder.
    CHECK(dlink_request_begin(0, &fresh, commitment) == ERR_INVALID_ARG);     // Link id 0 is reserved.
    DeviceLink unpaired = {0};
    CHECK(dlink_seal_identity(&unpaired, &identity, payload) != ERR_OK);      // No session yet.
    dlink_wipe(&fresh);
    dlink_wipe(&existing);
    dlink_wipe(&relay);
    dlink_wipe(&fresh2);
    dlink_wipe(&existing2);
    dlink_wipe(&fresh3);
    dlink_wipe(&existing3);
    crypto_wipe(&identity, sizeof(identity));
    crypto_wipe(&out, sizeof(out));
}

static void test_recovery_key_format(void) {
    char key[DLINK_RECOVERY_KEY_CHARS];
    char other[DLINK_RECOVERY_KEY_CHARS];
    dlink_recovery_key_generate(key);
    dlink_recovery_key_generate(other);
    CHECK(strlen(key) == DLINK_RECOVERY_KEY_CHARS - 1u);
    CHECK(strcmp(key, other) != 0);
    for (size_t i = 0; key[i] != '\0'; i++) {
        bool is_dash_slot = i % 5u == 4u;
        CHECK(is_dash_slot == (key[i] == '-'));
    }
    char canon[DLINK_RECOVERY_CANON_CHARS + 1];
    CHECK(dlink_recovery_key_normalize(str_from_cstr(key), canon));
    CHECK(strlen(canon) == DLINK_RECOVERY_CANON_CHARS);
    // Lower case and spaces are fine; missing or foreign characters are not.
    char typed[64];
    size_t n = 0;
    for (size_t i = 0; canon[i] != '\0'; i++) {
        char c = canon[i];
        typed[n++] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
        if (i % 8u == 7u) {
            typed[n++] = ' ';
        }
    }
    char again[DLINK_RECOVERY_CANON_CHARS + 1];
    CHECK(dlink_recovery_key_normalize(str_make(typed, n), again) && strcmp(again, canon) == 0);
    CHECK(!dlink_recovery_key_normalize(str_make(canon, DLINK_RECOVERY_CANON_CHARS - 1u), again));
    CHECK(!dlink_recovery_key_normalize(str_from_cstr("1111-1111-1111-1111-1111-1111-1111-1111"), again));
    CHECK(!dlink_recovery_key_normalize(str_from_cstr(""), again));
}

static void test_backup_round_trip(void) {
    E2eeIdentity identity = {0};
    CHECK(e2ee_identity_generate(&identity) == ERR_OK);
    char key[DLINK_RECOVERY_KEY_CHARS];
    dlink_recovery_key_generate(key);
    uint8_t blob[DLINK_BACKUP_BYTES];
    CHECK(dlink_backup_seal(&identity, str_from_cstr(key), E2EE_KDF_MIN, blob) == ERR_OK);

    E2eeIdentity restored = {0};
    CHECK(dlink_backup_open(bytes_make(blob, sizeof(blob)), str_from_cstr(key), &restored) == ERR_OK);
    CHECK(identity_equal(&identity, &restored));

    // Typed in lower case, it still opens.
    char lowered[DLINK_RECOVERY_KEY_CHARS];
    for (size_t i = 0; i < sizeof(lowered); i++) {
        char c = key[i];
        lowered[i] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
    }
    CHECK(dlink_backup_open(bytes_make(blob, sizeof(blob)), str_from_cstr(lowered), &restored) == ERR_OK);

    // The wrong key, a damaged blob, or a malformed key are refused.
    char wrong[DLINK_RECOVERY_KEY_CHARS];
    dlink_recovery_key_generate(wrong);
    CHECK(dlink_backup_open(bytes_make(blob, sizeof(blob)), str_from_cstr(wrong), &restored) == ERR_CRYPTO);
    blob[sizeof(blob) - 1u] ^= 0x80u;
    CHECK(dlink_backup_open(bytes_make(blob, sizeof(blob)), str_from_cstr(key), &restored) != ERR_OK);
    CHECK(dlink_backup_open(bytes_make(blob, sizeof(blob)), str_from_cstr("nope"), &restored) == ERR_INVALID_ARG);
    CHECK(dlink_backup_seal(&identity, str_from_cstr("nope"), E2EE_KDF_MIN, blob) == ERR_INVALID_ARG);
    crypto_wipe(&identity, sizeof(identity));
    crypto_wipe(&restored, sizeof(restored));
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_pairing_transfers_identity);
    RUN_TEST(test_commitment_and_relay);
    RUN_TEST(test_recovery_key_format);
    RUN_TEST(test_backup_round_trip);
    return test_finish("device_sync");
}
