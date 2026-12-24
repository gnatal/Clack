#include "crypto/bot_auth.h"

#include <sodium.h>
#include <string.h>

_Static_assert(BOT_CALLBACK_KEY_BYTES == crypto_auth_hmacsha256_KEYBYTES, "callback key size");
_Static_assert(BOT_CALLBACK_MAC_BYTES == crypto_auth_hmacsha256_BYTES, "callback mac size");
_Static_assert(AUTH_SECRET_HASH_BYTES == crypto_auth_hmacsha256_KEYBYTES, "secret hash keys the derivation");

static const char BOT_CALLBACK_DOMAIN[] = "clack-bot-callback-v1";
static const char BOT_HOOK_DOMAIN[] = "clack-hook-v1";

#define BOT_TOKEN_PREFIX_CHARS (sizeof(BOT_TOKEN_PREFIX) - 1u)
#define BOT_TOKEN_SECRET_OFFSET 25u
#define BOT_TOKEN_B64_CHARS (BOT_TOKEN_TEXT_CHARS - BOT_TOKEN_PREFIX_CHARS)

ErrCode bot_token_format(const uint8_t token[AUTH_TOKEN_BYTES], char out[BOT_TOKEN_TEXT_CHARS + 1]) {
    if (token == NULL || out == NULL) {
        return ERR_INVALID_ARG;
    }
    memcpy(out, BOT_TOKEN_PREFIX, BOT_TOKEN_PREFIX_CHARS);
    if (sodium_bin2base64(out + BOT_TOKEN_PREFIX_CHARS, BOT_TOKEN_B64_CHARS + 1u, token, AUTH_TOKEN_BYTES,
                          sodium_base64_VARIANT_URLSAFE_NO_PADDING) == NULL) {
        return ERR_CRYPTO;
    }
    return ERR_OK;
}

ErrCode bot_token_parse(StrSlice text, uint8_t out_token[AUTH_TOKEN_BYTES]) {
    if (text.ptr == NULL || out_token == NULL) {
        return ERR_INVALID_ARG;
    }
    if (text.len != BOT_TOKEN_TEXT_CHARS || memcmp(text.ptr, BOT_TOKEN_PREFIX, BOT_TOKEN_PREFIX_CHARS) != 0) {
        return ERR_AUTH_FAILED;
    }
    size_t len = 0;
    const char *end = NULL;
    const char *body = text.ptr + BOT_TOKEN_PREFIX_CHARS;
    if (sodium_base642bin(out_token, AUTH_TOKEN_BYTES, body, BOT_TOKEN_B64_CHARS, NULL, &len, &end,
                          sodium_base64_VARIANT_URLSAFE_NO_PADDING) != 0 ||
        len != AUTH_TOKEN_BYTES || end != body + BOT_TOKEN_B64_CHARS) {
        sodium_memzero(out_token, AUTH_TOKEN_BYTES);
        return ERR_AUTH_FAILED;
    }
    return ERR_OK;
}

void bot_callback_key_from_hash(const uint8_t secret_hash[AUTH_SECRET_HASH_BYTES],
                                uint8_t out_key[BOT_CALLBACK_KEY_BYTES]) {
    crypto_auth_hmacsha256(out_key, (const uint8_t *)BOT_CALLBACK_DOMAIN, sizeof(BOT_CALLBACK_DOMAIN) - 1u,
                           secret_hash);
}

void bot_callback_key_from_token(const uint8_t token[AUTH_TOKEN_BYTES], uint8_t out_key[BOT_CALLBACK_KEY_BYTES]) {
    uint8_t hash[AUTH_SECRET_HASH_BYTES];
    auth_secret_hash(token + BOT_TOKEN_SECRET_OFFSET, hash);
    bot_callback_key_from_hash(hash, out_key);
    sodium_memzero(hash, sizeof(hash));
}

void bot_callback_sign(const uint8_t key[BOT_CALLBACK_KEY_BYTES], ByteSlice message,
                       uint8_t out_mac[BOT_CALLBACK_MAC_BYTES]) {
    crypto_auth_hmacsha256(out_mac, message.ptr, message.len, key);
}

bool bot_callback_verify(const uint8_t key[BOT_CALLBACK_KEY_BYTES], ByteSlice message,
                         const uint8_t mac[BOT_CALLBACK_MAC_BYTES]) {
    return crypto_auth_hmacsha256_verify(mac, message.ptr, message.len, key) == 0;
}

void bot_hook_secret_generate(char out[BOT_HOOK_SECRET_CHARS + 1]) {
    uint8_t random[BOT_HOOK_SECRET_BYTES];
    randombytes_buf(random, sizeof(random));
    (void)sodium_bin2base64(out, BOT_HOOK_SECRET_CHARS + 1u, random, sizeof(random),
                            sodium_base64_VARIANT_URLSAFE_NO_PADDING);
    sodium_memzero(random, sizeof(random));
}

bool bot_hook_secret_hash(StrSlice secret, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]) {
    if (secret.ptr == NULL || secret.len != BOT_HOOK_SECRET_CHARS) {
        return false;
    }
    return crypto_generichash(out_hash, AUTH_SECRET_HASH_BYTES, (const uint8_t *)secret.ptr, secret.len,
                              (const uint8_t *)BOT_HOOK_DOMAIN, sizeof(BOT_HOOK_DOMAIN) - 1u) == 0;
}
