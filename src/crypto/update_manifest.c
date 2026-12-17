#include "crypto/update_manifest.h"

#include <errno.h>
#include <sodium.h>
#include <stdlib.h>
#include <string.h>

#define UPDATE_MAGIC_LINE   "clack-update 1"
#define UPDATE_SIG_PREFIX   "sig "
#define UPDATE_MAX_LINE     1024u
#define UPDATE_MAX_FIELD    40u  // Longest decimal / name field.

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

void update_key_id(const uint8_t public_key[UPDATE_PUBLIC_KEY_BYTES], uint8_t out_id[UPDATE_KEY_ID_BYTES]) {
    uint8_t digest[crypto_generichash_BYTES] = {0};
    crypto_generichash(digest, sizeof(digest), public_key, UPDATE_PUBLIC_KEY_BYTES, NULL, 0);
    memcpy(out_id, digest, UPDATE_KEY_ID_BYTES);
}

void update_hex_encode(const uint8_t *bytes, size_t len, char *out) {
    static const char HEX[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2u] = HEX[bytes[i] >> 4];
        out[i * 2u + 1u] = HEX[bytes[i] & 0x0Fu];
    }
    out[len * 2u] = '\0';
}

static int update_hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;  // Lowercase only: one spelling per value.
}

bool update_hex_decode(StrSlice hex, uint8_t *out, size_t out_len) {
    if (hex.len != out_len * 2u) {
        return false;
    }
    for (size_t i = 0; i < out_len; i++) {
        int hi = update_hex_value(hex.ptr[i * 2u]);
        int lo = update_hex_value(hex.ptr[i * 2u + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

// Decimal without sign, leading zeros (except "0") or overflow past max.
static bool update_parse_u64(StrSlice text, uint64_t max, uint64_t *out) {
    if (text.len == 0 || text.len > 20u || (text.len > 1u && text.ptr[0] == '0')) {
        return false;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < text.len; i++) {
        char c = text.ptr[i];
        if (c < '0' || c > '9') {
            return false;
        }
        uint64_t digit = (uint64_t)(c - '0');
        if (value > (max - digit) / 10u) {
            return false;
        }
        value = value * 10u + digit;
    }
    *out = value;
    return true;
}

bool update_version_parse(StrSlice text, UpdateVersion *out) {
    uint64_t parts[3] = {0};
    size_t part = 0;
    size_t start = 0;
    for (size_t i = 0; i <= text.len; i++) {
        if (i == text.len || text.ptr[i] == '.') {
            if (part >= 3u || !update_parse_u64(str_make(&text.ptr[start], i - start), 65535u, &parts[part])) {
                return false;
            }
            part++;
            start = i + 1u;
        }
    }
    if (part != 3u) {
        return false;
    }
    out->major = (uint32_t)parts[0];
    out->minor = (uint32_t)parts[1];
    out->patch = (uint32_t)parts[2];
    return true;
}

int update_version_compare(UpdateVersion a, UpdateVersion b) {
    if (a.major != b.major) {
        return (a.major < b.major) ? -1 : 1;
    }
    if (a.minor != b.minor) {
        return (a.minor < b.minor) ? -1 : 1;
    }
    if (a.patch != b.patch) {
        return (a.patch < b.patch) ? -1 : 1;
    }
    return 0;
}

// Splits `line` at the first space: *out_head is the word, *out_rest the remainder.
static void update_split(StrSlice line, StrSlice *out_head, StrSlice *out_rest) {
    const char *space = memchr(line.ptr, ' ', line.len);
    if (space == NULL) {
        *out_head = line;
        *out_rest = str_make(line.ptr + line.len, 0);
        return;
    }
    size_t head = (size_t)(space - line.ptr);
    *out_head = str_make(line.ptr, head);
    *out_rest = str_make(space + 1, line.len - head - 1u);
}

static bool update_copy_name(StrSlice value, char *out, size_t cap) {
    if (value.len == 0 || value.len >= cap) {
        return false;
    }
    for (size_t i = 0; i < value.len; i++) {
        char c = value.ptr[i];
        bool is_ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!is_ok) {
            return false;
        }
    }
    memcpy(out, value.ptr, value.len);
    out[value.len] = '\0';
    return true;
}

// ---------------------------------------------------------------------------
// Signature (step 1)
// ---------------------------------------------------------------------------

// Finds the "sig " line, which must be the last line. *out_body is
// everything before it.
static bool update_find_sig(ByteSlice raw, StrSlice *out_body, StrSlice *out_sig_line) {
    if (raw.len < 2u || raw.ptr[raw.len - 1u] != '\n') {
        return false;
    }
    size_t end = raw.len - 1u;  // The final '\n'.
    size_t start = end;
    while (start > 0 && raw.ptr[start - 1u] != '\n') {
        start--;
    }
    if (start == 0) {
        return false;  // No body at all.
    }
    *out_body = str_make((const char *)raw.ptr, start);
    *out_sig_line = str_make((const char *)&raw.ptr[start], end - start);
    return out_sig_line->len > strlen(UPDATE_SIG_PREFIX) &&
           memcmp(out_sig_line->ptr, UPDATE_SIG_PREFIX, strlen(UPDATE_SIG_PREFIX)) == 0;
}

static ErrCode update_check_signature(StrSlice body, StrSlice sig_line, const UpdateKey *keys, size_t key_count,
                                      uint8_t out_key_id[UPDATE_KEY_ID_BYTES]) {
    StrSlice word = {0};
    StrSlice rest = {0};
    update_split(sig_line, &word, &rest);
    StrSlice id_hex = {0};
    StrSlice sig_hex = {0};
    update_split(rest, &id_hex, &sig_hex);
    uint8_t key_id[UPDATE_KEY_ID_BYTES] = {0};
    uint8_t signature[UPDATE_SIGNATURE_BYTES] = {0};
    if (!update_hex_decode(id_hex, key_id, sizeof(key_id)) ||
        !update_hex_decode(sig_hex, signature, sizeof(signature))) {
        return ERR_MALFORMED_PACKET;
    }
    for (size_t i = 0; i < key_count; i++) {
        uint8_t pinned_id[UPDATE_KEY_ID_BYTES] = {0};
        update_key_id(keys[i].public_key, pinned_id);
        if (memcmp(pinned_id, key_id, sizeof(key_id)) != 0) {
            continue;
        }
        if (crypto_sign_verify_detached(signature, (const unsigned char *)body.ptr, body.len,
                                        keys[i].public_key) == 0) {
            memcpy(out_key_id, key_id, UPDATE_KEY_ID_BYTES);
            return ERR_OK;
        }
        return ERR_CRYPTO;  // The named key did not sign this body.
    }
    return ERR_CRYPTO;  // Signed by a key this build does not trust.
}

// ---------------------------------------------------------------------------
// Body (step 2): only ever reached for authentic bytes, still parsed strictly
// ---------------------------------------------------------------------------

typedef struct {
    bool has_channel;
    bool has_version;
    bool has_sequence;
    bool has_released;
    bool has_expires;
    bool has_notes;
} UpdateSeen;

static bool update_parse_artifact(StrSlice rest, UpdateManifest *m) {
    if (m->artifact_count >= UPDATE_MAX_ARTIFACTS) {
        return false;
    }
    UpdateArtifact a = {0};
    StrSlice platform = {0};
    StrSlice kind = {0};
    StrSlice size = {0};
    StrSlice digest = {0};
    StrSlice url = {0};
    update_split(rest, &platform, &rest);
    update_split(rest, &kind, &rest);
    update_split(rest, &size, &rest);
    update_split(rest, &digest, &url);
    bool is_ok = update_copy_name(platform, a.platform, sizeof(a.platform)) &&
                 update_copy_name(kind, a.kind, sizeof(a.kind)) &&
                 update_parse_u64(size, UPDATE_MAX_ARTIFACT_BYTES, &a.size) && a.size > 0 &&
                 update_hex_decode(digest, a.sha256, sizeof(a.sha256)) && url.len > 8u &&
                 url.len < sizeof(a.url) && memcmp(url.ptr, "https://", 8) == 0 &&
                 memchr(url.ptr, ' ', url.len) == NULL;
    if (!is_ok) {
        return false;
    }
    memcpy(a.url, url.ptr, url.len);
    a.url[url.len] = '\0';
    m->artifacts[m->artifact_count++] = a;
    return true;
}

static bool update_parse_time(StrSlice value, bool *seen, int64_t *out) {
    uint64_t t = 0;
    if (*seen || !update_parse_u64(value, (uint64_t)INT64_MAX, &t)) {
        return false;
    }
    *seen = true;
    *out = (int64_t)t;
    return true;
}

static bool update_parse_line(StrSlice line, UpdateManifest *m, UpdateSeen *seen) {
    StrSlice key = {0};
    StrSlice value = {0};
    update_split(line, &key, &value);
    if (str_equals(key, str_from_cstr("artifact"))) {
        return update_parse_artifact(value, m);
    }
    if (str_equals(key, str_from_cstr("channel"))) {
        bool is_ok = !seen->has_channel && update_copy_name(value, m->channel, sizeof(m->channel));
        seen->has_channel = true;
        return is_ok;
    }
    if (str_equals(key, str_from_cstr("version"))) {
        bool is_ok = !seen->has_version && update_version_parse(value, &m->version);
        seen->has_version = true;
        return is_ok;
    }
    if (str_equals(key, str_from_cstr("sequence"))) {
        bool is_ok = !seen->has_sequence && update_parse_u64(value, UINT64_MAX, &m->sequence);
        seen->has_sequence = true;
        return is_ok;
    }
    if (str_equals(key, str_from_cstr("released"))) {
        return update_parse_time(value, &seen->has_released, &m->released_unix);
    }
    if (str_equals(key, str_from_cstr("expires"))) {
        return update_parse_time(value, &seen->has_expires, &m->expires_unix);
    }
    if (str_equals(key, str_from_cstr("notes"))) {
        bool is_ok = !seen->has_notes && value.len < sizeof(m->notes) && utf8_is_valid(value.ptr, value.len) &&
                     !str_has_control_chars(value, false);
        if (is_ok) {
            memcpy(m->notes, value.ptr, value.len);
            m->notes[value.len] = '\0';
        }
        seen->has_notes = true;
        return is_ok;
    }
    return false;  // Unknown keys are refused: a newer format needs a new magic line.
}

static bool update_line_is_clean(StrSlice line) {
    if (line.len == 0 || line.len > UPDATE_MAX_LINE) {
        return false;
    }
    // Bytes >= 0x80 are checked as UTF-8 by the notes rule; everywhere
    // else update_copy_name / the hex and decimal parsers refuse them.
    for (size_t i = 0; i < line.len; i++) {
        unsigned char c = (unsigned char)line.ptr[i];
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
    }
    return true;
}

static bool update_parse_body(StrSlice body, UpdateManifest *m) {
    UpdateSeen seen = {0};
    size_t pos = 0;
    bool is_first = true;
    while (pos < body.len) {
        const char *nl = memchr(&body.ptr[pos], '\n', body.len - pos);
        if (nl == NULL) {
            return false;  // update_find_sig guarantees a trailing '\n'.
        }
        StrSlice line = str_make(&body.ptr[pos], (size_t)(nl - &body.ptr[pos]));
        pos += line.len + 1u;
        if (!update_line_is_clean(line)) {
            return false;
        }
        if (is_first) {
            if (!str_equals(line, str_from_cstr(UPDATE_MAGIC_LINE))) {
                return false;
            }
            is_first = false;
            continue;
        }
        if (!update_parse_line(line, m, &seen)) {
            return false;
        }
    }
    return !is_first && seen.has_channel && seen.has_version && seen.has_sequence && seen.has_released &&
           seen.has_expires && m->artifact_count > 0 && m->expires_unix > m->released_unix;
}

ErrCode update_manifest_verify(ByteSlice raw, const UpdateKey *keys, size_t key_count, UpdateManifest *out) {
    if (raw.ptr == NULL || out == NULL || (keys == NULL && key_count > 0)) {
        return ERR_INVALID_ARG;
    }
    if (raw.len > UPDATE_MAX_MANIFEST_BYTES) {
        return ERR_TOO_LARGE;
    }
    StrSlice body = {0};
    StrSlice sig_line = {0};
    if (!update_find_sig(raw, &body, &sig_line)) {
        return ERR_MALFORMED_PACKET;
    }
    uint8_t key_id[UPDATE_KEY_ID_BYTES] = {0};
    ErrCode err = update_check_signature(body, sig_line, keys, key_count, key_id);
    if (err != ERR_OK) {
        return err;
    }
    UpdateManifest *parsed = calloc(1, sizeof(*parsed));
    if (parsed == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    if (!update_parse_body(body, parsed)) {
        free(parsed);
        return ERR_MALFORMED_PACKET;
    }
    memcpy(parsed->key_id, key_id, sizeof(key_id));
    *out = *parsed;
    free(parsed);
    return ERR_OK;
}

// ---------------------------------------------------------------------------
// Policy (step 3)
// ---------------------------------------------------------------------------

static const UpdateArtifact *update_pick_artifact(const UpdateManifest *m, const UpdatePolicy *policy) {
    for (size_t k = 0; k < policy->kind_count; k++) {
        for (uint32_t i = 0; i < m->artifact_count; i++) {
            const UpdateArtifact *a = &m->artifacts[i];
            if (strcmp(a->platform, policy->platform) == 0 && strcmp(a->kind, policy->kinds[k]) == 0) {
                return a;
            }
        }
    }
    return NULL;
}

UpdateVerdict update_manifest_evaluate(const UpdateManifest *manifest, const UpdatePolicy *policy,
                                       const UpdateArtifact **out_artifact) {
    *out_artifact = NULL;
    if (strcmp(manifest->channel, policy->channel) != 0) {
        return UPDATE_VERDICT_WRONG_CHANNEL;
    }
    // An old manifest replayed by a mirror: neither a rollback nor a freeze
    // may succeed, whatever its version says.
    if (manifest->sequence < policy->min_sequence) {
        return UPDATE_VERDICT_ROLLBACK;
    }
    if (policy->now_unix >= manifest->expires_unix) {
        return UPDATE_VERDICT_EXPIRED;
    }
    if (update_version_compare(manifest->version, policy->current) <= 0) {
        return UPDATE_VERDICT_UP_TO_DATE;
    }
    const UpdateArtifact *artifact = update_pick_artifact(manifest, policy);
    if (artifact == NULL) {
        return UPDATE_VERDICT_NO_ARTIFACT;
    }
    *out_artifact = artifact;
    return UPDATE_VERDICT_AVAILABLE;
}

// ---------------------------------------------------------------------------
// Signing (release tool)
// ---------------------------------------------------------------------------

ErrCode update_manifest_sign(StrSlice body, const uint8_t secret_key[UPDATE_SECRET_KEY_BYTES], char *out,
                             size_t out_cap, size_t *out_len) {
    if (body.len == 0 || body.ptr[body.len - 1u] != '\n' || out == NULL || out_len == NULL) {
        return ERR_INVALID_ARG;
    }
    // "sig " + 16 hex + " " + 128 hex + "\n"
    size_t sig_line = 4u + UPDATE_KEY_ID_BYTES * 2u + 1u + UPDATE_SIGNATURE_BYTES * 2u + 1u;
    if (body.len > UPDATE_MAX_MANIFEST_BYTES - sig_line || out_cap < body.len + sig_line + 1u) {
        return ERR_BUFFER_TOO_SMALL;
    }
    uint8_t signature[UPDATE_SIGNATURE_BYTES] = {0};
    if (crypto_sign_detached(signature, NULL, (const unsigned char *)body.ptr, body.len, secret_key) != 0) {
        return ERR_CRYPTO;
    }
    uint8_t public_key[UPDATE_PUBLIC_KEY_BYTES] = {0};
    crypto_sign_ed25519_sk_to_pk(public_key, secret_key);
    uint8_t key_id[UPDATE_KEY_ID_BYTES] = {0};
    update_key_id(public_key, key_id);
    memcpy(out, body.ptr, body.len);
    size_t pos = body.len;
    memcpy(&out[pos], UPDATE_SIG_PREFIX, 4u);
    pos += 4u;
    update_hex_encode(key_id, sizeof(key_id), &out[pos]);
    pos += UPDATE_KEY_ID_BYTES * 2u;
    out[pos++] = ' ';
    update_hex_encode(signature, sizeof(signature), &out[pos]);
    pos += UPDATE_SIGNATURE_BYTES * 2u;
    out[pos++] = '\n';
    out[pos] = '\0';
    *out_len = pos;
    return ERR_OK;
}

ErrCode update_keypair(const uint8_t *seed32, uint8_t out_public[UPDATE_PUBLIC_KEY_BYTES],
                       uint8_t out_secret[UPDATE_SECRET_KEY_BYTES]) {
    if (out_public == NULL || out_secret == NULL) {
        return ERR_INVALID_ARG;
    }
    int rc = (seed32 != NULL) ? crypto_sign_seed_keypair(out_public, out_secret, seed32)
                              : crypto_sign_keypair(out_public, out_secret);
    return (rc == 0) ? ERR_OK : ERR_CRYPTO;
}
