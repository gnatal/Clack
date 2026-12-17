#!/usr/bin/env bash
# Part 22: writes the UNSIGNED auto-update manifest body for a release.
#
#   tools/package/manifest.sh <clack_release> <dist-dir> <version> <sequence> [notes]
#
# Prints dist/clack-update-stable.body. CI uploads it with the release; the
# release manager then signs it OFFLINE (the secret key never reaches CI):
#
#   clack_release sign release-key.hex clack-update-stable.body clack-update-stable.txt
#   clack_release verify <public-key-hex> clack-update-stable.txt
#
# and uploads clack-update-stable.txt to the release. `sequence` must grow
# with every release of the channel (CI passes the workflow run number);
# clients refuse a lower one, which stops a mirror replaying an old manifest.
set -euo pipefail

tool="${1:?usage: manifest.sh <clack_release> <dist> <version> <sequence> [notes]}"
dist="${2:?}"
version="${3:?}"
sequence="${4:?}"
notes="${5:-Clack ${version}}"
base="https://github.com/gnatal/Clack/releases/download/v${version}"
released="$(date -u +%s)"
expires=$((released + 90 * 24 * 3600))  # Clients refuse it after 90 days (freeze attacks).

artifact() {  # <platform> <kind> <file>
    [ -f "${dist}/$3" ] || return 0
    "${tool}" artifact "$1" "$2" "${dist}/$3" "${base}/$3"
}

out="${dist}/clack-update-stable.body"
{
    echo "clack-update 1"
    echo "channel stable"
    echo "version ${version}"
    echo "sequence ${sequence}"
    echo "released ${released}"
    echo "expires ${expires}"
    artifact macos-arm64 dmg "Clack-${version}-macos-arm64.dmg"
    artifact windows-x86_64 exe "Clack-${version}-windows-x86_64-setup.exe"
    artifact windows-x86_64 msi "Clack-${version}-windows-x86_64.msi"
    artifact linux-x86_64 appimage "Clack-${version}-x86_64.AppImage"
    artifact linux-arm64 appimage "Clack-${version}-aarch64.AppImage"
    # One line of plain text; the client shows it under the version.
    printf 'notes %s\n' "$(printf '%s' "${notes}" | tr -d '\r\n' | cut -c1-200)"
} > "${out}"
echo "${out}"
