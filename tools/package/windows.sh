#!/usr/bin/env bash
# Builds the Windows release artifacts from a Release build. Run it from an
# MSYS2 UCRT64 shell (the DLLs are copied from /ucrt64/bin):
#   dist/Clack-<version>-windows-x86_64.zip        (portable)
#   dist/Clack-<version>-windows-x86_64-setup.exe  (if Inno Setup's iscc is found)
#   dist/Clack-<version>-windows-x86_64.msi        (if WiX v5's `wix` is found)
#
#   tools/package/windows.sh <build-dir> <version>
#
# Authenticode (Part 22), optional:
#   CLACK_WIN_SIGN_PFX        path to the code-signing certificate (.pfx)
#   CLACK_WIN_SIGN_PASSWORD   its password
#   CLACK_WIN_TIMESTAMP_URL   RFC 3161 server (default DigiCert's)
# signtool from the Windows SDK is used when present, else osslsigncode.
set -euo pipefail

# MSYS2 rewrites arguments that start with "/" into Windows paths, which
# breaks /Q and /fd. Native tools run through this with rewriting off; their
# path arguments are converted with cygpath.
run_native() {
    MSYS2_ARG_CONV_EXCL='*' "$@"
}

sign_file() {
    [ -n "${CLACK_WIN_SIGN_PFX:-}" ] || return 0
    local ts="${CLACK_WIN_TIMESTAMP_URL:-http://timestamp.digicert.com}"
    local signtool
    signtool="$(ls "/c/Program Files (x86)/Windows Kits/10/bin/"*/x64/signtool.exe 2>/dev/null | tail -n 1 || true)"
    if [ -n "${signtool}" ]; then
        run_native "${signtool}" sign /fd sha256 /td sha256 /tr "${ts}" \
            /f "$(cygpath -w "${CLACK_WIN_SIGN_PFX}")" /p "${CLACK_WIN_SIGN_PASSWORD:-}" "$(cygpath -w "$1")"
    else
        osslsigncode sign -h sha256 -ts "${ts}" -pkcs12 "${CLACK_WIN_SIGN_PFX}" \
            -pass "${CLACK_WIN_SIGN_PASSWORD:-}" -in "$1" -out "$1.signed"
        mv "$1.signed" "$1"
    fi
}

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
# Part 22: FFmpeg is loaded with LoadLibrary on first use, so ldd cannot see
# it from clack.exe: copy the DLLs for the majors it was built against, then
# their own dependencies with the loop below.
for lib in avcodec avformat avutil swscale swresample; do
    major="$(pkg-config --modversion "lib${lib}" | cut -d. -f1)"
    cp "/ucrt64/bin/${lib}-${major}.dll" "${app}/"
done
for exe in "${app}"/*.exe "${app}"/av*.dll "${app}"/sw*.dll; do
    ldd "${exe}" | awk '{print $3}' | grep -i '^/ucrt64/bin/' | sort -u | while read -r dll; do
        [ -e "${app}/$(basename "${dll}")" ] || cp "${dll}" "${app}/"
    done
done
# The icon of Windows notifications (src/platform/plat_toast_win.c).
cp "${root}/deploy/icons/clack-256.png" "${app}/clack.png"
# Part 22: UI translations (SDL_GetBasePath() is the exe's folder).
cp -R "${root}/locales" "${app}/locales"
for bin in "${app}"/*.exe "${app}"/*.dll; do
    sign_file "${bin}"
done

zip_path="${dist}/Clack-${version}-windows-x86_64.zip"
rm -f "${zip_path}"
(cd "${stage}" && zip -qr "${zip_path}" Clack)
echo "${zip_path}"

iscc="$(command -v iscc || true)"
if [ -z "${iscc}" ]; then
    iscc="$(ls "/c/Program Files"*/"Inno Setup "*/ISCC.exe 2>/dev/null | tail -n 1 || true)"
fi
if [ -n "${iscc}" ]; then
    run_native "${iscc}" /Q "/DAppVersion=${version}" "/DSourceDir=$(cygpath -w "${app}")" \
        "/DOutputDir=$(cygpath -w "${dist}")" "$(cygpath -w "${root}/tools/package/clack.iss")"
    sign_file "${dist}/Clack-${version}-windows-x86_64-setup.exe"
    echo "${dist}/Clack-${version}-windows-x86_64-setup.exe"
else
    echo "Inno Setup not found; skipped the installer" >&2
fi

# Part 22: an MSI for managed (Intune / Group Policy) deployment.
if command -v wix > /dev/null 2>&1; then
    msi="${dist}/Clack-${version}-windows-x86_64.msi"
    wix build -arch x64 -d "AppVersion=${version}" -bindpath "app=$(cygpath -w "${app}")" \
        -o "$(cygpath -w "${msi}")" "$(cygpath -w "${root}/tools/package/clack.wxs")"
    sign_file "${msi}"
    echo "${msi}"
else
    echo "WiX not found (dotnet tool install --global wix); skipped the MSI" >&2
fi
