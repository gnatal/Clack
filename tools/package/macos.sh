#!/usr/bin/env bash
# Builds dist/Clack-<version>-macos-arm64.dmg from a Release build.
#
#   tools/package/macos.sh <build-dir> <version>
#
# Needs `dylibbundler` (brew install dylibbundler) to copy the Homebrew
# libraries into the bundle. The app is ad-hoc signed only; notarization
# needs a Developer ID and is done outside CI.
set -euo pipefail

build_dir="${1:?usage: macos.sh <build-dir> <version>}"
version="${2:?usage: macos.sh <build-dir> <version>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
dist="${root}/dist"
stage="$(mktemp -d)"
trap 'rm -rf "${stage}"' EXIT

app="${stage}/Clack.app"
mkdir -p "${app}/Contents/MacOS" "${app}/Contents/libs" "${dist}"
cp "${build_dir}/clack" "${app}/Contents/MacOS/clack"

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

dylibbundler -od -b -x "${app}/Contents/MacOS/clack" -d "${app}/Contents/libs" -p @executable_path/../libs/
codesign --force --deep --sign - "${app}"

dmg="${dist}/Clack-${version}-macos-arm64.dmg"
rm -f "${dmg}"
hdiutil create -volname "Clack ${version}" -srcfolder "${app}" -ov -format UDZO "${dmg}"
echo "${dmg}"
