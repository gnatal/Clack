#ifndef CLACK_CRYPTO_UPDATE_MANIFEST_H
#define CLACK_CRYPTO_UPDATE_MANIFEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"
#include "core/str.h"

#define UPDATE_MAX_MANIFEST_BYTES (16u * 1024u)
#define UPDATE_MAX_ARTIFACTS      16u
#define UPDATE_MAX_URL_BYTES      512u
#define UPDATE_MAX_NOTES_BYTES    256u
#define UPDATE_MAX_CHANNEL_BYTES  16u
#define UPDATE_MAX_PLATFORM_BYTES 24u
#define UPDATE_MAX_KIND_BYTES     12u
#define UPDATE_MAX_ARTIFACT_BYTES (1024ull * 1024ull * 1024ull)
#define UPDATE_PUBLIC_KEY_BYTES   32u
#define UPDATE_SECRET_KEY_BYTES   64u
#define UPDATE_SIGNATURE_BYTES    64u
#define UPDATE_KEY_ID_BYTES       8u
#define UPDATE_SHA256_BYTES       32u

typedef struct {
    uint8_t public_key[UPDATE_PUBLIC_KEY_BYTES];
} UpdateKey;

typedef struct {
    uint32_t major;
    uint32_t minor;
    uint32_t patch;
} UpdateVersion;

typedef struct {
    char platform[UPDATE_MAX_PLATFORM_BYTES];
    char kind[UPDATE_MAX_KIND_BYTES];
    uint64_t size;
    uint8_t sha256[UPDATE_SHA256_BYTES];
    char url[UPDATE_MAX_URL_BYTES];
} UpdateArtifact;

typedef struct {
    char channel[UPDATE_MAX_CHANNEL_BYTES];
    UpdateVersion version;
    uint64_t sequence;
    int64_t released_unix;
    int64_t expires_unix;
    char notes[UPDATE_MAX_NOTES_BYTES];
    UpdateArtifact artifacts[UPDATE_MAX_ARTIFACTS];
    uint32_t artifact_count;
    uint8_t key_id[UPDATE_KEY_ID_BYTES];
} UpdateManifest;

typedef struct {
    const char *channel;
    UpdateVersion current;
    uint64_t min_sequence;
    int64_t now_unix;
    const char *platform;
    const char *const *kinds;
    size_t kind_count;
} UpdatePolicy;

typedef enum {
    UPDATE_VERDICT_AVAILABLE,
    UPDATE_VERDICT_UP_TO_DATE,
    UPDATE_VERDICT_ROLLBACK,
    UPDATE_VERDICT_EXPIRED,
    UPDATE_VERDICT_WRONG_CHANNEL,
    UPDATE_VERDICT_NO_ARTIFACT,
} UpdateVerdict;

void update_key_id(const uint8_t public_key[UPDATE_PUBLIC_KEY_BYTES], uint8_t out_id[UPDATE_KEY_ID_BYTES]);

bool update_version_parse(StrSlice text, UpdateVersion *out);
int update_version_compare(UpdateVersion a, UpdateVersion b);

ErrCode update_manifest_verify(ByteSlice raw, const UpdateKey *keys, size_t key_count, UpdateManifest *out);

UpdateVerdict update_manifest_evaluate(const UpdateManifest *manifest, const UpdatePolicy *policy,
                                       const UpdateArtifact **out_artifact);

ErrCode update_manifest_sign(StrSlice body, const uint8_t secret_key[UPDATE_SECRET_KEY_BYTES], char *out,
                             size_t out_cap, size_t *out_len);

ErrCode update_keypair(const uint8_t *seed32, uint8_t out_public[UPDATE_PUBLIC_KEY_BYTES],
                       uint8_t out_secret[UPDATE_SECRET_KEY_BYTES]);

void update_hex_encode(const uint8_t *bytes, size_t len, char *out);
bool update_hex_decode(StrSlice hex, uint8_t *out, size_t out_len);

#endif
