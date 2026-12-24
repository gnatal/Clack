#include <string.h>

#include "crypto/bot_auth.h"
#include "crypto/crypto.h"
#include "test_util.h"

static void test_token_text(void) {
    uint8_t token[AUTH_TOKEN_BYTES];
    uint8_t back[AUTH_TOKEN_BYTES];
    char text[BOT_TOKEN_TEXT_CHARS + 1];
    crypto_random_bytes(token, sizeof(token));
    CHECK(bot_token_format(token, text) == ERR_OK);
    CHECK(strlen(text) == BOT_TOKEN_TEXT_CHARS && strncmp(text, BOT_TOKEN_PREFIX, 9) == 0);
    CHECK(bot_token_parse(str_from_cstr(text), back) == ERR_OK && memcmp(token, back, sizeof(token)) == 0);
    CHECK(bot_token_parse(str_make(text, BOT_TOKEN_TEXT_CHARS - 1u), back) != ERR_OK);
    text[20] = '!';
    CHECK(bot_token_parse(str_from_cstr(text), back) != ERR_OK);
    CHECK(bot_token_parse(str_from_cstr(""), back) != ERR_OK);
}

static void test_callback_signature(void) {
    AuthTokenClaims claims = {.session_id = 7, .user_id = 9, .expires_ms = 1000};
    uint8_t key[AUTH_TOKEN_KEY_BYTES];
    uint8_t token[AUTH_TOKEN_BYTES];
    uint8_t hash[AUTH_SECRET_HASH_BYTES];
    auth_token_key_generate(key);
    crypto_random_bytes(claims.secret, sizeof(claims.secret));
    auth_token_sign(key, &claims, token);
    auth_secret_hash(claims.secret, hash);
    uint8_t hub_key[BOT_CALLBACK_KEY_BYTES];
    uint8_t bot_key[BOT_CALLBACK_KEY_BYTES];
    bot_callback_key_from_hash(hash, hub_key);
    bot_callback_key_from_token(token, bot_key);
    CHECK(memcmp(hub_key, bot_key, sizeof(hub_key)) == 0);
    uint8_t message[] = "press button 1";
    uint8_t mac[BOT_CALLBACK_MAC_BYTES];
    bot_callback_sign(hub_key, bytes_make(message, sizeof(message)), mac);
    CHECK(bot_callback_verify(bot_key, bytes_make(message, sizeof(message)), mac));
    message[0] ^= 1u;
    CHECK(!bot_callback_verify(bot_key, bytes_make(message, sizeof(message)), mac));
}

static void test_hook_secret(void) {
    char a[BOT_HOOK_SECRET_CHARS + 1];
    char b[BOT_HOOK_SECRET_CHARS + 1];
    uint8_t ha[AUTH_SECRET_HASH_BYTES];
    uint8_t hb[AUTH_SECRET_HASH_BYTES];
    bot_hook_secret_generate(a);
    bot_hook_secret_generate(b);
    CHECK(strlen(a) == BOT_HOOK_SECRET_CHARS && strcmp(a, b) != 0);
    CHECK(bot_hook_secret_hash(str_from_cstr(a), ha) && bot_hook_secret_hash(str_from_cstr(b), hb));
    CHECK(memcmp(ha, hb, sizeof(ha)) != 0);
    CHECK(!bot_hook_secret_hash(str_from_cstr("short"), ha));
}

int main(void) {
    CHECK(crypto_init() == ERR_OK);
    RUN_TEST(test_token_text);
    RUN_TEST(test_callback_signature);
    RUN_TEST(test_hook_secret);
    return test_finish("bot_auth");
}
