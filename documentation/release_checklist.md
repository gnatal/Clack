# Clack Release Checklist

Step-by-step runbook for cutting a signed desktop + server release and publishing the Ed25519-signed update manifest. See [`packaging_and_updates.md`](packaging_and_updates.md) for the full design.

---

## 1. One-Time Setup (Before the First Release)

1. **Generate the offline Ed25519 update signing keypair** on an offline machine:
   ```sh
   cmake --preset release && cmake --build --preset release --target clack_release
   ./build/release/clack_release keygen release-key.hex
   ```
   - Keep `release-key.hex` offline (never commit it or upload it to CI).
   - Add the printed 64-char public key hex to GitHub → **Settings → Secrets and variables → Actions → Variables → `CLACK_RELEASE_PUBKEYS`**.
2. **(Optional, recommended) Configure OS code-signing secrets** in GitHub Actions so macOS Gatekeeper and Windows SmartScreen do not warn users:
   - **macOS:** `MACOS_CERT_P12`, `MACOS_CERT_PASSWORD`, `MACOS_SIGN_IDENTITY`, `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD`
   - **Windows:** `WIN_CERT_PFX` (base64), `WIN_CERT_PASSWORD`

---

## 2. Prepare the Release Commit

1. Bump `project(clack VERSION X.Y.Z LANGUAGES C)` in [`CMakeLists.txt`](../CMakeLists.txt) (`server/hub/version.h` inherits `CLACK_VERSION_STRING` automatically).
2. Run the full debug build and test suite under ASan/UBSan:
   ```sh
   cmake --build --preset debug
   ctest --preset debug --output-on-failure -j8
   ```
3. Commit and push to `main`.

---

## 3. Tag & Let CI Build All Installers

```sh
git tag -a vX.Y.Z -m "Clack vX.Y.Z"
git push origin vX.Y.Z
```

`.github/workflows/ci.yml` automatically builds and attaches to the GitHub Release:
- `Clack-X.Y.Z-macos-arm64.dmg`
- `Clack-X.Y.Z-windows-x86_64-setup.exe`, `.msi`, `.zip`
- `Clack-X.Y.Z-x86_64.AppImage`, `clack_X.Y.Z_amd64.deb`, `clack-X.Y.Z-1.x86_64.rpm`
- `clack-update-stable.body` (unsigned manifest body with sizes & SHA-256 hashes)

---

## 4. Sign the Update Manifest Offline & Publish

1. Download `clack-update-stable.body` from the GitHub Release to the offline machine.
2. Sign and verify it:
   ```sh
   ./build/release/clack_release sign release-key.hex clack-update-stable.body clack-update-stable.txt
   ./build/release/clack_release verify <CLACK_RELEASE_PUBKEYS> clack-update-stable.txt
   ```
3. Upload `clack-update-stable.txt` to the GitHub Release.

---

## 5. Post-Release Verification & Package Managers

1. Open [https://gnatal.github.io/Clack/#download](https://gnatal.github.io/Clack/#download) and verify the OS-detected download button and direct asset links resolve to `vX.Y.Z`.
2. Smoke-test each installer on a clean machine/VM (macOS `.dmg`, Windows `.exe`/`.msi`, Linux `.AppImage`/`.deb`/`.rpm`).
3. Update `version` and `sha256` in [`tools/package/clack.rb`](../tools/package/clack.rb) (and push to your Homebrew tap `Casks/clack.rb`).
