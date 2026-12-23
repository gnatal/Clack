#!/usr/bin/env bash
# Builds dist/Clack-<version>-macos-arm64.dmg from a Release build.
#
#   tools/package/macos.sh <build-dir> <version>
#
# Needs `dylibbundler` (brew install dylibbundler) to copy the Homebrew
# libraries into the bundle.
#
# Signing (Part 22). Without these the app is ad-hoc signed, which is fine
# for local testing but Gatekeeper blocks it on other Macs:
#   CLACK_MACOS_SIGN_IDENTITY  "Developer ID Application: Name (TEAMID)"
#   CLACK_NOTARY_PROFILE       a `xcrun notarytool store-credentials` profile;
#                              with it the .dmg is notarized and stapled.
set -euo pipefail

build_dir="${1:?usage: macos.sh <build-dir> <version>}"
version="${2:?usage: macos.sh <build-dir> <version>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
dist="${root}/dist"
stage="$(mktemp -d)"
trap 'rm -rf "${stage}"' EXIT
identity="${CLACK_MACOS_SIGN_IDENTITY:--}"

app="${stage}/Clack.app"
mkdir -p "${app}/Contents/MacOS" "${app}/Contents/libs" "${app}/Contents/Resources" "${dist}"
cp "${build_dir}/clack" "${app}/Contents/MacOS/clack"
# Part 22: UI translations. SDL_GetBasePath() is Contents/Resources/.
cp -R "${root}/locales" "${app}/Contents/Resources/locales"
cp "${root}/deploy/icons/clack.icns" "${app}/Contents/Resources/clack.icns"

# CFBundleURLTypes matches deploy/url-scheme/Info.plist.snippet.
cat > "${app}/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key><string>Clack</string>
    <key>CFBundleIdentifier</key><string>dev.clack.Clack</string>
    <key>CFBundleExecutable</key><string>clack</string>
    <key>CFBundleIconFile</key><string>clack</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>${version}</string>
    <key>CFBundleVersion</key><string>${version}</string>
    <key>LSMinimumSystemVersion</key><string>14.0</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSCameraUsageDescription</key><string>Clack uses the camera for video calls.</string>
    <key>NSMicrophoneUsageDescription</key><string>Clack uses the microphone for voice calls and clips.</string>
    <key>CFBundleURLTypes</key>
    <array>
        <dict>
            <key>CFBundleURLName</key><string>dev.clack.permalink</string>
            <key>CFBundleTypeRole</key><string>Viewer</string>
            <key>CFBundleURLSchemes</key><array><string>clack</string></array>
        </dict>
    </array>
</dict>
</plist>
PLIST

# Part 22: FFmpeg is loaded on first use (src/media/ff_lazy.c), so clack
# does not link it and dylibbundler would not find it. Copy the exact major
# versions the build was compiled against; ff_lazy looks in ../libs first.
ff_libdir="$(pkg-config --variable=libdir libavcodec)"
ff_libs=()
for lib in avcodec avformat avutil swscale swresample; do
    major="$(pkg-config --modversion "lib${lib}" | cut -d. -f1)"
    cp "${ff_libdir}/lib${lib}.${major}.dylib" "${app}/Contents/libs/"
    chmod u+w "${app}/Contents/libs/lib${lib}.${major}.dylib"
    ff_libs+=(-x "${app}/Contents/libs/lib${lib}.${major}.dylib")
done

dylibbundler -of -b -x "${app}/Contents/MacOS/clack" "${ff_libs[@]}" \
    -d "${app}/Contents/libs" -p @executable_path/../libs/

# FFmpeg's libraries link each other by full version (libavutil.61.19.100),
# but ff_lazy opens the major name (libavutil.61). Two real files would load
# two separate copies of libavutil, so the major name becomes a symlink.
for lib in avcodec avformat avutil swscale swresample; do
    major="$(pkg-config --modversion "lib${lib}" | cut -d. -f1)"
    full="$(find "${app}/Contents/libs" -name "lib${lib}.${major}.*.dylib" -exec basename {} \; | head -n 1)"
    if [ -n "${full}" ]; then
        ln -sf "${full}" "${app}/Contents/libs/lib${lib}.${major}.dylib"
    fi
done

# Homebrew bottles target the build machine's macOS, so the bundle runs on
# nothing older than its newest library requires, whatever clack was built for.
min_os="$(for bin in "${app}/Contents/MacOS/clack" "${app}"/Contents/libs/*.dylib; do
    vtool -show-build "${bin}" | awk '/minos/ {print $2}'
done | sort -V | tail -n 1)"
plutil -replace LSMinimumSystemVersion -string "${min_os}" "${app}/Contents/Info.plist"
echo "minimum macOS: ${min_os}"

# Hardened runtime needs explicit camera and microphone entitlements.
entitlements="${stage}/clack.entitlements"
cat > "${entitlements}" <<'ENT'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.security.device.camera</key><true/>
    <key>com.apple.security.device.audio-input</key><true/>
</dict>
</plist>
ENT

# Inside out: libraries first, then the app (--deep is deprecated).
sign_flags=(--force --sign "${identity}")
if [ "${identity}" != "-" ]; then
    sign_flags+=(--options runtime --timestamp)
fi
for lib in "${app}"/Contents/libs/*.dylib; do
    [ -L "${lib}" ] && continue
    codesign "${sign_flags[@]}" "${lib}"
done
codesign "${sign_flags[@]}" --entitlements "${entitlements}" "${app}"
codesign --verify --strict --verbose=2 "${app}"

dmg="${dist}/Clack-${version}-macos-arm64.dmg"
rm -f "${dmg}"
# The volume shows Clack.app next to a link to /Applications to drag it onto.
volume="${stage}/volume"
mkdir -p "${volume}"
mv "${app}" "${volume}/Clack.app"
ln -s /Applications "${volume}/Applications"
hdiutil create -volname "Clack ${version}" -srcfolder "${volume}" -ov -format UDZO "${dmg}"
if [ "${identity}" != "-" ]; then
    codesign --force --sign "${identity}" --timestamp "${dmg}"
fi
if [ -n "${CLACK_NOTARY_PROFILE:-}" ]; then
    xcrun notarytool submit "${dmg}" --keychain-profile "${CLACK_NOTARY_PROFILE}" --wait
    xcrun stapler staple "${dmg}"
    spctl --assess --type open --context context:primary-signature --verbose=2 "${dmg}"
fi
echo "${dmg}"
