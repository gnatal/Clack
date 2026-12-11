#!/usr/bin/env bash
# Builds the Windows release artifacts from a Release build. Run it from an
# MSYS2 UCRT64 shell (the DLLs are copied from /ucrt64/bin):
#   dist/Clack-<version>-windows-x86_64.zip        (portable)
#   dist/Clack-<version>-windows-x86_64-setup.exe  (if Inno Setup's iscc is found)
#
#   tools/package/windows.sh <build-dir> <version>
set -euo pipefail

build_dir="$(cd "${1:?usage: windows.sh <build-dir> <version>}" && pwd)"
version="${2:?usage: windows.sh <build-dir> <version>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
dist="${root}/dist"
stage="$(mktemp -d)"
trap 'rm -rf "${stage}"' EXIT

app="${stage}/Clack"
mkdir -p "${app}" "${dist}"
cp "${build_dir}/clack.exe" "${build_dir}/clack_server.exe" "${app}/"
cp "${root}/LICENSE" "${app}/LICENSE.txt"

# Every MinGW DLL the two programs load, found through ldd. System DLLs from
# C:\Windows are left out; they are part of the OS.
for exe in "${app}/clack.exe" "${app}/clack_server.exe"; do
    ldd "${exe}" | awk '{print $3}' | grep -i '^/ucrt64/bin/' | sort -u | while read -r dll; do
        cp -n "${dll}" "${app}/"
    done
done

zip_path="${dist}/Clack-${version}-windows-x86_64.zip"
rm -f "${zip_path}"
(cd "${stage}" && zip -qr "${zip_path}" Clack)
echo "${zip_path}"

iscc="$(command -v iscc || true)"
if [ -z "${iscc}" ] && [ -x "/c/Program Files (x86)/Inno Setup 6/ISCC.exe" ]; then
    iscc="/c/Program Files (x86)/Inno Setup 6/ISCC.exe"
fi
if [ -n "${iscc}" ]; then
    "${iscc}" /Q "/DAppVersion=${version}" "/DSourceDir=$(cygpath -w "${app}")" \
        "/DOutputDir=$(cygpath -w "${dist}")" "$(cygpath -w "${root}/tools/package/clack.iss")"
    echo "${dist}/Clack-${version}-windows-x86_64-setup.exe"
else
    echo "Inno Setup not found; skipped the installer" >&2
fi
