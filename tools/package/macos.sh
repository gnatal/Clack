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

# CFBundleURLTypes matches deploy/url-scheme/Info.plist.snippet.
cat > "${app}/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key><string>Clack</string>
    <key>CFBundleIdentifier</key><string>dev.clack.Clack</string>
    <key>CFBundleExecutable</key><string>clack</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>${version}</string>
    <key>CFBundleVersion</key><string>${version}</string>
    <key>LSMinimumSystemVersion</key><string>13.0</string>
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

dylibbundler -od -b -x "${app}/Contents/MacOS/clack" "${ff_libs[@]}" \
    -d "${app}/Contents/libs" -p @executable_path/../libs/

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
    codesign "${sign_flags[@]}" "${lib}"
done
codesign "${sign_flags[@]}" --entitlements "${entitlements}" "${app}"
codesign --verify --strict --verbose=2 "${app}"

dmg="${dist}/Clack-${version}-macos-arm64.dmg"
rm -f "${dmg}"
hdiutil create -volname "Clack ${version}" -srcfolder "${app}" -ov -format UDZO "${dmg}"
if [ "${identity}" != "-" ]; then
    codesign --force --sign "${identity}" --timestamp "${dmg}"
fi
if [ -n "${CLACK_NOTARY_PROFILE:-}" ]; then
    xcrun notarytool submit "${dmg}" --keychain-profile "${CLACK_NOTARY_PROFILE}" --wait
    xcrun stapler staple "${dmg}"
    spctl --assess --type open --context context:primary-signature --verbose=2 "${dmg}"
fi
echo "${dmg}"
