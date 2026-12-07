// Accounts (Part 5): password hashing, signed session tokens, the hub's
// identity signature, and the profile validation rules every layer shares.

#include <string.h>

#include "core/profile.h"
#include "crypto/auth.h"
#include "crypto/crypto.h"
#include "test_util.h"

static void test_password_hash_and_verify(void) {
    char hash[AUTH_PASSWORD_HASH_CHARS];
    StrSlice password = str_from_cstr("correct horse battery staple");
    CHECK(auth_password_hash(password, AUTH_COST_MIN, hash) == ERR_OK);
    CHECK(strncmp(hash, "$argon2id$", 10) == 0);  // Argon2id, cost and salt in the string.
    CHECK(strstr(hash, "correct") == NULL);        // Never the password itself.
    CHECK(auth_password_verify(hash, password) == ERR_OK);
    CHECK(auth_password_verify(hash, str_from_cstr("correct horse battery stapler")) == ERR_AUTH_FAILED);
    CHECK(auth_password_verify(hash, str_from_cstr("")) == ERR_AUTH_FAILED);

    // A fresh salt every time: equal passwords never share a hash.
    char again[AUTH_PASSWORD_HASH_CHARS];
    CHECK(auth_password_hash(password, AUTH_COST_MIN, again) == ERR_OK);
    CHECK(strcmp(hash, again) != 0);
    CHECK(auth_password_verify(again, password) == ERR_OK);

    // A damaged hash string fails closed.
    hash[strlen(hash) - 2] ^= 0x01;
    CHECK(auth_password_verify(hash, password) == ERR_AUTH_FAILED);
    CHECK(auth_password_verify("not a hash", password) == ERR_AUTH_FAILED);
}

static void test_password_rules(void) {
    CHECK(password_is_valid(str_from_cstr("12345678")));
    CHECK(!password_is_valid(str_from_cstr("1234567")));  // Too short.
    CHECK(password_is_valid(str_from_cstr("p\xC3\xA4ssw\xC3\xB6rd")));
    CHECK(!password_is_valid(str_from_cstr("bad\xC3utf8!")));
    CHECK(!password_is_valid(str_from_cstr("tab\there!")));
    char long_pw[PASSWORD_MAX_BYTES + 2];
    memset(long_pw, 'x', sizeof(long_pw) - 1);
    long_pw[sizeof(long_pw) - 1] = '\0';
    CHECK(!password_is_valid(str_from_cstr(long_pw)));
    long_pw[PASSWORD_MAX_BYTES] = '\0';
    CHECK(password_is_valid(str_from_cstr(long_pw)));
}

static AuthTokenClaims sample_claims(void) {
    AuthTokenClaims claims = {.session_id = 11, .user_id = 42, .expires_ms = 2000000000000ull};
    crypto_random_bytes(claims.secret, sizeof(claims.secret));
    return claims;
}

static void test_token_roundtrip(void) {
    uint8_t key[AUTH_TOKEN_KEY_BYTES];
    auth_token_key_generate(key);
    AuthTokenClaims claims = sample_claims();
    uint8_t token[AUTH_TOKEN_BYTES];
    auth_token_sign(key, &claims, token);
    AuthTokenClaims out = {0};
    CHECK(auth_token_verify(key, token, 1000, &out) == ERR_OK);
    CHECK(out.session_id == 11 && out.user_id == 42 && out.expires_ms == claims.expires_ms);
    CHECK(memcmp(out.secret, claims.secret, sizeof(out.secret)) == 0);
}

// Flipping any single bit anywhere in the token is detected.
static void test_token_tamper_is_rejected(void) {
    uint8_t key[AUTH_TOKEN_KEY_BYTES];
    auth_token_key_generate(key);
    AuthTokenClaims claims = sample_claims();
    uint8_t token[AUTH_TOKEN_BYTES];
    auth_token_sign(key, &claims, token);
    uint32_t accepted = 0;
    for (size_t i = 0; i < AUTH_TOKEN_BYTES; i++) {
        for (int bit = 0; bit < 8; bit++) {
            uint8_t copy[AUTH_TOKEN_BYTES];
            memcpy(copy, token, sizeof(copy));
            copy[i] ^= (uint8_t)(1u << bit);
            AuthTokenClaims out = {0};
            accepted += (auth_token_verify(key, copy, 1000, &out) != ERR_AUTH_FAILED) ? 1u : 0u;
        }
    }
    CHECK(accepted == 0);

    // Another hub's key does not accept our tokens.
    uint8_t other[AUTH_TOKEN_KEY_BYTES];
    auth_token_key_generate(other);
    AuthTokenClaims out = {0};
    CHECK(auth_token_verify(other, token, 1000, &out) == ERR_AUTH_FAILED);
}

static void test_token_expiry(void) {
    uint8_t key[AUTH_TOKEN_KEY_BYTES];
    auth_token_key_generate(key);
    AuthTokenClaims claims = sample_claims();
    claims.expires_ms = 5000;
    uint8_t token[AUTH_TOKEN_BYTES];
    auth_token_sign(key, &claims, token);
    AuthTokenClaims out = {0};
    CHECK(auth_token_verify(key, token, 4999, &out) == ERR_OK);
    CHECK(auth_token_verify(key, token, 5000, &out) == ERR_SESSION_EXPIRED);
    CHECK(auth_token_verify(key, token, 999999, &out) == ERR_SESSION_EXPIRED);
    // Pushing the expiry forward by editing the token breaks the mac.
    token[1 + 8 + 8 + 7] = 0xFF;
    CHECK(auth_token_verify(key, token, 6000, &out) == ERR_AUTH_FAILED);
}

static void test_secret_hash(void) {
    uint8_t secret[AUTH_TOKEN_SECRET_BYTES] = {1, 2, 3};
    uint8_t a[AUTH_SECRET_HASH_BYTES];
    uint8_t b[AUTH_SECRET_HASH_BYTES];
    auth_secret_hash(secret, a);
    auth_secret_hash(secret, b);
    CHECK(memcmp(a, b, sizeof(a)) == 0);
    secret[0] = 9;
    auth_secret_hash(secret, b);
    CHECK(memcmp(a, b, sizeof(a)) != 0);
}

static void test_hello_signature(void) {
    uint8_t pub[AUTH_IDENTITY_PUBLIC_BYTES];
    uint8_t sec[AUTH_IDENTITY_SECRET_BYTES];
    auth_identity_generate(pub, sec);
    uint8_t kx[32];
    crypto_random_bytes(kx, sizeof(kx));
    uint8_t sig[AUTH_SIGNATURE_BYTES];
    auth_hello_sign(sec, kx, sig);
    CHECK(auth_hello_verify(pub, kx, sig));
    kx[0] ^= 1;  // A man in the middle substitutes his own key-exchange key.
    CHECK(!auth_hello_verify(pub, kx, sig));
    kx[0] ^= 1;
    uint8_t other_pub[AUTH_IDENTITY_PUBLIC_BYTES];
    uint8_t other_sec[AUTH_IDENTITY_SECRET_BYTES];
    auth_identity_generate(other_pub, other_sec);
    CHECK(!auth_hello_verify(other_pub, kx, sig));

    char fp[AUTH_FINGERPRINT_CHARS];
    char fp_again[AUTH_FINGERPRINT_CHARS];
    auth_identity_fingerprint(pub, fp);
    auth_identity_fingerprint(pub, fp_again);
    CHECK(strlen(fp) == AUTH_FINGERPRINT_CHARS - 1u && strcmp(fp, fp_again) == 0);
    auth_identity_fingerprint(other_pub, fp_again);
    CHECK(strcmp(fp, fp_again) != 0);
    crypto_wipe(sec, sizeof(sec));
    crypto_wipe(other_sec, sizeof(other_sec));
}

static void test_profile_text_rules(void) {
    CHECK(profile_display_name_is_valid(str_from_cstr("")));
    CHECK(profile_display_name_is_valid(str_from_cstr("Ana Lu\xC3\xADsa \xF0\x9F\x8C\xB8")));
    CHECK(!profile_display_name_is_valid(str_from_cstr("two\nlines")));
    CHECK(!profile_display_name_is_valid(str_from_cstr("admin\xE2\x80\xAE" "nimda")));   // U+202E RLO.
    CHECK(!profile_display_name_is_valid(str_from_cstr("x\xE2\x81\xA6y")));               // U+2066 LRI.
    CHECK(!profile_display_name_is_valid(str_from_cstr("bad\xC3")));
    CHECK(profile_bio_is_valid(str_from_cstr("line one\nline two")));
    CHECK(!profile_bio_is_valid(str_from_cstr("bell\a")));
    char long_status[PROFILE_MAX_STATUS_BYTES + 2];
    memset(long_status, 's', sizeof(long_status) - 1);
    long_status[sizeof(long_status) - 1] = '\0';
    CHECK(!profile_status_is_valid(str_from_cstr(long_status)));
}

static void test_avatar_pair_rules(void) {
    AvatarPair none = {0};
    CHECK(avatar_pair_is_valid(&none));
    AvatarPair pair = {.has_avatar = true, .small = {.size = 10}, .large = {.size = 20}};
    CHECK(avatar_pair_is_valid(&pair));
    pair.large.size = 0;
    CHECK(!avatar_pair_is_valid(&pair));
    pair.large.size = AVATAR_MAX_BYTES + 1u;
    CHECK(!avatar_pair_is_valid(&pair));
    pair.large.size = 20;
    AvatarPair same = pair;
    CHECK(avatar_pair_equal(&pair, &same));
    same.small.sha256[31] = 1;
    CHECK(!avatar_pair_equal(&pair, &same));
}

int main(void) {
    if (crypto_init() != ERR_OK) {
        return 1;
    }
    RUN_TEST(test_password_hash_and_verify);
    RUN_TEST(test_password_rules);
    RUN_TEST(test_token_roundtrip);
    RUN_TEST(test_token_tamper_is_rejected);
    RUN_TEST(test_token_expiry);
    RUN_TEST(test_secret_hash);
    RUN_TEST(test_hello_signature);
    RUN_TEST(test_profile_text_rules);
    RUN_TEST(test_avatar_pair_rules);
    return test_finish("auth");
}
