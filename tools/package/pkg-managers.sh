#!/usr/bin/env bash
# Fills in the package-manager manifests for one release, ready to submit:
#
#   tools/package/pkg-managers.sh <dist-dir> <version> <git-commit> <out-dir>
#
#   <out>/homebrew/Casks/clack.rb        Homebrew tap
#   <out>/winget/manifests/g/...         pull request to microsoft/winget-pkgs
#   <out>/scoop/bucket/clack.json        Scoop bucket
#   <out>/aur/{PKGBUILD,.SRCINFO}        AUR package clack-bin
#   <out>/flathub/dev.clack.Clack.yml    pull request to flathub/flathub
#
# <dist-dir> must hold every release artifact: their hashes go in, so a
# missing file is an error. Submitting: documentation/release_checklist.md.
set -euo pipefail

usage="usage: pkg-managers.sh <dist-dir> <version> <git-commit> <out-dir>"
dist="${1:?${usage}}"
version="${2:?${usage}}"
commit="${3:?${usage}}"
out="${4:?${usage}}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
templates="${root}/tools/package/templates"

[[ "${version}" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "bad version: ${version}" >&2; exit 2; }
[[ "${commit}" =~ ^[0-9a-f]{40}$ ]] || { echo "bad commit: ${commit}" >&2; exit 2; }

sha256() {  # <file>
    [ -f "$1" ] || { echo "missing artifact: $1" >&2; return 1; }
    if command -v sha256sum > /dev/null; then
        sha256sum "$1" | cut -d' ' -f1
    else
        shasum -a 256 "$1" | cut -d' ' -f1
    fi
}

dmg="$(sha256 "${dist}/Clack-${version}-macos-arm64.dmg")"
win_setup="$(sha256 "${dist}/Clack-${version}-windows-x86_64-setup.exe")"
win_zip="$(sha256 "${dist}/Clack-${version}-windows-x86_64.zip")"
appimage_x86_64="$(sha256 "${dist}/Clack-${version}-x86_64.AppImage")"
appimage_aarch64="$(sha256 "${dist}/Clack-${version}-aarch64.AppImage")"
license="$(sha256 "${root}/LICENSE")"

render() {  # <template> <output>
    mkdir -p "$(dirname "$2")"
    sed -e "s/@VERSION@/${version}/g" \
        -e "s/@SHA256_WIN_SETUP@/$(printf '%s' "${win_setup}" | tr a-f A-F)/g" \
        -e "s/@SHA256_WIN_ZIP@/${win_zip}/g" \
        -e "s/@SHA256_APPIMAGE_X86_64@/${appimage_x86_64}/g" \
        -e "s/@SHA256_APPIMAGE_AARCH64@/${appimage_aarch64}/g" \
        -e "s/@SHA256_LICENSE@/${license}/g" "$1" > "$2"
    if grep -n '@[A-Z0-9_]*@' "$2"; then
        echo "unfilled placeholder in $2" >&2
        return 1
    fi
}

mkdir -p "${out}/homebrew/Casks" "${out}/flathub"
sed -e "s/^  version .*/  version \"${version}\"/" -e "s/^  sha256 .*/  sha256 \"${dmg}\"/" \
    -e '/^#/d' "${root}/tools/package/clack.rb" | sed '1{/^$/d;}' > "${out}/homebrew/Casks/clack.rb"

for file in "${templates}"/winget/*.yaml; do
    render "${file}" "${out}/winget/manifests/g/gnatal/Clack/${version}/$(basename "${file}")"
done
render "${templates}/scoop/clack.json" "${out}/scoop/bucket/clack.json"
render "${templates}/aur/PKGBUILD" "${out}/aur/PKGBUILD"
render "${templates}/aur/.SRCINFO" "${out}/aur/.SRCINFO"

# Flathub builds from the tag, pinned by commit, instead of a local checkout.
awk -v tag="v${version}" -v commit="${commit}" '
    /^#/ { next }
    /- type: dir/ {
        print "      - type: git"
        print "        url: https://github.com/gnatal/Clack.git"
        print "        tag: " tag
        print "        commit: " commit
        in_dir = 1
        next
    }
    in_dir { next }
    { print }
' "${root}/deploy/flatpak/dev.clack.Clack.yml" > "${out}/flathub/dev.clack.Clack.yml"
grep -q "commit: ${commit}" "${out}/flathub/dev.clack.Clack.yml"
find "${out}" -type f | sort
