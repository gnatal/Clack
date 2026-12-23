# Packaging, Signing and Auto-Updates (Part 22)

This page covers how Clack's installers are built and signed, the format of the signed update manifest, how the client verifies an update before anything touches disk, and how to run your own update mirror.

## 1. Installers

Official builds use no paid certificates: the macOS app is ad-hoc signed and the Windows files are unsigned. The "Signing" column for those two is what the scripts do when a certificate is configured.

| OS | Artifacts | Script | Signing |
| :--- | :--- | :--- | :--- |
| macOS (arm64) | `Clack-<ver>-macos-arm64.dmg` | `tools/package/macos.sh` | Developer ID + hardened runtime + notarization + stapling |
| Windows (x86_64) | `-setup.exe` (Inno-style installer), `.msi` (WiX v5), `.zip` | `tools/package/windows.sh`, `tools/package/clack.wxs` | Authenticode (`signtool` or `osslsigncode`) with an RFC 3161 timestamp |
| Linux (x86_64, arm64) | `.AppImage`, `.deb` | `tools/package/linux.sh` | The update manifest's Ed25519 signature (below) |
| Linux (Fedora/RHEL) | `.rpm` | `tools/package/rpm.sh`, `tools/package/clack.spec` | Same |
| Linux server (x86_64, arm64) | `clack-server-<ver>-linux-<arch>.tar.gz`, `clack-server_<ver>_<arch>.deb`, `clack-server-<ver>-1.<arch>.rpm` | `tools/package/server.sh` (static musl build), `tools/package/clack-server.spec` | `SHA256SUMS` |
| Server image | `ghcr.io/gnatal/clack-server:vX.Y.Z`, `:latest` | `.github/workflows/server-image.yml`, `deploy/Dockerfile` | Registry digest |
| Linux (Flatpak) | `dev.clack.Clack` | `deploy/flatpak/dev.clack.Clack.yml` | Flathub's own signing |

Every desktop package ships the `locales/` catalogs and the FFmpeg libraries that `src/media/ff_lazy.c` loads on demand:

| Package | Where the FFmpeg libraries go |
| :--- | :--- |
| macOS bundle | `Contents/libs` |
| Windows | Next to `clack.exe` |
| AppImage | `--library` |
| `.deb`, `.rpm` | Declared as package dependencies |
| Flatpak | In the freedesktop runtime (its `codecs-extra` extension adds H.264) |

### Oldest systems each package runs on

| Package | Needs | Why |
| :--- | :--- | :--- |
| `.dmg` | The macOS of the CI runner (15) | Homebrew's libraries target the system they were built on; `macos.sh` writes the real minimum into `Info.plist` |
| `.AppImage` | glibc 2.39 (Ubuntu 24.04, Fedora 40) | Built on Debian 13 |
| `.deb` | Debian 13, or an Ubuntu with SDL3 and FFmpeg 7 (`libavcodec61`) | Fixed library versions in `Depends` |
| `.rpm` | The Fedora release it was built on (44) | Library sonames |

### Verification

`clack --self-check` reports whether the installed translations and FFmpeg load. The app starts without either, so launching it is not enough to catch a broken package. The scripts below install an artifact, run the self-check, draw the welcome screen and (for packages with the hub) run `tools/ci/smoke.sh`:

| Script | Checks |
| :--- | :--- |
| `tools/package/verify-linux.sh <artifact>` | `.deb`, `.rpm` or `.AppImage`, as root in a clean container |
| `tools/package/verify-server.sh <artifact>` | Server `.deb`, `.rpm` or `.tar.gz`: `/healthz` with the shipped configuration, the first invite, and backup rotation. CI runs it on every push |
| `tools/package/verify-macos.sh <dmg>` | Also that nothing links outside the bundle, the declared minimum macOS and, with `CLACK_VERIFY_SIGNED=1`, notarization |
| `tools/package/verify-windows.ps1 -Dist dist -Version <v>` | `.zip`, `-setup.exe` and `.msi`, including `clack://` registration and uninstall |

CI runs all of them for a tag before it drafts the release.

### Signing secrets (CI)

The release job in `.github/workflows/ci.yml` signs only when its secrets exist. A fork without them still builds, but produces unsigned artifacts (ad-hoc on macOS).

| Secret / variable | Used for |
| :--- | :--- |
| `MACOS_CERT_P12` (base64), `MACOS_CERT_PASSWORD`, `MACOS_SIGN_IDENTITY` | Developer ID Application certificate and its name (`apple-actions/import-codesign-certs`) |
| `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD` | `notarytool store-credentials` → `CLACK_NOTARY_PROFILE` |
| `WIN_CERT_PFX` (base64), `WIN_CERT_PASSWORD` | Authenticode PFX → `CLACK_WIN_SIGN_PFX` |
| `vars.CLACK_RELEASE_PUBKEYS` | Public update keys compiled into the client (not secret) |

The macOS script signs from the inside out: libraries, then the executable with an entitlements file (camera and microphone only), then the bundle, then the `.dmg`. It then runs `notarytool submit --wait`, `stapler staple` and `spctl --assess`. The Windows script signs every `.exe` and `.dll` before packing, then signs the installer and the MSI.

## 2. The update manifest

A release publishes `clack-update-stable.txt`, a small signed text file (at most 16 KiB):

```text
clack-update 1
channel stable
version 0.2.0
sequence 42
released 1765929600
expires 1773705600
artifact macos-arm64 dmg 31457280 9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08 https://github.com/gnatal/Clack/releases/download/v0.2.0/Clack-0.2.0-macos-arm64.dmg
artifact windows-x86_64 exe 28311552 <sha256> https://…/Clack-0.2.0-windows-x86_64-setup.exe
notes Clack 0.2.0
sig 3a6f0c2d9e81b4c7 <128 hex: Ed25519 signature>
```

- The signature covers **every byte before the `sig` line**: the URLs, sizes and hashes included, so a mirror cannot redirect a download or swap a file.
- `sig` names the key by its 8-byte BLAKE2b ID. Up to 4 public keys can be pinned at once, so a key can be rotated without a flag day.
- The parser is strict: unknown or repeated keys, upper-case hex, non-`https` URLs, sizes over 1 GiB, more than 16 artifacts and control characters are refused (`src/crypto/update_manifest.c`).

### The client's checks, in order

1. The body is fetched over HTTPS (TLS ≥ 1.2, host verified) into a 16 KiB memory buffer. Nothing is written to disk yet.
2. **Signature** against the pinned keys compiled in with `-DCLACK_RELEASE_PUBKEYS=<hex>[,<hex>…]`. A build without keys fails closed: Settings shows "Updates are not available in this build".
3. **Sequence** must be at least the highest one this install has seen (`<data>/update_state`, written atomically with mode 0600). This stops a mirror replaying an old, validly signed manifest (rollback).
4. **Expiry** must still be in the future. This stops a mirror freezing clients on an old release forever.
5. **Version** must be newer than the running one (`update_version_compare`), and **channel** must be `stable`.
6. There must be an artifact for this platform and an installer kind this build can open (`.dmg` on macOS, `.exe`/`.msi` on Windows, `.appimage` when run as an AppImage). Package-manager installs (Flatpak, `.deb`, `.rpm`) show "update available" and leave the update to the package manager.

### Download

The download goes to `<data>/updates/partial-<random>.tmp`, created with `O_EXCL`. The signed size is a hard cap: one byte more and the transfer stops. SHA-256 is computed while streaming. Only when size and hash both match is the file renamed to `<sha256>.<kind>`. Otherwise it is deleted. Clack then **opens** the verified installer with the OS (`file://` URL) and never executes it itself. The OS checks the installer's own signature (Gatekeeper or SmartScreen) on top.

Update checks are **off by default**. The switch is in Settings → About & Language. When it is on, the first check runs 30 seconds after start and then once a day.

## 3. Releasing

The release signing key never reaches CI:

```sh
# Once, on an offline machine: secret key written with mode 0600
./build/release/clack_release keygen release-key.hex     # prints the public key hex
# Put the public key in the repository variable CLACK_RELEASE_PUBKEYS.

# Each release: CI attaches clack-update-stable.body (unsigned) to the draft.
./build/release/clack_release sign release-key.hex clack-update-stable.body clack-update-stable.txt
./build/release/clack_release verify <public-key-hex> clack-update-stable.txt
# Upload clack-update-stable.txt to the draft, then publish it.
```

`tools/package/manifest.sh` writes the body: it hashes each artifact, sets a 90-day expiry and uses the workflow run number as the sequence.

## 4. Self-hosted update mirror

Air-gapped or enterprise teams can serve the same signed files from their own server:

1. Copy the release's artifacts and `clack-update-stable.txt` to any HTTPS server. If the manifest's URLs must point at the mirror, re-sign it with your own key and build Clack with that key pinned.
2. Set the URL in `prefs.json` in the client's data directory:
   ```json
   "update_url": "https://updates.internal.example/clack-update-stable.txt"
   ```
   A custom URL may resolve to a private address. The default GitHub URL may not, which is the same SSRF guard link unfurling uses.

The mirror is untrusted, like the CDN: it can withhold updates, but it cannot forge, downgrade or replay one.

## 5. Tests

- `test_update_manifest`: tampering with any byte, a redirected URL, a wrong key, a spoofed key ID, no keys, downgrade, rollback, expiry, wrong channel, no artifact, malformed bodies and the size cap.
- `test_updater`: the key list, the state file round trip, refusing a rollback against the stored sequence, a keyless build failing closed, and the download sink with a good, tampered, oversized or short file. None of these leave a partial file behind.
