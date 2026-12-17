// Part 22: updater policy, rollback state and verified download sink.
// Network-free: drives the same functions updater_check / _download use.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "net/updater.h"
#include "platform/plat_fs.h"
#include "test_util.h"

static char g_dir[512];

static void make_temp_dir(void) {
    const char *base = getenv("TMPDIR");
    uint8_t nonce[6];
    crypto_random_bytes(nonce, sizeof(nonce));
    char hex[13];
    update_hex_encode(nonce, sizeof(nonce), hex);
    snprintf(g_dir, sizeof(g_dir), "%s/clack-updater-%s", (base != NULL) ? base : "/tmp", hex);
    CHECK(plat_mkdir_private(g_dir) == 0);
}

static UpdaterConfig make_config(uint8_t pk[UPDATE_PUBLIC_KEY_BYTES]) {
    UpdaterConfig cfg = {0};
    updater_config_defaults(&cfg, g_dir, str_make("", 0));
    memcpy(cfg.keys[0].public_key, pk, UPDATE_PUBLIC_KEY_BYTES);
    cfg.key_count = 1;
    cfg.current = (UpdateVersion){0, 1, 0};
    return cfg;
}

static size_t make_manifest(const uint8_t sk[UPDATE_SECRET_KEY_BYTES], const char *version, uint64_t sequence,
                            const uint8_t digest[32], char *out, size_t cap) {
    char hex[65];
    update_hex_encode(digest, 32, hex);
    const char *const *kinds = NULL;
    size_t kind_count = updater_kinds(&kinds);
    const char *kind = (kind_count > 0) ? kinds[0] : "appimage";
    char body[2048];
    snprintf(body, sizeof(body),
             "clack-update 1\nchannel stable\nversion %s\nsequence %llu\nreleased 1765929600\n"
             "expires 4102444800\nartifact %s %s 11 %s https://updates.example/Clack.bin\n",
             version, (unsigned long long)sequence, updater_platform(), kind, hex);
    size_t len = 0;
    CHECK(update_manifest_sign(str_from_cstr(body), sk, out, cap, &len) == ERR_OK);
    return len;
}

static void test_parse_keys(void) {
    UpdateKey keys[2];
    size_t count = 9;
    char one[65];
    memset(one, 'a', 64);
    one[64] = '\0';
    CHECK(updater_parse_keys("", keys, 2, &count) && count == 0);
    CHECK(updater_parse_keys(one, keys, 2, &count) && count == 1 && keys[0].public_key[0] == 0xaa);
    char two[140];
    snprintf(two, sizeof(two), "%s,%s", one, one);
    CHECK(updater_parse_keys(two, keys, 2, &count) && count == 2);
    char three[210];
    snprintf(three, sizeof(three), "%s,%s,%s", one, one, one);
    CHECK(!updater_parse_keys(three, keys, 2, &count) && count == 0);
    CHECK(!updater_parse_keys("abcd", keys, 2, &count));
    CHECK(!updater_parse_keys(one + 1, keys, 2, &count));
}

static void test_state_roundtrip(void) {
    char path[600];
    snprintf(path, sizeof(path), "%s/state-test", g_dir);
    uint64_t seq = 99;
    CHECK(updater_state_load(path, &seq) == ERR_NOT_FOUND && seq == 0);
    CHECK(updater_state_save(path, 41) == ERR_OK);
    CHECK(updater_state_load(path, &seq) == ERR_OK && seq == 41);
    FILE *f = plat_fopen(path, "wb");
    CHECK(f != NULL);
    fputs("sequence -5\n", f);
    fclose(f);
    CHECK(updater_state_load(path, &seq) == ERR_MALFORMED_PACKET && seq == 0);
    (void)plat_unlink(path);
}

static void test_check_persists_sequence_and_refuses_rollback(void) {
    uint8_t pk[UPDATE_PUBLIC_KEY_BYTES];
    uint8_t sk[UPDATE_SECRET_KEY_BYTES];
    CHECK(update_keypair(NULL, pk, sk) == ERR_OK);
    UpdaterConfig cfg = make_config(pk);
    uint8_t digest[32] = {0};
    char raw[UPDATE_MAX_MANIFEST_BYTES];
    UpdaterCheck check;

    size_t len = make_manifest(sk, "0.2.0", 10, digest, raw, sizeof(raw));
    CHECK(updater_check_bytes(&cfg, bytes_make((const uint8_t *)raw, len), 1766000000, &check) == ERR_OK);
    CHECK(check.verdict == UPDATE_VERDICT_AVAILABLE || check.verdict == UPDATE_VERDICT_NO_ARTIFACT);
    uint64_t seq = 0;
    CHECK(updater_state_load(cfg.state_path, &seq) == ERR_OK && seq == 10);

    // An older, genuinely signed manifest replayed later is refused, and
    // does not lower the stored sequence.
    len = make_manifest(sk, "0.3.0", 9, digest, raw, sizeof(raw));
    CHECK(updater_check_bytes(&cfg, bytes_make((const uint8_t *)raw, len), 1766000000, &check) == ERR_OK);
    CHECK(check.verdict == UPDATE_VERDICT_ROLLBACK && !check.has_artifact);
    CHECK(updater_state_load(cfg.state_path, &seq) == ERR_OK && seq == 10);

    // A manifest from another key never reaches policy and writes nothing.
    uint8_t other_pk[UPDATE_PUBLIC_KEY_BYTES];
    uint8_t other_sk[UPDATE_SECRET_KEY_BYTES];
    CHECK(update_keypair(NULL, other_pk, other_sk) == ERR_OK);
    len = make_manifest(other_sk, "9.0.0", 99, digest, raw, sizeof(raw));
    CHECK(updater_check_bytes(&cfg, bytes_make((const uint8_t *)raw, len), 1766000000, &check) == ERR_CRYPTO);
    CHECK(updater_state_load(cfg.state_path, &seq) == ERR_OK && seq == 10);

    // A build with no pinned key fails closed before any network.
    UpdaterConfig keyless = cfg;
    keyless.key_count = 0;
    CHECK(updater_check(&keyless, 1766000000, &check) == ERR_UNAVAILABLE);
    (void)plat_unlink(cfg.state_path);
}

static UpdateArtifact make_artifact(const char *payload) {
    UpdateArtifact a = {0};
    snprintf(a.platform, sizeof(a.platform), "%s", updater_platform());
    snprintf(a.kind, sizeof(a.kind), "dmg");
    a.size = strlen(payload);
    crypto_sha256(bytes_make((const uint8_t *)payload, a.size), a.sha256);
    return a;
}

static void test_sink_verifies_size_and_digest(void) {
    char dir[600];
    snprintf(dir, sizeof(dir), "%s/updates", g_dir);
    UpdateArtifact a = make_artifact("hello world");
    char path[UPDATER_PATH_MAX];

    UpdaterSink *sink = NULL;
    CHECK(updater_sink_open(dir, &a, &sink) == ERR_OK);
    CHECK(updater_sink_write(sink, (const uint8_t *)"hello ", 6) == ERR_OK);
    CHECK(updater_sink_write(sink, (const uint8_t *)"world", 5) == ERR_OK);
    CHECK(updater_sink_finish(&sink, path, sizeof(path)) == ERR_OK && sink == NULL);
    char hex[65];
    update_hex_encode(a.sha256, 32, hex);
    CHECK(strstr(path, hex) != NULL);  // Named by digest, never the URL.
    CHECK(plat_path_exists(path));
    (void)plat_unlink(path);

    // Tampered bytes of the right size: deleted, not renamed.
    CHECK(updater_sink_open(dir, &a, &sink) == ERR_OK);
    CHECK(updater_sink_write(sink, (const uint8_t *)"hello WORLD", 11) == ERR_OK);
    CHECK(updater_sink_finish(&sink, path, sizeof(path)) == ERR_INTEGRITY && path[0] == '\0');

    // More bytes than signed: refused at the write.
    CHECK(updater_sink_open(dir, &a, &sink) == ERR_OK);
    CHECK(updater_sink_write(sink, (const uint8_t *)"hello world!", 12) == ERR_TOO_LARGE);
    updater_sink_abort(&sink);
    CHECK(sink == NULL);

    // Short download.
    CHECK(updater_sink_open(dir, &a, &sink) == ERR_OK);
    CHECK(updater_sink_write(sink, (const uint8_t *)"hello", 5) == ERR_OK);
    CHECK(updater_sink_finish(&sink, path, sizeof(path)) == ERR_INTEGRITY);

    // Nothing partial is left behind.
    CHECK(plat_rmdir(dir) == 0);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    make_temp_dir();
    RUN_TEST(test_parse_keys);
    RUN_TEST(test_state_roundtrip);
    RUN_TEST(test_check_persists_sequence_and_refuses_rollback);
    RUN_TEST(test_sink_verifies_size_and_digest);
    CHECK(plat_rmdir(g_dir) == 0);
    return test_finish("updater");
}
