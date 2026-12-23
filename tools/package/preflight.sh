#!/usr/bin/env bash
# Checks a release tag before anything is built. Run by CI and by hand:
#
#   tools/package/preflight.sh v<version>
#
# Errors stop the release. Missing signing setup only warns: a fork can still
# build, but its users see OS warnings and its updater stays off.
#   CLACK_RELEASE_PUBKEYS                     public update keys (hex, comma-separated)
#   HAS_MACOS_CERT HAS_NOTARY HAS_WIN_CERT    "true" when CI has the secrets
set -euo pipefail

tag="${1:?usage: preflight.sh v<version>}"
root="$(cd "$(dirname "$0")/../.." && pwd)"
failed=0

fail() { echo "::error::$*"; failed=1; }
warn() { echo "::warning::$*"; }

[[ "${tag}" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail "tag ${tag} is not vX.Y.Z"
version="${tag#v}"

# The updater compares the compiled-in version with the manifest's: a tag
# ahead of CMakeLists.txt would offer every user the same update forever.
project="$(sed -n 's/^project(clack VERSION \([0-9.]*\) .*/\1/p' "${root}/CMakeLists.txt")"
[ "${project}" = "${version}" ] || fail "CMakeLists.txt says ${project}, the tag says ${version}"
grep -q "<release version=\"${version}\"" "${root}/deploy/flatpak/dev.clack.Clack.metainfo.xml" \
    || fail "deploy/flatpak/dev.clack.Clack.metainfo.xml has no <release> for ${version}"

keys="${CLACK_RELEASE_PUBKEYS:-}"
if [ -z "${keys}" ]; then
    warn "CLACK_RELEASE_PUBKEYS is not set: this build can never auto-update"
elif ! [[ "${keys}" =~ ^[0-9a-f]{64}(,[0-9a-f]{64}){0,3}$ ]]; then
    fail "CLACK_RELEASE_PUBKEYS must be 1-4 lower-case 64-digit hex PUBLIC keys, comma-separated"
fi
[ "${HAS_MACOS_CERT:-false}" = true ] || warn "no macOS certificate: Gatekeeper will block the .dmg"
[ "${HAS_NOTARY:-false}" = true ] || warn "no Apple notary credentials: the .dmg is not notarized"
[ "${HAS_WIN_CERT:-false}" = true ] || warn "no Windows certificate: SmartScreen will warn"

[ "${failed}" -eq 0 ] || exit 1
echo "preflight: ${tag} ok"
