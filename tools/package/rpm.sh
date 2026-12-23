#!/usr/bin/env bash
# Part 22: builds dist/clack-<version>-1.<arch>.rpm from a Release build made
# on Fedora (library sonames differ from Debian's, so build there):
#
#   dnf install rpm-build   # plus the build dependencies
#   tools/package/rpm.sh <build-dir> <version>
#
# rpmbuild derives Requires from clack's ELF dependencies; FFmpeg is
# dlopen()ed (src/media/ff_lazy.c), so its sonames are added by hand.
set -euo pipefail

build_dir="$(cd "${1:?usage: rpm.sh <build-dir> <version>}" && pwd)"
version="${2:?usage: rpm.sh <build-dir> <version>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
dist="${root}/dist"
top="$(mktemp -d)"
trap 'rm -rf "${top}"' EXIT
mkdir -p "${dist}" "${top}/SOURCES"

ff_requires=""
for lib in avcodec avformat avutil swscale swresample; do
    major="$(pkg-config --modversion "lib${lib}" | cut -d. -f1)"
    ff_requires="${ff_requires} lib${lib}.so.${major}()(64bit)"
done

cp "${build_dir}/clack" "${build_dir}/clack_server" "${top}/SOURCES/"
cp -R "${root}/locales" "${top}/SOURCES/locales"
sed 's|^Exec=.*|Exec=/usr/bin/clack --url-handler %u|' "${root}/deploy/url-scheme/clack.desktop" \
    | grep -v '^#' > "${top}/SOURCES/clack.desktop"
cp "${root}/LICENSE" "${root}/deploy/icons/clack-256.png" "${root}/deploy/icons/clack-512.png" "${top}/SOURCES/"

rpmbuild -bb "${root}/tools/package/clack.spec" \
    --define "_topdir ${top}" \
    --define "clack_version ${version}" \
    --define "clack_ff_requires ${ff_requires}"
find "${top}/RPMS" -name '*.rpm' -exec cp {} "${dist}/" \;
ls "${dist}"/*.rpm
