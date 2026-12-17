// Part 22: the updater must refuse a tampered, re-signed, downgraded,
// replayed or oversized manifest before anything touches disk.
#include <stdio.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/update_manifest.h"
#include "test_util.h"

#define DIGEST_HEX "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"

static const char BODY[] =
    "clack-update 1\n"
    "channel stable\n"
    "version 0.3.0\n"
    "sequence 7\n"
    "released 1765929600\n"
    "expires 1768521600\n"
    "artifact macos-arm64 dmg 4 " DIGEST_HEX " https://updates.example/Clack-0.3.0.dmg\n"
    "artifact linux-x86_64 appimage 4 " DIGEST_HEX " https://updates.example/Clack-0.3.0.AppImage\n"
    "artifact linux-x86_64 deb 4 " DIGEST_HEX " https://updates.example/clack_0.3.0_amd64.deb\n"
    "notes Signed installers.\n";

typedef struct {
    uint8_t pk[UPDATE_PUBLIC_KEY_BYTES];
    uint8_t sk[UPDATE_SECRET_KEY_BYTES];
} Pair;

static Pair make_pair(uint8_t seed_byte) {
    uint8_t seed[32];
    memset(seed, seed_byte, sizeof(seed));
    Pair pair = {0};
    CHECK(update_keypair(seed, pair.pk, pair.sk) == ERR_OK);
    return pair;
}

static size_t sign_body(const char *body, const Pair *pair, char *out, size_t cap) {
    size_t len = 0;
    CHECK(update_manifest_sign(str_from_cstr(body), pair->sk, out, cap, &len) == ERR_OK);
    return len;
}

static ErrCode verify(const char *raw, size_t len, const Pair *pinned, UpdateManifest *out) {
    UpdateKey key = {0};
    memcpy(key.public_key, pinned->pk, sizeof(key.public_key));
    return update_manifest_verify(bytes_make((const uint8_t *)raw, len), &key, 1, out);
}

static UpdatePolicy stable_policy(void) {
    static const char *const KINDS[] = {"appimage", "deb"};
    UpdatePolicy policy = {
        .channel = "stable",
        .current = {0, 2, 0},
        .min_sequence = 6,
        .now_unix = 1766000000,
        .platform = "linux-x86_64",
        .kinds = KINDS,
        .kind_count = 2,
    };
    return policy;
}

static void test_valid_manifest(void) {
    Pair release = make_pair(1);
    char raw[UPDATE_MAX_MANIFEST_BYTES];
    size_t len = sign_body(BODY, &release, raw, sizeof(raw));
    UpdateManifest m = {0};
    CHECK(verify(raw, len, &release, &m) == ERR_OK);
    CHECK(strcmp(m.channel, "stable") == 0);
    CHECK(m.version.major == 0 && m.version.minor == 3 && m.version.patch == 0);
    CHECK(m.sequence == 7);
    CHECK(m.artifact_count == 3);
    CHECK(strcmp(m.notes, "Signed installers.") == 0);

    UpdatePolicy policy = stable_policy();
    const UpdateArtifact *artifact = NULL;
    CHECK(update_manifest_evaluate(&m, &policy, &artifact) == UPDATE_VERDICT_AVAILABLE);
    CHECK(artifact != NULL && strcmp(artifact->kind, "appimage") == 0);
    CHECK(artifact->size == 4);
}

static void test_tampered_bytes_fail(void) {
    Pair release = make_pair(1);
    char raw[UPDATE_MAX_MANIFEST_BYTES];
    size_t len = sign_body(BODY, &release, raw, sizeof(raw));
    UpdateManifest m = {0};
    // Flip every byte of the body in turn: each one must break the signature.
    size_t body_len = strlen(BODY);
    for (size_t i = 0; i < body_len; i++) {
        raw[i] = (char)(raw[i] ^ 0x01);
        CHECK(verify(raw, len, &release, &m) != ERR_OK);
        raw[i] = (char)(raw[i] ^ 0x01);
    }
    // Redirecting the download to another host is a body change too.
    char evil[sizeof(BODY) + 8];
    snprintf(evil, sizeof(evil), "%s", BODY);
    char *host = strstr(evil, "updates.example/Clack-0.3.0.AppImage");
    CHECK(host != NULL);
    memcpy(host, "updates.evilxx", 14);
    memcpy(raw, evil, body_len);
    CHECK(verify(raw, len, &release, &m) == ERR_CRYPTO);
    CHECK(m.artifact_count == 0);  // Untouched on failure.
}

static void test_wrong_key_fails(void) {
    Pair release = make_pair(1);
    Pair attacker = make_pair(2);
    char raw[UPDATE_MAX_MANIFEST_BYTES];
    size_t len = sign_body(BODY, &attacker, raw, sizeof(raw));
    UpdateManifest m = {0};
    CHECK(verify(raw, len, &release, &m) == ERR_CRYPTO);
    // Claiming the pinned key's id with the attacker's signature fails too.
    char good[UPDATE_MAX_MANIFEST_BYTES];
    (void)sign_body(BODY, &release, good, sizeof(good));
    size_t id_at = strlen(BODY) + 4u;
    memcpy(&raw[id_at], &good[id_at], UPDATE_KEY_ID_BYTES * 2u);
    CHECK(verify(raw, len, &release, &m) == ERR_CRYPTO);
    // No pinned keys at all: nothing is trusted.
    CHECK(update_manifest_verify(bytes_make((const uint8_t *)good, len), NULL, 0, &m) == ERR_CRYPTO);
}

static void test_downgrade_and_rollback_refused(void) {
    Pair release = make_pair(1);
    char raw[UPDATE_MAX_MANIFEST_BYTES];
    size_t len = sign_body(BODY, &release, raw, sizeof(raw));
    UpdateManifest m = {0};
    CHECK(verify(raw, len, &release, &m) == ERR_OK);
    const UpdateArtifact *artifact = NULL;

    UpdatePolicy policy = stable_policy();
    policy.current = (UpdateVersion){0, 3, 0};
    CHECK(update_manifest_evaluate(&m, &policy, &artifact) == UPDATE_VERDICT_UP_TO_DATE);
    policy.current = (UpdateVersion){1, 0, 0};
    CHECK(update_manifest_evaluate(&m, &policy, &artifact) == UPDATE_VERDICT_UP_TO_DATE);
    CHECK(artifact == NULL);

    // A genuine but old manifest replayed after sequence 8 was seen.
    policy = stable_policy();
    policy.min_sequence = 8;
    CHECK(update_manifest_evaluate(&m, &policy, &artifact) == UPDATE_VERDICT_ROLLBACK);

    // Freeze: the same manifest served after it expired.
    policy = stable_policy();
    policy.now_unix = 1768521600;
    CHECK(update_manifest_evaluate(&m, &policy, &artifact) == UPDATE_VERDICT_EXPIRED);

    policy = stable_policy();
    policy.channel = "beta";
    CHECK(update_manifest_evaluate(&m, &policy, &artifact) == UPDATE_VERDICT_WRONG_CHANNEL);

    policy = stable_policy();
    policy.platform = "windows-x86_64";
    CHECK(update_manifest_evaluate(&m, &policy, &artifact) == UPDATE_VERDICT_NO_ARTIFACT);
}

static void expect_body_refused(const char *body) {
    Pair release = make_pair(1);
    char raw[UPDATE_MAX_MANIFEST_BYTES];
    size_t len = sign_body(body, &release, raw, sizeof(raw));
    UpdateManifest m = {0};
    // Authentic, yet still parsed strictly.
    CHECK(verify(raw, len, &release, &m) == ERR_MALFORMED_PACKET);
}

static void test_malformed_bodies_refused(void) {
    const char *head = "clack-update 1\nchannel stable\nversion 0.3.0\nsequence 7\n"
                       "released 1765929600\nexpires 1768521600\n";
    char body[2048];
    snprintf(body, sizeof(body), "%sartifact macos-arm64 dmg 4 %s http://plain.example/x.dmg\n", head, DIGEST_HEX);
    expect_body_refused(body);  // Not https.
    snprintf(body, sizeof(body), "%sartifact macos-arm64 dmg 99999999999 %s https://h/x\n", head, DIGEST_HEX);
    expect_body_refused(body);  // Over the artifact cap.
    snprintf(body, sizeof(body), "%sartifact ../../etc dmg 4 %s https://h/x\n", head, DIGEST_HEX);
    expect_body_refused(body);  // Platform is a strict name.
    snprintf(body, sizeof(body), "%sartifact macos-arm64 dmg 4 %.63s https://h/x\n", head, DIGEST_HEX);
    expect_body_refused(body);  // Short digest.
    snprintf(body, sizeof(body), "%sartifact macos-arm64 dmg 4 %s https://h/x\nrun rm -rf /\n", head, DIGEST_HEX);
    expect_body_refused(body);  // Unknown key.
    snprintf(body, sizeof(body), "%sversion 9.9.9\nartifact macos-arm64 dmg 4 %s https://h/x\n", head, DIGEST_HEX);
    expect_body_refused(body);  // Duplicate key.
    snprintf(body, sizeof(body), "clack-update 2\nchannel stable\nversion 0.3.0\n");
    expect_body_refused(body);  // Unknown format.
    snprintf(body, sizeof(body), "%s", head);
    expect_body_refused(body);  // No artifacts.
    snprintf(body, sizeof(body), "%sartifact macos-arm64 dmg 4 %s https://h/x\r\n", head, DIGEST_HEX);
    expect_body_refused(body);  // CR is a control byte.
}

static void test_size_cap_and_framing(void) {
    Pair release = make_pair(1);
    UpdateManifest m = {0};
    static char big[UPDATE_MAX_MANIFEST_BYTES + 2u];
    memset(big, 'a', sizeof(big));
    big[sizeof(big) - 1u] = '\n';
    CHECK(verify(big, sizeof(big), &release, &m) == ERR_TOO_LARGE);
    CHECK(verify("", 0, &release, &m) == ERR_MALFORMED_PACKET);
    CHECK(verify("sig 00 00\n", 10, &release, &m) == ERR_MALFORMED_PACKET);
    char raw[UPDATE_MAX_MANIFEST_BYTES];
    size_t len = sign_body(BODY, &release, raw, sizeof(raw));
    CHECK(verify(raw, len - 1u, &release, &m) == ERR_MALFORMED_PACKET);  // No final LF.
    // Text after the signature line is never accepted.
    char extra[UPDATE_MAX_MANIFEST_BYTES];
    memcpy(extra, raw, len);
    memcpy(&extra[len], "x\n", 2);
    CHECK(verify(extra, len + 2u, &release, &m) != ERR_OK);
}

static void test_version_and_hex(void) {
    UpdateVersion v = {0};
    CHECK(update_version_parse(str_from_cstr("1.20.3"), &v) && v.minor == 20);
    CHECK(!update_version_parse(str_from_cstr("1.2"), &v));
    CHECK(!update_version_parse(str_from_cstr("1.2.3.4"), &v));
    CHECK(!update_version_parse(str_from_cstr("01.2.3"), &v));
    CHECK(!update_version_parse(str_from_cstr("1.-2.3"), &v));
    CHECK(!update_version_parse(str_from_cstr("1..3"), &v));
    CHECK(!update_version_parse(str_from_cstr("70000.0.0"), &v));
    CHECK(update_version_compare((UpdateVersion){1, 2, 3}, (UpdateVersion){1, 10, 0}) < 0);
    uint8_t bytes[2] = {0};
    CHECK(update_hex_decode(str_from_cstr("0aff"), bytes, 2) && bytes[0] == 0x0a && bytes[1] == 0xff);
    CHECK(!update_hex_decode(str_from_cstr("0AFF"), bytes, 2));
    CHECK(!update_hex_decode(str_from_cstr("0af"), bytes, 2));
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_valid_manifest);
    RUN_TEST(test_tampered_bytes_fail);
    RUN_TEST(test_wrong_key_fails);
    RUN_TEST(test_downgrade_and_rollback_refused);
    RUN_TEST(test_malformed_bodies_refused);
    RUN_TEST(test_size_cap_and_framing);
    RUN_TEST(test_version_and_hex);
    return test_finish("update_manifest");
}
