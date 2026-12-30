#!/bin/sh
# Build dependencies for the static clack_server on stock Alpine:
#
#   sh tools/ci/install-deps-alpine-static.sh
#   cmake --preset linux-musl-static -G Ninja && cmake --build --preset linux-musl-static
set -eu

apk add --no-cache \
    build-base cmake samurai pkgconf \
    sqlite-dev sqlite-static libsodium-dev libsodium-static \
    openssl-dev openssl-libs-static libpng-dev libpng-static zlib-static \
    libxml2-dev libxml2-static xz-static
