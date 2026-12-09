#!/usr/bin/env bash
# One-time macOS setup: creates a self-signed "Clack Dev Signing" code-signing
# identity in your login keychain, so every build of `clack` carries the same
# signature.
#
# Why: the linker signs each build ad hoc, and an ad-hoc signature is tied to
# the binary's exact hash. Every rebuild therefore looks like a new app to
# the keychain, which then asks for your password to read Clack's session
# token and database key. With a stable signature, "Always Allow" sticks.
#
# This asks for your login password once (to trust the certificate for code
# signing). The certificate is only trusted for code signing, only for your
# user, and never leaves this Mac. To undo it, delete "Clack Dev Signing"
# from Keychain Access (login > My Certificates).
set -euo pipefail

NAME="Clack Dev Signing"
KEYCHAIN="$HOME/Library/Keychains/login.keychain-db"

if [ "$(uname -s)" != "Darwin" ]; then
    echo "only needed on macOS"; exit 0
fi
if security find-identity -v -p codesigning | grep -q "\"$NAME\""; then
    echo "\"$NAME\" is already set up."; exit 0
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
chmod 700 "$WORK"

cat >"$WORK/cert.cnf" <<CNF
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = $NAME
[ext]
basicConstraints = critical,CA:false
keyUsage = critical,digitalSignature
extendedKeyUsage = critical,codeSigning
CNF

# /usr/bin/openssl (LibreSSL) writes a PKCS#12 that `security import` accepts.
P12_PASS="$(/usr/bin/openssl rand -hex 16)"
/usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -days 3650 \
    -keyout "$WORK/key.pem" -out "$WORK/cert.pem" -config "$WORK/cert.cnf" 2>/dev/null
/usr/bin/openssl pkcs12 -export -name "$NAME" -inkey "$WORK/key.pem" -in "$WORK/cert.pem" \
    -out "$WORK/id.p12" -passout "pass:$P12_PASS"

echo "==> importing the identity into your login keychain"
# -T: codesign may use the private key without asking each time.
security import "$WORK/id.p12" -k "$KEYCHAIN" -P "$P12_PASS" -T /usr/bin/codesign >/dev/null

echo "==> trusting it for code signing (macOS asks for your password)"
security add-trusted-cert -p codeSign -k "$KEYCHAIN" "$WORK/cert.pem"

if security find-identity -v -p codesigning | grep -q "\"$NAME\""; then
    echo "done. Rebuild, then answer the keychain prompt once with \"Always Allow\"."
else
    echo "the identity was imported but is not valid for code signing" >&2
    exit 1
fi
