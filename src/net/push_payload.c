#include "net/push_payload.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PUSH_HEX_BYTES (PUSH_WORKSPACE_ID_BYTES * 2u)

static void push_hex(const uint8_t *in, size_t len, char *out) {
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2u] = digits[in[i] >> 4];
        out[i * 2u + 1u] = digits[in[i] & 0x0fu];
    }
    out[len * 2u] = '\0';
}

// The localized banner text lives in the app ("loc-key"); APNs never sees
// words, only the key, and the extension replaces it after decrypting.
static int push_format(PushProvider provider, const char *ws, const PushWakeup *w, char *out, size_t cap) {
    switch (provider) {
    case PUSH_PROVIDER_APNS:
        return snprintf(out, cap,
                        "{\"aps\":{\"content-available\":1,\"mutable-content\":1,"
                        "\"alert\":{\"loc-key\":\"CLACK_NEW_MESSAGE\"}},"
                        "\"w\":\"%s\",\"c\":\"%" PRIu64 "\",\"m\":\"%" PRIu64 "\"}",
                        ws, w->channel_id, w->message_id);
    case PUSH_PROVIDER_FCM:
        return snprintf(out, cap,
                        "{\"priority\":\"high\",\"data\":{"
                        "\"w\":\"%s\",\"c\":\"%" PRIu64 "\",\"m\":\"%" PRIu64 "\"}}",
                        ws, w->channel_id, w->message_id);
    }
    return -1;
}

ErrCode push_payload_build(PushProvider provider, const PushWakeup *wakeup, char out[PUSH_PAYLOAD_BYTES]) {
    if (wakeup == NULL || out == NULL || wakeup->channel_id == 0 || wakeup->message_id == 0) {
        return ERR_INVALID_ARG;
    }
    char ws[PUSH_HEX_BYTES + 1u];
    push_hex(wakeup->workspace_id, sizeof(wakeup->workspace_id), ws);
    int n = push_format(provider, ws, wakeup, out, PUSH_PAYLOAD_BYTES);
    if (n < 0 || (size_t)n >= PUSH_PAYLOAD_BYTES) {
        return ERR_INVALID_ARG;
    }
    // Pad with JSON whitespace: every payload is the same size on the wire.
    memset(out + n, ' ', PUSH_PAYLOAD_BYTES - 1u - (size_t)n);
    out[PUSH_PAYLOAD_BYTES - 1u] = '\0';
    return ERR_OK;
}

// Reads `"key":"<digits>"` after the first occurrence of key.
static ErrCode push_read_id(const char *body, const char *key, uint64_t *out) {
    const char *at = strstr(body, key);
    if (at == NULL) {
        return ERR_MALFORMED_PACKET;
    }
    const char *digits = at + strlen(key);
    if (*digits < '1' || *digits > '9') {
        return ERR_MALFORMED_PACKET;
    }
    errno = 0;
    char *end = NULL;
    unsigned long long v = strtoull(digits, &end, 10);
    if (errno != 0 || end == NULL || *end != '"' || v == 0) {
        return ERR_MALFORMED_PACKET;
    }
    *out = (uint64_t)v;
    return ERR_OK;
}

static ErrCode push_read_workspace(const char *body, uint8_t out[PUSH_WORKSPACE_ID_BYTES]) {
    const char *at = strstr(body, "\"w\":\"");
    if (at == NULL) {
        return ERR_MALFORMED_PACKET;
    }
    const char *hex = at + 5;
    for (size_t i = 0; i < PUSH_WORKSPACE_ID_BYTES; i++) {
        uint8_t byte = 0;
        for (size_t k = 0; k < 2u; k++) {
            char ch = hex[i * 2u + k];
            uint8_t nib = 0;
            if (ch >= '0' && ch <= '9') {
                nib = (uint8_t)(ch - '0');
            } else if (ch >= 'a' && ch <= 'f') {
                nib = (uint8_t)(ch - 'a' + 10);
            } else {
                return ERR_MALFORMED_PACKET;
            }
            byte = (uint8_t)((byte << 4) | nib);
        }
        out[i] = byte;
    }
    return (hex[PUSH_HEX_BYTES] == '"') ? ERR_OK : ERR_MALFORMED_PACKET;
}

ErrCode push_payload_parse(const char *body, size_t len, PushWakeup *out) {
    if (body == NULL || out == NULL || len != PUSH_PAYLOAD_BYTES - 1u || memchr(body, '\0', len) != NULL ||
        body[len] != '\0') {
        return ERR_MALFORMED_PACKET;
    }
    PushWakeup w = {0};
    ErrCode err = push_read_workspace(body, w.workspace_id);
    if (err == ERR_OK) {
        err = push_read_id(body, "\"c\":\"", &w.channel_id);
    }
    if (err == ERR_OK) {
        err = push_read_id(body, "\"m\":\"", &w.message_id);
    }
    if (err == ERR_OK) {
        *out = w;
    }
    return err;
}
