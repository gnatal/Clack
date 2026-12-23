#!/usr/bin/env bash
# Packages the static clack_server for any Linux (glibc or musl):
#   dist/clack-server-<version>-linux-<x86_64|arm64>.tar.gz
#   dist/clack-server_<version>_<amd64|arm64>.deb
#   dist/clack-server-<version>-1.<x86_64|aarch64>.rpm
#
#   tools/package/server.sh <build-dir> <version>
#
# <build-dir> holds the linux-musl-static build, made on Alpine
# (tools/ci/install-deps-alpine-static.sh). Run this script on Debian with
# binutils, dpkg-dev, file and rpm installed, on the architecture of the build.
set -euo pipefail

build_dir="$(cd "${1:?usage: server.sh <build-dir> <version>}" && pwd)"
version="${2:?usage: server.sh <build-dir> <version>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
dist="${root}/dist"
stage="$(mktemp -d)"
trap 'rm -rf "${stage}"' EXIT
mkdir -p "${dist}"

case "$(uname -m)" in
    x86_64) arch=x86_64 deb_arch=amd64 rpm_arch=x86_64 ;;
    aarch64) arch=arm64 deb_arch=arm64 rpm_arch=aarch64 ;;
    *) echo "unsupported architecture: $(uname -m)" >&2; exit 2 ;;
esac

for bin in clack_server clack_export; do
    if readelf -d "${build_dir}/${bin}" | grep -q NEEDED; then
        echo "${bin} is not static: build it with the linux-musl-static preset" >&2
        exit 1
    fi
    strip -o "${stage}/${bin}" "${build_dir}/${bin}"
done

# --- Tarball: binaries plus everything in deploy/ a server needs ------------
name="clack-server-${version}-linux-${arch}"
tree="${stage}/${name}"
install -Dm755 -t "${tree}" "${stage}/clack_server" "${stage}/clack_export"
install -Dm644 -t "${tree}" "${root}/LICENSE" "${root}/documentation/self_hosting.md"
install -Dm755 -t "${tree}/deploy" "${root}/deploy/install-vps.sh" "${root}/deploy/clack-backup.sh"
install -Dm644 -t "${tree}/deploy" "${root}"/deploy/clack-{server,backup}.service "${root}/deploy/clack-backup.timer" \
    "${root}/deploy/clack-server.toml.example" "${root}/deploy/docker-compose.yml" "${root}/deploy/Caddyfile" \
    "${root}/deploy/.env.example"
cp -R "${root}/deploy/monitoring" "${tree}/deploy/monitoring"
tar -C "${stage}" --owner=0 --group=0 --numeric-owner -czf "${dist}/${name}.tar.gz" "${name}"
echo "${dist}/${name}.tar.gz"

# --- The file tree the .deb and the .rpm share -------------------------------
pkg="${stage}/pkg"
install -Dm755 -t "${pkg}/usr/bin" "${stage}/clack_server" "${stage}/clack_export"
install -Dm755 "${root}/deploy/clack-backup.sh" "${pkg}/usr/lib/clack/clack-backup.sh"
install -Dm644 -t "${pkg}/usr/lib/systemd/system" "${root}/deploy/clack-backup.timer"
for unit in clack-server.service clack-backup.service; do
    sed -e '/^#   install /d' -e 's|/usr/local/bin/|/usr/bin/|g' -e 's|/usr/local/lib/clack/|/usr/lib/clack/|g' \
        "${root}/deploy/${unit}" > "${stage}/${unit}"
    install -Dm644 -t "${pkg}/usr/lib/systemd/system" "${stage}/${unit}"
done
install -Dm644 "${root}/deploy/clack-server.toml.example" "${pkg}/etc/clack/clack-server.toml"
install -Dm644 -t "${pkg}/usr/share/doc/clack" "${root}/documentation/self_hosting.md"

# --- .deb --------------------------------------------------------------------
deb_tree="${stage}/deb"
cp -R "${pkg}" "${deb_tree}"
install -Dm644 "${root}/LICENSE" "${deb_tree}/usr/share/doc/clack-server/copyright"
mkdir -p "${deb_tree}/DEBIAN"
echo /etc/clack/clack-server.toml > "${deb_tree}/DEBIAN/conffiles"
cat > "${deb_tree}/DEBIAN/control" <<CONTROL
Package: clack-server
Version: ${version}
Architecture: ${deb_arch}
Maintainer: Clack maintainers <noreply@clack.invalid>
Conflicts: clack
Section: net
Priority: optional
Homepage: https://github.com/gnatal/Clack
Description: Self-hosted hub server for the Clack chat client
 One static binary with TLS 1.3, SQLite storage and end-to-end encrypted
 messages it cannot read. The clack package already contains the server.
CONTROL
install -m755 "${root}/tools/package/server-postinst.sh" "${deb_tree}/DEBIAN/postinst"
install -m755 "${root}/tools/package/server-prerm.sh" "${deb_tree}/DEBIAN/prerm"
deb="${dist}/clack-server_${version}_${deb_arch}.deb"
dpkg-deb --root-owner-group --build "${deb_tree}" "${deb}" > /dev/null
echo "${deb}"

# --- .rpm --------------------------------------------------------------------
rpmbuild -bb --quiet --target "${rpm_arch}" "${root}/tools/package/clack-server.spec" \
    --define "_topdir ${stage}/rpm" --define "clack_version ${version}" \
    --define "clack_tree ${pkg}" --define "clack_root ${root}"
find "${stage}/rpm/RPMS" -name '*.rpm' -exec cp {} "${dist}/" \;
ls "${dist}/clack-server-${version}-1.${rpm_arch}.rpm"
