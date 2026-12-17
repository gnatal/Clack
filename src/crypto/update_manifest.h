#ifndef CLACK_CRYPTO_UPDATE_MANIFEST_H
#define CLACK_CRYPTO_UPDATE_MANIFEST_H

// Part 22: Ed25519-signed release manifests for the auto-updater.
//
// A manifest is a small text file (documentation/packaging_and_updates.md):
//
//   clack-update 1
//   channel stable
//   version 0.2.0
//   sequence 7
//   released 1765929600
//   expires 1768521600
//   artifact macos-arm64 dmg 48213112 <sha256 hex> https://host/Clack-0.2.0-macos-arm64.dmg
//   notes Faster start and signed installers.
//   sig <key id, 16 hex> <Ed25519 signature, 128 hex>
//
// The signature covers every byte before the "sig " line. Security order,
// all of it before anything touches disk:
//   1. size cap (UPDATE_MAX_MANIFEST_BYTES), then the signature against the
//      release keys pinned in the binary (never keys from a file or prefs);
//   2. only then the body is parsed, strictly (ASCII, LF, known keys only);
//   3. policy: same channel, version newer than the running one, sequence
//      not below the highest one seen (rollback), not past "expires"
//      (freeze), an artifact for this platform;
//   4. the downloaded artifact must match size and SHA-256 exactly before it
//      is renamed into place under its digest (never its remote name).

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
// Installers are tens of MB; anything this large is refused before download.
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
    char platform[UPDATE_MAX_PLATFORM_BYTES];  // e.g. macos-arm64, windows-x86_64, linux-x86_64.
    char kind[UPDATE_MAX_KIND_BYTES];          // dmg, exe, msi, appimage, deb, rpm, flatpak.
    uint64_t size;
    uint8_t sha256[UPDATE_SHA256_BYTES];
    char url[UPDATE_MAX_URL_BYTES];            // https:// only.
} UpdateArtifact;

typedef struct {
    char channel[UPDATE_MAX_CHANNEL_BYTES];
    UpdateVersion version;
    uint64_t sequence;  // Strictly increasing across every release of a channel.
    int64_t released_unix;
    int64_t expires_unix;
    char notes[UPDATE_MAX_NOTES_BYTES];
    UpdateArtifact artifacts[UPDATE_MAX_ARTIFACTS];
    uint32_t artifact_count;
    uint8_t key_id[UPDATE_KEY_ID_BYTES];  // Which pinned key signed it.
} UpdateManifest;

// What the running client is and has seen.
typedef struct {
    const char *channel;       // e.g. "stable".
    UpdateVersion current;     // The running version.
    uint64_t min_sequence;     // Highest sequence accepted before (0 = none yet).
    int64_t now_unix;
    const char *platform;      // This build's platform id.
    const char *const *kinds;  // Acceptable artifact kinds, most preferred first.
    size_t kind_count;
} UpdatePolicy;

typedef enum {
    UPDATE_VERDICT_AVAILABLE,     // Newer and acceptable: *out_artifact is set.
    UPDATE_VERDICT_UP_TO_DATE,    // Same or older version (not an attack by itself).
    UPDATE_VERDICT_ROLLBACK,      // Sequence below one already accepted: refused.
    UPDATE_VERDICT_EXPIRED,       // Past "expires" (a frozen, replayed manifest).
    UPDATE_VERDICT_WRONG_CHANNEL,
    UPDATE_VERDICT_NO_ARTIFACT,   // Nothing for this platform / package kind.
} UpdateVerdict;

// The first UPDATE_KEY_ID_BYTES of BLAKE2b-256(public key): names a key in
// a manifest so release keys can be rotated with two of them pinned.
void update_key_id(const uint8_t public_key[UPDATE_PUBLIC_KEY_BYTES], uint8_t out_id[UPDATE_KEY_ID_BYTES]);

bool update_version_parse(StrSlice text, UpdateVersion *out);
// <0, 0, >0 like strcmp.
int update_version_compare(UpdateVersion a, UpdateVersion b);

// Steps 1 and 2 above. ERR_TOO_LARGE, ERR_CRYPTO (no pinned key matches or
// the signature is wrong) or ERR_MALFORMED_PACKET. *out is untouched on
// failure.
ErrCode update_manifest_verify(ByteSlice raw, const UpdateKey *keys, size_t key_count, UpdateManifest *out);

// Step 3. Pure.
UpdateVerdict update_manifest_evaluate(const UpdateManifest *manifest, const UpdatePolicy *policy,
                                       const UpdateArtifact **out_artifact);

// For tools/clack_release.c and tests: appends "sig <id> <signature>\n" to
// `body` (which must end with '\n') signed with an Ed25519 secret key.
// *out_len is the signed manifest's length.
ErrCode update_manifest_sign(StrSlice body, const uint8_t secret_key[UPDATE_SECRET_KEY_BYTES], char *out,
                             size_t out_cap, size_t *out_len);

// Release keypair for tools/clack_release.c. A NULL seed draws a random
// one; tests pass a fixed 32-byte seed for reproducible keys.
ErrCode update_keypair(const uint8_t *seed32, uint8_t out_public[UPDATE_PUBLIC_KEY_BYTES],
                       uint8_t out_secret[UPDATE_SECRET_KEY_BYTES]);

// Lowercase hex helpers shared with the tool and the updater.
void update_hex_encode(const uint8_t *bytes, size_t len, char *out);  // out: 2 * len + 1.
bool update_hex_decode(StrSlice hex, uint8_t *out, size_t out_len);

#endif
