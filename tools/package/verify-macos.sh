#!/usr/bin/env bash
# Checks a release .dmg the way a user's Mac would run it.
#
#   tools/package/verify-macos.sh dist/Clack-<version>-macos-arm64.dmg
#
# With CLACK_VERIFY_SIGNED=1 it also requires Gatekeeper to accept the app
# (Developer ID signature and stapled notarization).
set -euo pipefail

dmg="${1:?usage: verify-macos.sh <dmg>}"
work="$(mktemp -d)"
mount="${work}/mnt"
mkdir -p "${mount}"
cleanup() {
    hdiutil detach "${mount}" > /dev/null 2>&1 || true
    rm -rf "${work}"
}
trap cleanup EXIT

echo "== mount and copy"
hdiutil attach -nobrowse -readonly -mountpoint "${mount}" "${dmg}" > /dev/null 2>&1
test -L "${mount}/Applications"
cp -R "${mount}/Clack.app" "${work}/Clack.app"
app="${work}/Clack.app/Contents"

echo "== signature"
codesign --verify --strict "${work}/Clack.app"
if [ "${CLACK_VERIFY_SIGNED:-0}" = 1 ]; then
    xcrun stapler validate "${dmg}"
    spctl --assess --type execute --verbose=2 "${work}/Clack.app"
fi

echo "== nothing links outside the bundle and macOS"
# Line 1 is the file name; a dylib's own install name is not a dependency.
for bin in "${app}/MacOS/clack" "${app}"/libs/*.dylib; do
    own="$(otool -D "${bin}" | tail -n +2)"
    otool -L "${bin}" | tail -n +2 | awk '{print $1}' | while read -r dep; do
        case "${dep}" in
            "${own}" | @executable_path/../libs/* | /usr/lib/* | /System/*) ;;
            *) echo "FAIL: $(basename "${bin}") needs ${dep}" >&2; exit 1 ;;
        esac
    done
done

echo "== minimum macOS covers every library"
declared="$(plutil -extract LSMinimumSystemVersion raw "${app}/Info.plist")"
needed="$(for bin in "${app}/MacOS/clack" "${app}"/libs/*.dylib; do
    vtool -show-build "${bin}" | awk '/minos/ {print $2}'
done | sort -V | tail -n 1)"
echo "declared ${declared}, needed ${needed}"
[ "${declared}" = "${needed}" ]

echo "== self-check, with FFmpeg loaded from the bundle and only once"
DYLD_PRINT_LIBRARIES=1 "${app}/MacOS/clack" --self-check > "${work}/check.out" 2> "${work}/dyld.log"
cat "${work}/check.out"
if [ "${CLACK_VERIFY_SIGNED:-0}" != 1 ]; then  # Hardened runtime ignores DYLD_*.
    grep -o '/[^ ]*libavutil[^ ]*' "${work}/dyld.log" | sort -u > "${work}/avutil"
    cat "${work}/avutil"
    [ "$(wc -l < "${work}/avutil")" -eq 1 ]
    grep -q "Clack.app/Contents/libs/" "${work}/avutil"
fi

echo "== first launch draws the welcome screen"
"${app}/MacOS/clack" --no-keychain --data-dir "${work}/data" --screenshot "${work}/shot.bmp" > "${work}/launch.log" 2>&1 &
pid=$!
for _ in $(seq 1 60); do
    kill -0 "${pid}" 2> /dev/null || break
    sleep 0.5
done
kill "${pid}" 2> /dev/null && { echo "FAIL: no screenshot after 30 s" >&2; tail "${work}/launch.log"; exit 1; }
wait "${pid}"
test -s "${work}/shot.bmp"
if [ -n "${CLACK_VERIFY_SHOT:-}" ]; then
    cp "${work}/shot.bmp" "${CLACK_VERIFY_SHOT}"
fi
echo "verify: $(basename "${dmg}") ok"
