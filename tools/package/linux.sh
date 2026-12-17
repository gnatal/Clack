#!/usr/bin/env bash
# Builds the Linux release artifacts from a Release build (Debian trixie):
#   dist/clack_<version>_<arch>.deb       (client + server, apt resolves libs)
#   dist/Clack-<version>-<arch>.AppImage  (client only, libraries bundled)
# The .rpm (tools/package/rpm.sh) and Flatpak (deploy/flatpak/) are built
# on Fedora and by flatpak-builder: their library names differ from Debian's.
#
#   tools/package/linux.sh <build-dir> <version>
#
# The AppImage step downloads linuxdeploy; set SKIP_APPIMAGE=1 to skip it.
set -euo pipefail

build_dir="$(cd "${1:?usage: linux.sh <build-dir> <version>}" && pwd)"
version="${2:?usage: linux.sh <build-dir> <version>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
dist="${root}/dist"
stage="$(mktemp -d)"
trap 'rm -rf "${stage}"' EXIT
mkdir -p "${dist}"

deb_arch="$(dpkg --print-architecture)"
machine="$(uname -m)"

# --- .deb -------------------------------------------------------------------
pkg="${stage}/deb"
install -Dm755 "${build_dir}/clack" "${pkg}/usr/bin/clack"
install -Dm755 "${build_dir}/clack_server" "${pkg}/usr/bin/clack_server"
# The packaged entry runs /usr/bin/clack; the URL handler passes one link.
sed 's|^Exec=.*|Exec=/usr/bin/clack --url-handler %u|' "${root}/deploy/url-scheme/clack.desktop" \
    | grep -v '^#' > "${stage}/clack.desktop"
install -Dm644 "${stage}/clack.desktop" "${pkg}/usr/share/applications/clack.desktop"
install -Dm644 "${root}/LICENSE" "${pkg}/usr/share/doc/clack/copyright"
# Part 22: UI translations (found from /usr/bin as ../share/clack/locales).
mkdir -p "${pkg}/usr/share/clack"
cp -R "${root}/locales" "${pkg}/usr/share/clack/locales"

# dpkg-shlibdeps would need a debian/ tree; the runtime set is small and
# pinned to trixie's sonames through the -dev packages CI builds against.
mkdir -p "${pkg}/DEBIAN"
cat > "${pkg}/DEBIAN/control" <<CONTROL
Package: clack
Version: ${version}
Architecture: ${deb_arch}
Maintainer: Clack maintainers <noreply@clack.invalid>
Depends: libsdl3-0, libsdl3-ttf0, libsqlite3-0, libsodium23, libssl3t64, libopus0, libavcodec61, libavformat61, libavutil59, libswscale8, libswresample5, libsecret-1-0
Recommends: fonts-noto-core, fonts-noto-color-emoji, gnome-keyring | kwalletmanager, libnotify-bin
Section: net
Priority: optional
Description: Lightweight native chat client and hub server
 Native C11 chat client (SDL3) with end-to-end encryption, plus the
 self-hosted clack_server hub.
CONTROL
cat > "${pkg}/DEBIAN/postinst" <<'POSTINST'
#!/bin/sh
set -e
if command -v update-desktop-database > /dev/null 2>&1; then
    update-desktop-database -q /usr/share/applications || true
fi
POSTINST
chmod 755 "${pkg}/DEBIAN/postinst"
deb="${dist}/clack_${version}_${deb_arch}.deb"
dpkg-deb --root-owner-group --build "${pkg}" "${deb}"
echo "${deb}"

# --- AppImage ---------------------------------------------------------------
if [ "${SKIP_APPIMAGE:-0}" = "1" ]; then
    exit 0
fi
tool="${stage}/linuxdeploy-${machine}.AppImage"
curl -fsSL -o "${tool}" \
    "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-${machine}.AppImage"
chmod +x "${tool}"
appdir="${stage}/AppDir"
install -Dm755 "${build_dir}/clack" "${appdir}/usr/bin/clack"
mkdir -p "${appdir}/usr/share/clack"
cp -R "${root}/locales" "${appdir}/usr/share/clack/locales"
# Part 22: FFmpeg is dlopen()ed on first use, so linuxdeploy cannot see it
# through clack's DT_NEEDED: name the exact sonames it was built against.
ff_args=()
for lib in avcodec avformat avutil swscale swresample; do
    major="$(pkg-config --modversion "lib${lib}" | cut -d. -f1)"
    ff_args+=(--library "$(pkg-config --variable=libdir "lib${lib}")/lib${lib}.so.${major}")
done
sed 's|^Exec=.*|Exec=clack --url-handler %u|' "${root}/deploy/url-scheme/clack.desktop" \
    | grep -v '^#' > "${stage}/appimage.desktop"
printf 'Icon=clack\n' >> "${stage}/appimage.desktop"
# Placeholder icon (a 1x1 PNG) until the project ships artwork.
printf '\x89PNG\r\n\x1a\n\0\0\0\rIHDR\0\0\0\x01\0\0\0\x01\x08\x06\0\0\0\x1f\x15\xc4\x89\0\0\0\rIDATx\x9cc\xf8\x0f\x04\0\x09\xfb\x03\xfd\xe3U\xf2\x9c\0\0\0\0IEND\xaeB`\x82' \
    > "${stage}/clack.png"
(
    cd "${stage}"
    APPIMAGE_EXTRACT_AND_RUN=1 OUTPUT="${dist}/Clack-${version}-${machine}.AppImage" \
        "${tool}" --appdir "${appdir}" --desktop-file "${stage}/appimage.desktop" "${ff_args[@]}" \
        --icon-file "${stage}/clack.png" --output appimage
)
echo "${dist}/Clack-${version}-${machine}.AppImage"
