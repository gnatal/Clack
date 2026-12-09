#!/bin/sh
# Post-build hook: signs a binary with the stable "Clack Dev Signing"
# identity (see tools/dev-codesign-setup.sh), or with $CLACK_CODESIGN_IDENTITY
# if set. Without such an identity it does nothing, and the build keeps the
# linker's ad-hoc signature.
set -eu

BINARY="$1"
IDENTITY="${CLACK_CODESIGN_IDENTITY:-Clack Dev Signing}"

[ "$(uname -s)" = "Darwin" ] || exit 0
if ! security find-identity -v -p codesigning 2>/dev/null | grep -q "\"$IDENTITY\""; then
    exit 0
fi
# A fixed identifier keeps the keychain's designated requirement stable.
codesign --force --sign "$IDENTITY" --identifier app.clack "$BINARY"
