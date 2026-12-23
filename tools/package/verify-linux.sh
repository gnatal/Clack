#!/usr/bin/env bash
# Installs one release artifact on this machine and checks that it works.
# Meant for a clean container or VM (it installs packages, so run as root):
#
#   docker run --rm -v "$PWD:/src" -w /src debian:trixie \
#       bash tools/package/verify-linux.sh dist/clack_<version>_amd64.deb
#
# Takes a .deb (Debian/Ubuntu), an .rpm (Fedora) or an .AppImage (either).
set -euo pipefail

artifact="$(realpath "${1:?usage: verify-linux.sh <artifact>}")"
root="$(cd "$(dirname "$0")/../.." && pwd)"
work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT
export DEBIAN_FRONTEND=noninteractive

install_debian() {  # <package>...
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends curl xvfb xauth desktop-file-utils fonts-dejavu-core "$@"
}

install_fedora() {  # <package>...
    dnf install -y -q curl xorg-x11-server-Xvfb xorg-x11-xauth desktop-file-utils dejavu-sans-fonts procps-ng "$@"
}

client=/usr/bin/clack
echo "== install"
case "${artifact}" in
    *.deb) install_debian "${artifact}" ;;
    *.rpm) install_fedora "${artifact}" ;;
    *.AppImage)
        # The libraries every desktop has and AppImages must not bundle
        # (the AppImage excludelist); containers lack them.
        if command -v apt-get > /dev/null; then
            install_debian libfontconfig1 libfreetype6 libharfbuzz0b libfribidi0 libx11-6 libgl1 libegl1 \
                libdrm2 libasound2t64 libthai0 libpipewire-0.3-0t64
        else
            install_fedora fontconfig freetype harfbuzz fribidi libX11 mesa-libGL mesa-libEGL libdrm alsa-lib libthai pipewire-libs
        fi
        # Containers have no FUSE to mount the image with.
        export APPIMAGE_EXTRACT_AND_RUN=1
        client="${work}/clack.AppImage"
        cp "${artifact}" "${client}"
        chmod +x "${client}"
        ;;
    *) echo "unknown artifact type: ${artifact}" >&2; exit 2 ;;
esac > "${work}/install.log" 2>&1 || { tail -n 30 "${work}/install.log"; exit 1; }

echo "== self-check (translations and FFmpeg found where the package put them)"
"${client}" --self-check

if [ "${client}" = /usr/bin/clack ]; then
    echo "== desktop entry and icon"
    desktop-file-validate /usr/share/applications/clack.desktop
    test -s /usr/share/icons/hicolor/256x256/apps/clack.png
    bash "${root}/tools/ci/smoke.sh" /usr/bin
fi

echo "== first launch draws the welcome screen"
SDL_RENDER_DRIVER=software xvfb-run -a -s "-screen 0 1280x800x24" \
    timeout 40 "${client}" --no-keychain --data-dir "${work}/data" --screenshot "${work}/shot.bmp" \
    > "${work}/launch.log" 2>&1 || { tail -n 30 "${work}/launch.log"; exit 1; }
test -s "${work}/shot.bmp"
if [ -n "${CLACK_VERIFY_SHOT:-}" ]; then
    cp "${work}/shot.bmp" "${CLACK_VERIFY_SHOT}"
fi
echo "verify: $(basename "${artifact}") ok"
