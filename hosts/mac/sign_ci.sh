#!/bin/bash
# SPDX-License-Identifier: MIT
# On GitHub's Mac: signs the package with the certificate and profiles from the repository's secrets, and encrypts it with the certificate's
# password, because anyone can download what a public repository builds, and it holds a name and Macs' IDs.
#   sign_ci.sh PACKAGE OUT      PACKAGE: the folder that package.sh made. In the environment, all but the password in base64:
#                               MAC_DEV_P12, MAC_DEV_P12_PASSWORD, MAC_DEV_DRIVER_PROFILE, MAC_DEV_APP_PROFILE
set -euo pipefail
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only for GitHub's Mac. Elsewhere: sign.sh" >&2; exit 1; }
for name in MAC_DEV_P12 MAC_DEV_P12_PASSWORD MAC_DEV_DRIVER_PROFILE MAC_DEV_APP_PROFILE; do
    [ -n "${!name:-}" ] || { echo "No signed package: the secret $name isn't set"; exit 0; }
done
OUT=$2
TMP=$(mktemp -d) # only this user can open it; no umask, as the driver runs as another user and has to open its own files
KEYCHAIN=$TMP/sign.keychain-db
trap 'security delete-keychain "$KEYCHAIN" 2>/dev/null || true; rm -rf "$TMP"' EXIT
base64 --decode <<<"$MAC_DEV_P12" >"$TMP/cert.p12"
base64 --decode <<<"$MAC_DEV_DRIVER_PROFILE" >"$TMP/driver.provisionprofile"
base64 --decode <<<"$MAC_DEV_APP_PROFILE" >"$TMP/app.provisionprofile"

KEY=$(uuidgen)
security create-keychain -p "$KEY" "$KEYCHAIN"
security set-keychain-settings -lut 3600 "$KEYCHAIN"
security unlock-keychain -p "$KEY" "$KEYCHAIN"
security import "$TMP/cert.p12" -P "$MAC_DEV_P12_PASSWORD" -f pkcs12 -k "$KEYCHAIN" -T /usr/bin/codesign >/dev/null
security set-key-partition-list -S apple-tool:,apple: -k "$KEY" "$KEYCHAIN" >/dev/null
security list-keychains -d user -s "$KEYCHAIN" login.keychain-db

mkdir "$TMP/signed"
cp -R "$1" "$TMP/signed/windfall-mac"
# Its output names the certificate's owner and the Macs, so only a failure's last line, without what is in quotes or brackets
if ! "$TMP/signed/windfall-mac/sign.sh" "Apple Development" "$TMP/driver.provisionprofile" "$TMP/app.provisionprofile" >"$TMP/log" 2>&1; then
    echo "Signing failed:" >&2
    tail -n 1 "$TMP/log" | sed "s|$TMP/||g; s/\"[^\"]*\"/.../g; s/([^)]*)/(...)/g" >&2
    exit 1
fi
COPYFILE_DISABLE=1 tar -C "$TMP/signed" -czf "$TMP/signed.tar.gz" windfall-mac
/usr/bin/openssl enc -aes-256-cbc -pbkdf2 -iter 600000 -salt -pass env:MAC_DEV_P12_PASSWORD -in "$TMP/signed.tar.gz" -out "$OUT"
echo "signed and encrypted: $OUT"
