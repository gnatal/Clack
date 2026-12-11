// Part 16: hub-to-hub envelopes: Ed25519 signatures by the pinned hub key,
// receiver binding, replay and clock checks, and strict body parsing.

#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "net/fed.h"
#include "test_util.h"

#define NOW_MS 1765000000000ll

static uint8_t g_a_pk[32], g_a_sk[64];  // Hub A.
static uint8_t g_b_pk[32], g_b_sk[64];  // Hub B.
static uint8_t g_c_pk[32], g_c_sk[64];  // Hub C: not pinned by anyone here.
static uint8_t g_wire[PROTO_MAX_FED_BYTES];
static size_t g_len;

static FedEnvelope base(FedType type, uint64_t seq) {
    FedEnvelope env = {0};
    env.type = type;
    memcpy(env.from_hub, g_a_pk, 32);
    memcpy(env.to_hub, g_b_pk, 32);
    env.seq = seq;
    env.sent_at_ms = NOW_MS;
    return env;
}

static ErrCode open_at_b(uint64_t last_seq, FedEnvelope *out) {
    return fed_envelope_open(bytes_make(g_wire, g_len), g_a_pk, g_b_pk, last_seq, NOW_MS, out);
}

static void test_every_type_roundtrips(void) {
    static const uint8_t ct[] = {9, 8, 7, 6, 5};
    FedEnvelope envs[5];
    envs[0] = base(FED_HELLO, 1);
    envs[0].body.hello.label = str_from_cstr("hub-a");
    envs[0].body.hello.channel_name = str_from_cstr("shared");
    envs[1] = base(FED_USER, 2);
    envs[1].body.user.global_id = 77;
    envs[1].body.user.name = str_from_cstr("alice");
    envs[1].body.user.has_e2ee_key = true;
    memset(&envs[1].body.user.e2ee_key, 0x5A, sizeof(envs[1].body.user.e2ee_key));
    envs[2] = base(FED_MEMBER, 3);
    envs[2].body.member.crypto_id = 5;
    envs[2].body.member.global_id = 77;
    envs[2].body.member.is_member = true;
    envs[3] = base(FED_MESSAGE, 4);
    envs[3].body.message.crypto_id = 5;
    envs[3].body.message.sender_global_id = 77;
    envs[3].body.message.relay_id = 1234;
    envs[3].body.message.ciphertext = bytes_make(ct, sizeof(ct));
    envs[4] = base(FED_SENDER_KEY, 5);
    envs[4].body.sender_key.crypto_id = 5;
    envs[4].body.sender_key.sender_global_id = 77;
    envs[4].body.sender_key.recipient_global_id = 88;
    envs[4].body.sender_key.epoch = 3;
    envs[4].body.sender_key.ciphertext = bytes_make(ct, sizeof(ct));
    for (size_t i = 0; i < 5u; i++) {
        CHECK(fed_envelope_seal(&envs[i], g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);
        FedEnvelope got;
        CHECK(open_at_b(envs[i].seq - 1u, &got) == ERR_OK);
        CHECK(got.type == envs[i].type && got.seq == envs[i].seq && got.sent_at_ms == NOW_MS);
    }
    FedEnvelope got;
    CHECK(open_at_b(4, &got) == ERR_OK && got.body.sender_key.recipient_global_id == 88 &&
          got.body.sender_key.epoch == 3 && got.body.sender_key.ciphertext.len == sizeof(ct) &&
          memcmp(got.body.sender_key.ciphertext.ptr, ct, sizeof(ct)) == 0);
    CHECK(fed_envelope_seal(&envs[1], g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);
    CHECK(open_at_b(0, &got) == ERR_OK && got.body.user.global_id == 77 &&
          str_equals(got.body.user.name, str_from_cstr("alice")) && got.body.user.has_e2ee_key);
}

static void test_signature_and_binding(void) {
    FedEnvelope env = base(FED_MEMBER, 10);
    env.body.member.crypto_id = 5;
    env.body.member.global_id = 6;
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);
    FedEnvelope got;
    CHECK(open_at_b(9, &got) == ERR_OK);
    // Every single-bit flip anywhere is refused.
    for (size_t i = 0; i < g_len; i++) {
        g_wire[i] ^= 0x01u;
        CHECK(open_at_b(9, &got) != ERR_OK);
        g_wire[i] ^= 0x01u;
    }
    // Hub C signs as itself but claims to be A: A's pinned key does not match.
    FedEnvelope forged = env;
    CHECK(fed_envelope_seal(&forged, g_c_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);
    CHECK(open_at_b(9, &got) == ERR_CRYPTO);
    // Envelopes from C (honestly labelled) are refused where A is pinned.
    memcpy(forged.from_hub, g_c_pk, 32);
    CHECK(fed_envelope_seal(&forged, g_c_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);
    CHECK(open_at_b(9, &got) == ERR_CRYPTO);
    // A's envelope for B cannot be replayed at C, nor reflected back to A.
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);
    CHECK(fed_envelope_open(bytes_make(g_wire, g_len), g_a_pk, g_c_pk, 0, NOW_MS, &got) == ERR_CRYPTO);
    CHECK(fed_envelope_open(bytes_make(g_wire, g_len), g_a_pk, g_a_pk, 0, NOW_MS, &got) == ERR_CRYPTO);
}

static void test_replay_and_clock(void) {
    FedEnvelope env = base(FED_MEMBER, 20);
    env.body.member.crypto_id = 5;
    env.body.member.global_id = 6;
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_OK);
    FedEnvelope got;
    CHECK(open_at_b(19, &got) == ERR_OK);
    CHECK(open_at_b(20, &got) == ERR_INTEGRITY);  // Replayed.
    CHECK(open_at_b(25, &got) == ERR_INTEGRITY);
    CHECK(fed_envelope_open(bytes_make(g_wire, g_len), g_a_pk, g_b_pk, 0, NOW_MS + FED_MAX_SKEW_MS + 1, &got) ==
          ERR_INTEGRITY);
    CHECK(fed_envelope_open(bytes_make(g_wire, g_len), g_a_pk, g_b_pk, 0, NOW_MS - FED_MAX_SKEW_MS - 1, &got) ==
          ERR_INTEGRITY);
    CHECK(fed_envelope_open(bytes_make(g_wire, g_len), g_a_pk, g_b_pk, 0, NOW_MS + FED_MAX_SKEW_MS, &got) == ERR_OK);
}

static void test_seal_refuses_bad_bodies(void) {
    FedEnvelope env = base(FED_HELLO, 1);
    env.body.hello.label = str_from_cstr("Hub_A");  // Uppercase and '_' are not labels.
    env.body.hello.channel_name = str_from_cstr("shared");
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_INVALID_ARG);
    env = base(FED_USER, 1);
    env.body.user.global_id = 1;
    env.body.user.name = str_from_cstr("bob@elsewhere");  // Remote names never travel.
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_INVALID_ARG);
    env = base(FED_MESSAGE, 0);  // Seq 0 is never valid.
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_INVALID_ARG);
    env = base(FED_SENDER_KEY, 1);
    env.body.sender_key.crypto_id = 1;
    env.body.sender_key.sender_global_id = 1;
    env.body.sender_key.recipient_global_id = 1;
    env.body.sender_key.epoch = 1;
    static uint8_t big[PROTO_MAX_SENDER_KEY_BYTES + 1];
    env.body.sender_key.ciphertext = bytes_make(big, sizeof(big));
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, sizeof(g_wire), &g_len) == ERR_INVALID_ARG);
    env.body.sender_key.ciphertext = bytes_make(big, 10);
    CHECK(fed_envelope_seal(&env, g_a_sk, g_wire, 40, &g_len) == ERR_BUFFER_TOO_SMALL);
}

static void test_garbage_never_opens(void) {
    FedEnvelope got;
    srand(16);
    uint32_t accepted = 0;
    for (int i = 0; i < 20000; i++) {
        size_t len = (size_t)(rand() % 300);
        for (size_t k = 0; k < len; k++) {
            g_wire[k] = (uint8_t)rand();
        }
        if (len > 0) {
            g_wire[0] = FED_VERSION;
        }
        if (fed_envelope_open(bytes_make(g_wire, len), g_a_pk, g_b_pk, 0, NOW_MS, &got) == ERR_OK) {
            accepted++;
        }
    }
    CHECK(accepted == 0);
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    auth_identity_generate(g_a_pk, g_a_sk);
    auth_identity_generate(g_b_pk, g_b_sk);
    auth_identity_generate(g_c_pk, g_c_sk);
    RUN_TEST(test_every_type_roundtrips);
    RUN_TEST(test_signature_and_binding);
    RUN_TEST(test_replay_and_clock);
    RUN_TEST(test_seal_refuses_bad_bodies);
    RUN_TEST(test_garbage_never_opens);
    return test_finish("federation_sig");
}
