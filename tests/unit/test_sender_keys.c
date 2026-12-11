#include <stdio.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/e2ee.h"
#include "crypto/sender_keys.h"
#include "test_util.h"

// Part 10: Sender Keys ratchet, distribution, forward secrecy, revocation and
// the out-of-order window.

#define CHANNEL 42u
#define ALICE   1u
#define BOB     2u
#define CAROL   3u
#define NOW     1000000000ll

typedef struct {
    uint8_t bytes[SK_MAX_ENVELOPE_BYTES];
    size_t len;
} Envelope;

static E2eeIdentity g_alice;
static E2eeIdentity g_bob;
static E2eeIdentity g_carol;

static Envelope seal_text(SkChain *chain, const char *text, uint64_t msg_id) {
    Envelope env = {0};
    ErrCode err = sk_group_seal(&g_alice, chain, CHANNEL, ALICE, msg_id, NOW, bytes_make((const uint8_t *)text, strlen(text)),
                                env.bytes, sizeof(env.bytes), &env.len);
    CHECK(err == ERR_OK);
    return env;
}

// Opens as Bob would; returns whether it decrypted to `expect`.
static bool open_as(SkReceiver *rx, const Envelope *env, const char *expect, int64_t now) {
    uint8_t plain[256];
    size_t len = 0;
    ErrCode err = sk_group_open(&g_alice.pub, rx, CHANNEL, ALICE, bytes_make(env->bytes, env->len), now, plain,
                                sizeof(plain), &len);
    return err == ERR_OK && len == strlen(expect) && memcmp(plain, expect, len) == 0;
}

static ErrCode open_err(SkReceiver *rx, const Envelope *env, int64_t now) {
    uint8_t plain[256];
    size_t len = 0;
    return sk_group_open(&g_alice.pub, rx, CHANNEL, ALICE, bytes_make(env->bytes, env->len), now, plain,
                         sizeof(plain), &len);
}

// Alice's chain handed to Bob through the real distribution message.
static void distribute(const SkChain *chain, const E2eeIdentity *to, uint64_t to_id, SkReceiver *out_rx) {
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t sealed_len = 0;
    CHECK(sk_dist_seal(&g_alice, ALICE, &to->pub, to_id, CHANNEL, chain, sealed, sizeof(sealed), &sealed_len) ==
          ERR_OK);
    CHECK(sealed_len == SK_DIST_SEALED_BYTES);
    SkChain received = {0};
    CHECK(sk_dist_open(to, to_id, &g_alice.pub, ALICE, CHANNEL, chain->epoch, bytes_make(sealed, sealed_len),
                       &received) == ERR_OK);
    CHECK(received.epoch == chain->epoch && received.iteration == chain->iteration);
    sk_receiver_init(out_rx, CHANNEL, ALICE, &received);
    sk_chain_wipe(&received);
}

static void test_in_order_round_trip(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK && chain.epoch != 0 && chain.iteration == 0);
    SkReceiver bob;
    distribute(&chain, &g_bob, BOB, &bob);
    for (int i = 0; i < 20; i++) {
        char text[32];
        snprintf(text, sizeof(text), "message %d", i);
        Envelope env = seal_text(&chain, text, (uint64_t)i + 1u);
        CHECK(open_as(&bob, &env, text, NOW));
    }
    CHECK(chain.iteration == 20 && bob.chain.iteration == 20);
    CHECK(sk_receiver_skipped_count(&bob) == 0);
    sk_receiver_wipe(&bob);
    sk_chain_wipe(&chain);
}

// Ratcheting is one-way: a chain key captured at iteration N derives nothing
// for iterations before N, and the sender's own state no longer holds them.
static void test_forward_secrecy(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    SkReceiver bob;
    distribute(&chain, &g_bob, BOB, &bob);
    Envelope early = seal_text(&chain, "before the leak", 1);
    Envelope later_a = seal_text(&chain, "after the leak", 2);
    (void)later_a;
    // An attacker steals the receiver state after message 1 was read.
    CHECK(open_as(&bob, &early, "before the leak", NOW));
    SkReceiver stolen = bob;
    CHECK(open_err(&stolen, &early, NOW) != ERR_OK);  // Its key is gone for good.
    // Wipes really wipe.
    sk_chain_wipe(&chain);
    uint8_t zero[SK_CHAIN_KEY_BYTES] = {0};
    CHECK(memcmp(chain.chain_key, zero, sizeof(zero)) == 0 && chain.epoch == 0);
    sk_receiver_wipe(&bob);
    CHECK(memcmp(bob.chain.chain_key, zero, sizeof(zero)) == 0);
    sk_receiver_wipe(&stolen);
}

// The acceptance test: after Carol is removed, Alice rotates; everything
// Carol holds (the old chain at any iteration) decrypts nothing new.
static void test_removed_member_cannot_decrypt(void) {
    SkChain old_chain;
    CHECK(sk_chain_generate(&old_chain) == ERR_OK);
    SkReceiver bob_old;
    SkReceiver carol_old;
    distribute(&old_chain, &g_bob, BOB, &bob_old);
    distribute(&old_chain, &g_carol, CAROL, &carol_old);
    Envelope shared = seal_text(&old_chain, "everyone can read this", 1);
    CHECK(open_as(&carol_old, &shared, "everyone can read this", NOW));
    CHECK(open_as(&bob_old, &shared, "everyone can read this", NOW));

    // Carol is kicked: Alice wipes the old chain and starts a new epoch,
    // sent to Bob only.
    sk_chain_wipe(&old_chain);
    SkChain new_chain;
    CHECK(sk_chain_generate(&new_chain) == ERR_OK);
    SkReceiver bob_new;
    distribute(&new_chain, &g_bob, BOB, &bob_new);
    Envelope secret = seal_text(&new_chain, "carol must not see this", 2);
    CHECK(open_as(&bob_new, &secret, "carol must not see this", NOW));

    // Carol's old chain, and a copy of it rewound to any point, fail.
    CHECK(open_err(&carol_old, &secret, NOW) != ERR_OK);
    SkReceiver carol_forced = carol_old;
    carol_forced.chain.epoch = new_chain.epoch;  // Even if she relabels it.
    CHECK(open_err(&carol_forced, &secret, NOW) != ERR_OK);
    // Nor can she obtain the new epoch: a distribution sealed to Bob does
    // not open for her.
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t sealed_len = 0;
    CHECK(sk_dist_seal(&g_alice, ALICE, &g_bob.pub, BOB, CHANNEL, &new_chain, sealed, sizeof(sealed), &sealed_len) ==
          ERR_OK);
    SkChain stolen = {0};
    CHECK(sk_dist_open(&g_carol, CAROL, &g_alice.pub, ALICE, CHANNEL, new_chain.epoch, bytes_make(sealed, sealed_len),
                       &stolen) != ERR_OK);
    sk_receiver_wipe(&bob_old);
    sk_receiver_wipe(&carol_old);
    sk_receiver_wipe(&carol_forced);
    sk_receiver_wipe(&bob_new);
    sk_chain_wipe(&new_chain);
}

static void test_out_of_order_window(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    SkReceiver bob;
    distribute(&chain, &g_bob, BOB, &bob);
    Envelope envs[5];
    for (int i = 0; i < 5; i++) {
        envs[i] = seal_text(&chain, "m", (uint64_t)i + 1u);
    }
    CHECK(open_as(&bob, &envs[4], "m", NOW));  // Skips 0..3: four keys cached.
    CHECK(sk_receiver_skipped_count(&bob) == 4);
    CHECK(open_as(&bob, &envs[1], "m", NOW));
    CHECK(open_as(&bob, &envs[0], "m", NOW));
    CHECK(sk_receiver_skipped_count(&bob) == 2);
    // Each key is single use: a replay fails.
    CHECK(open_err(&bob, &envs[1], NOW) != ERR_OK);
    CHECK(open_err(&bob, &envs[4], NOW) != ERR_OK);
    // Skipped keys expire.
    sk_receiver_expire(&bob, NOW + SK_SKIPPED_TTL_MS + 1);
    CHECK(sk_receiver_skipped_count(&bob) == 0);
    CHECK(open_err(&bob, &envs[2], NOW + SK_SKIPPED_TTL_MS + 1) != ERR_OK);
    sk_receiver_wipe(&bob);
    sk_chain_wipe(&chain);
}

// Only the newest SK_SKIPPED_WINDOW skipped keys are kept.
static void test_window_is_bounded(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    SkReceiver bob;
    distribute(&chain, &g_bob, BOB, &bob);
    Envelope first = seal_text(&chain, "oldest", 1);
    for (uint32_t i = 0; i < SK_SKIPPED_WINDOW + 10u; i++) {
        Envelope skipped = seal_text(&chain, "x", 100u + i);
        (void)skipped;
    }
    Envelope last = seal_text(&chain, "newest", 999);
    CHECK(open_as(&bob, &last, "newest", NOW));
    CHECK(sk_receiver_skipped_count(&bob) == SK_SKIPPED_WINDOW);
    CHECK(open_err(&bob, &first, NOW) != ERR_OK);  // Evicted.
    sk_receiver_wipe(&bob);
    sk_chain_wipe(&chain);
}

// A hostile iteration far ahead cannot make the receiver grind or move.
static void test_max_forward_skip(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    SkReceiver bob;
    distribute(&chain, &g_bob, BOB, &bob);
    SkChain ahead = chain;
    for (uint32_t i = 0; i < SK_MAX_FORWARD_SKIP + 5u; i++) {
        uint8_t key[E2EE_KEY_BYTES];
        uint32_t iteration = 0;
        CHECK(sk_chain_next_key(&ahead, key, &iteration) == ERR_OK);
    }
    Envelope too_far = seal_text(&ahead, "too far", 1);
    CHECK(open_err(&bob, &too_far, NOW) != ERR_OK);
    CHECK(bob.chain.iteration == 0 && sk_receiver_skipped_count(&bob) == 0);
    sk_receiver_wipe(&bob);
    sk_chain_wipe(&chain);
    sk_chain_wipe(&ahead);
}

// Tampering anywhere (or a forged signer) fails and leaves the chain as it was.
static void test_tamper_and_forgery(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    SkReceiver bob;
    distribute(&chain, &g_bob, BOB, &bob);
    Envelope env = seal_text(&chain, "authentic", 1);
    for (size_t at = 0; at < env.len; at += 7u) {
        Envelope bad = env;
        bad.bytes[at] ^= 0x01u;
        CHECK(open_err(&bob, &bad, NOW) != ERR_OK);
    }
    CHECK(bob.chain.iteration == 0 && sk_receiver_skipped_count(&bob) == 0);
    // Wrong channel or sender in the AAD.
    uint8_t plain[64];
    size_t len = 0;
    CHECK(sk_group_open(&g_alice.pub, &bob, CHANNEL + 1u, ALICE, bytes_make(env.bytes, env.len), NOW, plain,
                        sizeof(plain), &len) != ERR_OK);
    // Carol holds the chain (a member) but cannot sign as Alice.
    SkChain carol_copy = chain;
    carol_copy.iteration = 1;  // Seal with the next key under Carol's identity.
    Envelope forged = {0};
    CHECK(sk_group_seal(&g_carol, &carol_copy, CHANNEL, ALICE, 2, NOW, bytes_make((const uint8_t *)"fake", 4),
                        forged.bytes, sizeof(forged.bytes), &forged.len) == ERR_OK);
    CHECK(open_err(&bob, &forged, NOW) != ERR_OK);
    CHECK(open_as(&bob, &env, "authentic", NOW));  // The real one still opens.
    sk_receiver_wipe(&bob);
    sk_chain_wipe(&chain);
    sk_chain_wipe(&carol_copy);
}

// The routing epoch the hub sees must match the sealed one.
static void test_distribution_epoch_binding(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t sealed_len = 0;
    CHECK(sk_dist_seal(&g_alice, ALICE, &g_bob.pub, BOB, CHANNEL, &chain, sealed, sizeof(sealed), &sealed_len) == ERR_OK);
    SkChain out = {0};
    CHECK(sk_dist_open(&g_bob, BOB, &g_alice.pub, ALICE, CHANNEL, chain.epoch + 1u, bytes_make(sealed, sealed_len),
                       &out) != ERR_OK);
    CHECK(sk_dist_open(&g_bob, BOB, &g_alice.pub, ALICE, CHANNEL + 1u, chain.epoch, bytes_make(sealed, sealed_len),
                       &out) != ERR_OK);
    CHECK(sk_dist_open(&g_bob, BOB, &g_carol.pub, CAROL, CHANNEL, chain.epoch, bytes_make(sealed, sealed_len), &out) !=
          ERR_OK);
    sealed[sealed_len - 1u] ^= 1u;
    CHECK(sk_dist_open(&g_bob, BOB, &g_alice.pub, ALICE, CHANNEL, chain.epoch, bytes_make(sealed, sealed_len), &out) !=
          ERR_OK);
    sk_chain_wipe(&chain);
}

// Part 15: an epoch sealed to our own identity opens on our other devices
// (same identity) and on no one else's.
static void test_distribution_to_self(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    uint8_t sealed[SK_DIST_SEALED_BYTES];
    size_t sealed_len = 0;
    CHECK(sk_dist_seal(&g_alice, ALICE, &g_alice.pub, ALICE, CHANNEL, &chain, sealed, sizeof(sealed), &sealed_len) ==
          ERR_OK);
    SkChain out = {0};
    CHECK(sk_dist_open(&g_alice, ALICE, &g_alice.pub, ALICE, CHANNEL, chain.epoch, bytes_make(sealed, sealed_len),
                       &out) == ERR_OK);
    CHECK(out.epoch == chain.epoch && out.iteration == chain.iteration);
    CHECK(memcmp(out.chain_key, chain.chain_key, SK_CHAIN_KEY_BYTES) == 0);
    CHECK(sk_dist_open(&g_bob, BOB, &g_alice.pub, ALICE, CHANNEL, chain.epoch, bytes_make(sealed, sealed_len),
                       &out) != ERR_OK);
    sk_chain_wipe(&out);
    sk_chain_wipe(&chain);
}

static void test_peek(void) {
    SkChain chain;
    CHECK(sk_chain_generate(&chain) == ERR_OK);
    seal_text(&chain, "a", 1);
    Envelope env = seal_text(&chain, "b", 2);
    uint32_t epoch = 0;
    uint32_t iteration = 0;
    CHECK(sk_group_peek(bytes_make(env.bytes, env.len), &epoch, &iteration) == ERR_OK);
    CHECK(epoch == chain.epoch && iteration == 1);
    CHECK(sk_group_peek(bytes_make(env.bytes, 10), &epoch, &iteration) != ERR_OK);
    env.bytes[0] = 0x01;  // A DM envelope version is never a group one.
    CHECK(sk_group_peek(bytes_make(env.bytes, env.len), &epoch, &iteration) != ERR_OK);
    sk_chain_wipe(&chain);
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    CHECK(e2ee_identity_generate(&g_alice) == ERR_OK);
    CHECK(e2ee_identity_generate(&g_bob) == ERR_OK);
    CHECK(e2ee_identity_generate(&g_carol) == ERR_OK);
    RUN_TEST(test_in_order_round_trip);
    RUN_TEST(test_forward_secrecy);
    RUN_TEST(test_removed_member_cannot_decrypt);
    RUN_TEST(test_out_of_order_window);
    RUN_TEST(test_window_is_bounded);
    RUN_TEST(test_max_forward_skip);
    RUN_TEST(test_tamper_and_forgery);
    RUN_TEST(test_distribution_epoch_binding);
    RUN_TEST(test_distribution_to_self);
    RUN_TEST(test_peek);
    e2ee_identity_wipe(&g_alice);
    e2ee_identity_wipe(&g_bob);
    e2ee_identity_wipe(&g_carol);
    return test_finish("test_sender_keys");
}
