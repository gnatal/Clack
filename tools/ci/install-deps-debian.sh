#!/bin/sh
# Build dependencies for the Clack desktop client and clack_server on
# Debian 13 (trixie) or newer, and Ubuntu 25.04 or newer: the first releases
# that package SDL3 and SDL3_ttf. Used by CI and by the Linux dev container.
#
#   sudo tools/ci/install-deps-debian.sh
set -eu

export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build pkg-config git ca-certificates curl file \
    libsdl3-dev libsdl3-ttf-dev \
    libsqlite3-dev libsodium-dev libssl-dev libpng-dev libopus-dev libxml2-dev \
    libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev \
    libsecret-1-dev libpipewire-0.3-dev \
    fonts-noto-core fonts-noto-color-emoji fontconfig \
    dbus-daemon dbus-x11 gnome-keyring \
    pipewire pipewire-bin wireplumber \
    sway wtype
