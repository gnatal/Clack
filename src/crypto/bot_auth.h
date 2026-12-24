#ifndef CLACK_CRYPTO_BOT_AUTH_H
#define CLACK_CRYPTO_BOT_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"
#include "crypto/auth.h"

#define BOT_TOKEN_PREFIX     "clackbot-"
#define BOT_TOKEN_TEXT_CHARS 107u
#define BOT_CALLBACK_KEY_BYTES 32u
#define BOT_CALLBACK_MAC_BYTES 32u
#define BOT_HOOK_SECRET_BYTES  32u
#define BOT_HOOK_SECRET_CHARS  43u

ErrCode bot_token_format(const uint8_t token[AUTH_TOKEN_BYTES], char out[BOT_TOKEN_TEXT_CHARS + 1]);
ErrCode bot_token_parse(StrSlice text, uint8_t out_token[AUTH_TOKEN_BYTES]);

void bot_callback_key_from_hash(const uint8_t secret_hash[AUTH_SECRET_HASH_BYTES],
                                uint8_t out_key[BOT_CALLBACK_KEY_BYTES]);
void bot_callback_key_from_token(const uint8_t token[AUTH_TOKEN_BYTES], uint8_t out_key[BOT_CALLBACK_KEY_BYTES]);
void bot_callback_sign(const uint8_t key[BOT_CALLBACK_KEY_BYTES], ByteSlice message,
                       uint8_t out_mac[BOT_CALLBACK_MAC_BYTES]);
bool bot_callback_verify(const uint8_t key[BOT_CALLBACK_KEY_BYTES], ByteSlice message,
                         const uint8_t mac[BOT_CALLBACK_MAC_BYTES]);

void bot_hook_secret_generate(char out[BOT_HOOK_SECRET_CHARS + 1]);
bool bot_hook_secret_hash(StrSlice secret, uint8_t out_hash[AUTH_SECRET_HASH_BYTES]);

#endif
