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
2. **(Optional, costs money: not used by this project) OS code-signing secrets.** Clack stays free to publish, so official builds have no paid certificate, `preflight.sh` warns about it, and users approve the first launch by hand (steps in the README). A fork that has certificates sets:
   - **macOS:** `MACOS_CERT_P12`, `MACOS_CERT_PASSWORD`, `MACOS_SIGN_IDENTITY`, `APPLE_ID`, `APPLE_TEAM_ID`, `APPLE_APP_PASSWORD`
   - **Windows:** `WIN_CERT_PFX` (base64), `WIN_CERT_PASSWORD`

---

## 2. Prepare the Release Commit

1. Bump `project(clack VERSION X.Y.Z LANGUAGES C)` in [`CMakeLists.txt`](../CMakeLists.txt) (`server/hub/version.h` inherits `CLACK_VERSION_STRING` automatically).
2. Add `<release version="X.Y.Z" date="YYYY-MM-DD"/>` at the top of `<releases>` in [`dev.clack.Clack.metainfo.xml`](../deploy/flatpak/dev.clack.Clack.metainfo.xml).
3. Run the full debug build and test suite under ASan/UBSan:
   ```sh
   cmake --build build/debug
   ctest --test-dir build/debug --output-on-failure -j8
   ```
4. Check the tag before you create it. Errors stop the release in CI too; warnings list the signing setup that is missing:
   ```sh
   tools/package/preflight.sh vX.Y.Z
   ```
5. Commit, push to `main` and wait for a green CI run.

---

## 3. Tag & Let CI Build and Verify

```sh
git tag -a vX.Y.Z -m "Clack vX.Y.Z"
git push origin vX.Y.Z
```

CI builds every package, installs each on a clean machine (`tools/package/verify-*`), and only if all of them work creates a **draft** release with:

- `Clack-X.Y.Z-macos-arm64.dmg`
- `Clack-X.Y.Z-windows-x86_64-setup.exe`, `.msi`, `.zip`
- `Clack-X.Y.Z-{x86_64,aarch64}.AppImage`, `clack_X.Y.Z_{amd64,arm64}.deb`, `clack-X.Y.Z-1.fc44.x86_64.rpm`
- `clack-server-X.Y.Z-linux-{x86_64,arm64}.tar.gz`, `clack-server_X.Y.Z_{amd64,arm64}.deb`, `clack-server-X.Y.Z-1.{x86_64,aarch64}.rpm` and `install-vps.sh`
- `SHA256SUMS`
- `clack-package-managers.tar.gz` (filled-in Homebrew, Winget, Scoop, AUR and Flathub files)
- `clack-update-stable.body` (unsigned update manifest)

---

## 4. Sign the Update Manifest Offline & Publish

1. Download `clack-update-stable.body` from the draft to the offline machine.
2. Sign and verify it:
   ```sh
   ./build/release/clack_release sign release-key.hex clack-update-stable.body clack-update-stable.txt
   ./build/release/clack_release verify <CLACK_RELEASE_PUBKEYS> clack-update-stable.txt
   ```
3. Upload `clack-update-stable.txt` to the draft, then **publish** it. Without this file the updater finds nothing.
4. Open [https://gnatal.github.io/Clack/#download](https://gnatal.github.io/Clack/#download) and check that the buttons link to `vX.Y.Z` files.
5. Publishing starts the **Server image** workflow, which pushes `ghcr.io/gnatal/clack-server:vX.Y.Z` and `:latest` (amd64 and arm64). **First release only:** GitHub creates the package as private. Open it under your profile → **Packages → clack-server → Package settings** and change its visibility to public, or `docker compose pull` fails for everyone else.
6. On a scratch VPS (or VM), run the [5-minute guide](self_hosting.md#deploy-on-a-vps-in-5-minutes) once.

---

## 5. Package Managers (After Publishing)

The files below come from `clack-package-managers.tar.gz`. They link to the published release, so submit them only once it is public.

| Where | What to do |
| :--- | :--- |
| **Homebrew** | Copy `homebrew/Casks/clack.rb` to the tap repository (`gnatal/homebrew-tap`) and push. |
| **Winget** | On Windows: `winget validate winget\manifests\g\gnatal\Clack\X.Y.Z`, then open a pull request to `microsoft/winget-pkgs` with that folder. |
| **Scoop** | Copy `scoop/bucket/clack.json` to the bucket repository (for example `gnatal/scoop-bucket`). Later versions can use its `autoupdate`. |
| **AUR** | Copy `aur/PKGBUILD` and `aur/.SRCINFO` to `ssh://aur@aur.archlinux.org/clack-bin.git`, run `makepkg -si` once, then push. |
| **Flathub** | First time: open a pull request to `flathub/flathub` (branch `new-pr`) with `flathub/dev.clack.Clack.yml`. Later: update that file in `flathub/dev.clack.Clack`. |

**Before the first Flathub submission:** Flathub accepts the ID `dev.clack.Clack` only from whoever controls the domain `clack.dev`. Otherwise the ID must become `io.github.gnatal.Clack`, which also renames the desktop file, icon and metainfo.
