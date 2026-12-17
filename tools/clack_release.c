// Part 22: release-signing tool for the auto-updater manifest.
//
//   clack_release keygen <secret-key-file>
//       Writes a new Ed25519 secret key (0600, hex) and prints its public
//       key. Pin the public key with -DCLACK_RELEASE_PUBKEYS=<hex>. Keep the
//       secret key offline (hardware token or an air-gapped machine).
//   clack_release artifact <platform> <kind> <file> <https-url>
//       Prints the manifest "artifact" line for a built installer.
//   clack_release sign <secret-key-file> <body-file> <out-file>
//       Appends the "sig" line to a manifest body.
//   clack_release verify <public-key-hex> <manifest-file>
//       Checks a signed manifest the way the client does.
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "crypto/crypto.h"
#include "crypto/update_manifest.h"
#include "platform/plat_fs.h"

#define RELEASE_MAX_ARTIFACT_READ (64u * 1024u)

static int release_usage(void) {
    fprintf(stderr,
            "usage:\n"
            "  clack_release keygen <secret-key-file>\n"
            "  clack_release artifact <platform> <kind> <file> <https-url>\n"
            "  clack_release sign <secret-key-file> <body-file> <out-file>\n"
            "  clack_release verify <public-key-hex> <manifest-file>\n");
    return 2;
}

// Reads at most cap bytes; false if the file is larger.
static bool release_read_file(const char *path, char *out, size_t cap, size_t *out_len) {
    FILE *f = plat_fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    size_t n = fread(out, 1, cap, f);
    bool is_whole = n < cap || fgetc(f) == EOF;
    fclose(f);
    *out_len = n;
    return is_whole;
}

static bool release_write_private(const char *path, const char *data, size_t len) {
    int fd = plat_open(path, O_WRONLY | O_CREAT | O_EXCL | PLAT_O_NOFOLLOW | PLAT_O_CLOEXEC,
                       PLAT_MODE_PRIVATE_FILE);
    if (fd < 0) {
        return false;
    }
    bool is_ok = plat_write(fd, data, len) == (ssize_t)len && plat_fsync(fd) == 0;
    plat_close(fd);
    return is_ok;
}

static bool release_load_secret(const char *path, uint8_t sk[UPDATE_SECRET_KEY_BYTES]) {
    char hex[UPDATE_SECRET_KEY_BYTES * 2u + 2u] = {0};
    size_t len = 0;
    if (!release_read_file(path, hex, sizeof(hex), &len)) {
        return false;
    }
    if (len > 0 && hex[len - 1u] == '\n') {
        len--;
    }
    bool is_ok = update_hex_decode(str_make(hex, len), sk, UPDATE_SECRET_KEY_BYTES);
    crypto_wipe(hex, sizeof(hex));
    return is_ok;
}

static int release_keygen(const char *secret_path) {
    uint8_t pk[UPDATE_PUBLIC_KEY_BYTES];
    uint8_t sk[UPDATE_SECRET_KEY_BYTES];
    if (update_keypair(NULL, pk, sk) != ERR_OK) {
        return 1;
    }
    char sk_hex[UPDATE_SECRET_KEY_BYTES * 2u + 2u];
    update_hex_encode(sk, sizeof(sk), sk_hex);
    size_t len = strlen(sk_hex);
    sk_hex[len] = '\n';
    bool is_ok = release_write_private(secret_path, sk_hex, len + 1u);
    crypto_wipe(sk_hex, sizeof(sk_hex));
    crypto_wipe(sk, sizeof(sk));
    if (!is_ok) {
        fprintf(stderr, "cannot create %s (it must not exist yet)\n", secret_path);
        return 1;
    }
    char pk_hex[UPDATE_PUBLIC_KEY_BYTES * 2u + 1u];
    update_hex_encode(pk, sizeof(pk), pk_hex);
    printf("%s\n", pk_hex);
    return 0;
}

static int release_artifact(const char *platform, const char *kind, const char *path, const char *url) {
    FILE *f = plat_fopen(path, "rb");
    CryptoSha256 *hash = NULL;
    if (f == NULL || crypto_sha256_create(&hash) != ERR_OK) {
        if (f != NULL) {
            fclose(f);
        }
        fprintf(stderr, "cannot read %s\n", path);
        return 1;
    }
    static uint8_t buf[RELEASE_MAX_ARTIFACT_READ];
    uint64_t size = 0;
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        crypto_sha256_update(hash, bytes_make(buf, n));
        size += n;
    }
    fclose(f);
    uint8_t digest[UPDATE_SHA256_BYTES];
    crypto_sha256_final(hash, digest);
    crypto_sha256_destroy(&hash);
    char hex[UPDATE_SHA256_BYTES * 2u + 1u];
    update_hex_encode(digest, sizeof(digest), hex);
    printf("artifact %s %s %llu %s %s\n", platform, kind, (unsigned long long)size, hex, url);
    return 0;
}

static int release_sign(const char *secret_path, const char *body_path, const char *out_path) {
    uint8_t sk[UPDATE_SECRET_KEY_BYTES];
    static char body[UPDATE_MAX_MANIFEST_BYTES];
    static char out[UPDATE_MAX_MANIFEST_BYTES + 1u];
    size_t body_len = 0;
    size_t out_len = 0;
    if (!release_load_secret(secret_path, sk)) {
        fprintf(stderr, "cannot load secret key %s\n", secret_path);
        return 1;
    }
    bool is_ok = release_read_file(body_path, body, sizeof(body), &body_len) &&
                 update_manifest_sign(str_make(body, body_len), sk, out, sizeof(out), &out_len) == ERR_OK;
    crypto_wipe(sk, sizeof(sk));
    if (!is_ok) {
        fprintf(stderr, "cannot sign %s (must end with a newline and fit %u bytes)\n", body_path,
                UPDATE_MAX_MANIFEST_BYTES);
        return 1;
    }
    (void)plat_unlink(out_path);
    if (!release_write_private(out_path, out, out_len)) {
        fprintf(stderr, "cannot write %s\n", out_path);
        return 1;
    }
    return 0;
}

static int release_verify(const char *pk_hex, const char *manifest_path) {
    UpdateKey key = {0};
    static char raw[UPDATE_MAX_MANIFEST_BYTES + 1u];
    size_t len = 0;
    if (!update_hex_decode(str_from_cstr(pk_hex), key.public_key, sizeof(key.public_key)) ||
        !release_read_file(manifest_path, raw, sizeof(raw), &len)) {
        return release_usage();
    }
    static UpdateManifest manifest;
    ErrCode err = update_manifest_verify(bytes_make((const uint8_t *)raw, len), &key, 1, &manifest);
    if (err != ERR_OK) {
        fprintf(stderr, "REJECTED: %s\n", err_str(err));
        return 1;
    }
    printf("OK %s %u.%u.%u sequence %llu, %u artifact(s)\n", manifest.channel, manifest.version.major,
           manifest.version.minor, manifest.version.patch, (unsigned long long)manifest.sequence,
           manifest.artifact_count);
    return 0;
}

int main(int argc, char **argv) {
    if (crypto_init() != ERR_OK || argc < 2) {
        return release_usage();
    }
    const char *cmd = argv[1];
    if (strcmp(cmd, "keygen") == 0 && argc == 3) {
        return release_keygen(argv[2]);
    }
    if (strcmp(cmd, "artifact") == 0 && argc == 6) {
        return release_artifact(argv[2], argv[3], argv[4], argv[5]);
    }
    if (strcmp(cmd, "sign") == 0 && argc == 5) {
        return release_sign(argv[2], argv[3], argv[4]);
    }
    if (strcmp(cmd, "verify") == 0 && argc == 4) {
        return release_verify(argv[2], argv[3]);
    }
    return release_usage();
}
