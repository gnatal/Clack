#include "crypto/totp.h"

#include <string.h>

#include "core/unicode.h"
#include "crypto/crypto.h"

#ifdef CLACK_HAVE_OPENSSL
#include <openssl/evp.h>
#include <openssl/hmac.h>
#endif

#define TOTP_SHA1_BYTES 20u

bool totp_is_available(void) {
#ifdef CLACK_HAVE_OPENSSL
    return true;
#else
    return false;
#endif
}

static ErrCode totp_hmac_sha1(const uint8_t *key, size_t key_len, const uint8_t msg[8],
                              uint8_t out[TOTP_SHA1_BYTES]) {
#ifdef CLACK_HAVE_OPENSSL
    unsigned int out_len = 0;
    if (key_len > (size_t)INT32_MAX ||
        HMAC(EVP_sha1(), key, (int)key_len, msg, 8, out, &out_len) == NULL || out_len != TOTP_SHA1_BYTES) {
        return ERR_CRYPTO;
    }
    return ERR_OK;
#else
    (void)key;
    (void)key_len;
    (void)msg;
    (void)out;
    return ERR_UNAVAILABLE;
#endif
}

ErrCode totp_hotp(const uint8_t *secret, size_t secret_len, uint64_t counter, uint32_t digits,
                  uint32_t *out_code) {
    if (secret == NULL || secret_len == 0 || out_code == NULL || digits < 6 || digits > 8) {
        return ERR_INVALID_ARG;
    }
    uint8_t msg[8];
    for (size_t i = 0; i < 8; i++) {
        msg[7u - i] = (uint8_t)(counter >> (8u * i));
    }
    uint8_t mac[TOTP_SHA1_BYTES];
    ErrCode err = totp_hmac_sha1(secret, secret_len, msg, mac);
    if (err != ERR_OK) {
        return err;
    }
    // RFC 4226 section 5.3: dynamic truncation.
    size_t offset = mac[TOTP_SHA1_BYTES - 1u] & 0x0Fu;
    uint32_t binary = ((uint32_t)(mac[offset] & 0x7Fu) << 24) | ((uint32_t)mac[offset + 1u] << 16) |
                      ((uint32_t)mac[offset + 2u] << 8) | (uint32_t)mac[offset + 3u];
    uint32_t modulus = 1;
    for (uint32_t i = 0; i < digits; i++) {
        modulus *= 10u;
    }
    *out_code = binary % modulus;
    crypto_wipe(mac, sizeof(mac));
    return ERR_OK;
}

ErrCode totp_code(const uint8_t secret[TOTP_SECRET_BYTES], uint64_t step, uint32_t *out_code) {
    return totp_hotp(secret, TOTP_SECRET_BYTES, step, TOTP_DIGITS, out_code);
}

uint64_t totp_step_at(int64_t unix_seconds) {
    return (unix_seconds <= 0) ? 0u : (uint64_t)unix_seconds / TOTP_STEP_SECONDS;
}

ErrCode totp_verify(const uint8_t secret[TOTP_SECRET_BYTES], uint32_t code, int64_t unix_seconds,
                    uint64_t last_used_step, uint64_t *out_step) {
    if (secret == NULL || out_step == NULL || code >= TOTP_MODULUS) {
        return ERR_INVALID_ARG;
    }
    uint64_t now_step = totp_step_at(unix_seconds);
    uint64_t first = (now_step > TOTP_WINDOW_STEPS) ? now_step - TOTP_WINDOW_STEPS : 0u;
    bool is_match = false;
    uint64_t matched = 0;
    // Every candidate is computed (no early exit), and compared without
    // branching on the digits, so timing does not reveal which step matched.
    for (uint64_t step = first; step <= now_step + TOTP_WINDOW_STEPS; step++) {
        uint32_t expected = 0;
        ErrCode err = totp_code(secret, step, &expected);
        if (err != ERR_OK) {
            return err;
        }
        bool is_equal = crypto_bytes_equal((const uint8_t *)&expected, (const uint8_t *)&code, sizeof(code));
        if (is_equal && step > last_used_step && !is_match) {
            is_match = true;
            matched = step;
        }
    }
    if (!is_match) {
        return ERR_AUTH_FAILED;
    }
    *out_step = matched;
    return ERR_OK;
}

ErrCode totp_base32_encode(const uint8_t *data, size_t len, char *out, size_t out_cap) {
    static const char ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    if ((data == NULL && len > 0) || out == NULL || len > SIZE_MAX / 8u - 4u) {
        return ERR_INVALID_ARG;
    }
    size_t chars = (len * 8u + 4u) / 5u;
    if (out_cap <= chars) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint32_t buffer = 0;
    uint32_t bits = 0;
    size_t pos = 0;
    for (size_t i = 0; i < len; i++) {
        buffer = (buffer << 8) | data[i];
        bits += 8u;
        while (bits >= 5u) {
            out[pos++] = ALPHABET[(buffer >> (bits - 5u)) & 0x1Fu];
            bits -= 5u;
        }
        buffer &= (1u << bits) - 1u;  // Keep only the unread bits (at most 4).
    }
    if (bits > 0) {
        out[pos++] = ALPHABET[(buffer << (5u - bits)) & 0x1Fu];
    }
    out[pos] = '\0';
    return ERR_OK;
}

static bool totp_is_unreserved(unsigned char c) {
    bool is_alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    return is_alnum || c == '-' || c == '.' || c == '_' || c == '~';
}

typedef struct {
    char *out;
    size_t cap;
    size_t pos;
    bool has_overflowed;
} TotpUriWriter;

static void totp_uri_put(TotpUriWriter *w, const char *text, size_t len) {
    if (w->has_overflowed || len >= w->cap - w->pos) {
        w->has_overflowed = true;
        return;
    }
    memcpy(w->out + w->pos, text, len);
    w->pos += len;
}

static void totp_uri_put_encoded(TotpUriWriter *w, StrSlice text) {
    static const char HEX[] = "0123456789ABCDEF";
    for (size_t i = 0; i < text.len; i++) {
        unsigned char c = (unsigned char)text.ptr[i];
        if (totp_is_unreserved(c)) {
            totp_uri_put(w, (const char *)&text.ptr[i], 1);
        } else {
            char escaped[3] = {'%', HEX[c >> 4], HEX[c & 0x0Fu]};
            totp_uri_put(w, escaped, sizeof(escaped));
        }
    }
}

ErrCode totp_provisioning_uri(const uint8_t secret[TOTP_SECRET_BYTES], StrSlice issuer, StrSlice account,
                              char *out, size_t out_cap) {
    if (secret == NULL || out == NULL || out_cap == 0 || issuer.len == 0 || account.len == 0 ||
        !utf8_is_valid(issuer.ptr, issuer.len) || !utf8_is_valid(account.ptr, account.len)) {
        return ERR_INVALID_ARG;
    }
    char encoded[TOTP_BASE32_CHARS + 1];
    ErrCode err = totp_base32_encode(secret, TOTP_SECRET_BYTES, encoded, sizeof(encoded));
    if (err != ERR_OK) {
        return err;
    }
    TotpUriWriter w = {.out = out, .cap = out_cap, .pos = 0, .has_overflowed = false};
    static const char PREFIX[] = "otpauth://totp/";
    static const char SECRET_KEY[] = "?secret=";
    static const char ISSUER_KEY[] = "&issuer=";
    totp_uri_put(&w, PREFIX, sizeof(PREFIX) - 1u);
    totp_uri_put_encoded(&w, issuer);
    totp_uri_put(&w, ":", 1);
    totp_uri_put_encoded(&w, account);
    totp_uri_put(&w, SECRET_KEY, sizeof(SECRET_KEY) - 1u);
    totp_uri_put(&w, encoded, TOTP_BASE32_CHARS);
    totp_uri_put(&w, ISSUER_KEY, sizeof(ISSUER_KEY) - 1u);
    totp_uri_put_encoded(&w, issuer);
    crypto_wipe(encoded, sizeof(encoded));
    if (w.has_overflowed) {
        crypto_wipe(out, out_cap);
        out[0] = '\0';
        return ERR_BUFFER_TOO_SMALL;
    }
    out[w.pos] = '\0';
    return ERR_OK;
}

bool totp_parse_code(StrSlice typed, uint32_t *out_code) {
    if (out_code == NULL || (typed.len > 0 && typed.ptr == NULL) || typed.len > 32u) {
        return false;
    }
    uint32_t value = 0;
    uint32_t digits = 0;
    for (size_t i = 0; i < typed.len; i++) {
        char c = typed.ptr[i];
        if (c == ' ' || c == '-') {
            continue;
        }
        if (c < '0' || c > '9' || digits >= TOTP_DIGITS) {
            return false;
        }
        value = value * 10u + (uint32_t)(c - '0');
        digits++;
    }
    if (digits != TOTP_DIGITS) {
        return false;
    }
    *out_code = value;
    return true;
}
