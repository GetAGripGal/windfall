#!/bin/bash
# SPDX-License-Identifier: MIT
# sign.sh with a made-up certificate and made-up profiles, on the Windfall.app that build.sh built. Whether macOS loads the result needs real ones.
set -euo pipefail
[ "${GITHUB_ACTIONS:-}" = true ] || { echo "only for GitHub's Mac: this adds a certificate" >&2; exit 1; }
HERE="$(cd "$(dirname "$0")" && pwd)"
TMP=$(mktemp -d); cd "$TMP"
KEYCHAIN=$TMP/test.keychain-db
cat >cert.cnf <<END
[req]
distinguished_name=dn
x509_extensions=ext
prompt=no
[dn]
CN=Windfall test
[ext]
basicConstraints=critical,CA:false
keyUsage=critical,digitalSignature
extendedKeyUsage=critical,codeSigning,emailProtection
END
/usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -days 2 -config cert.cnf -keyout key.pem -out cert.pem 2>/dev/null
/usr/bin/openssl pkcs12 -export -inkey key.pem -in cert.pem -out cert.p12 -passout pass:test
security create-keychain -p test "$KEYCHAIN"
security unlock-keychain -p test "$KEYCHAIN"
security import cert.p12 -P test -k "$KEYCHAIN" -T /usr/bin/codesign
security set-key-partition-list -S apple-tool:,apple: -k test "$KEYCHAIN" >/dev/null
security list-keychains -d user -s "$KEYCHAIN" login.keychain-db
sudo security add-trusted-cert -d -r trustRoot -p codeSign -k /Library/Keychains/System.keychain cert.pem

profile() { # NAME ID ENTITLEMENTS
    cat >"$1.plist" <<END
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>ProvisionedDevices</key><array><string>another Mac</string></array>
<key>Entitlements</key><dict><key>com.apple.application-identifier</key><string>TEAM123456.$2</string>$3</dict></dict></plist>
END
    /usr/bin/openssl smime -sign -nodetach -binary -outform der -signer cert.pem -inkey key.pem -in "$1.plist" -out "$1.provisionprofile"
}
DK='<key>com.apple.developer.driverkit</key><true/><key>com.apple.developer.driverkit.transport.pci</key><array><dict><key>IOPCIPrimaryMatch</key><string>0xFFFFFFFF&amp;0x00000000</string></dict></array>'
ANY='<key>com.apple.developer.driverkit.allow-any-userclient-access</key><true/>'
profile driver org.windfall.mac.driver "$DK$ANY"
profile half org.windfall.mac.driver "$DK"
profile app org.windfall.mac '<key>com.apple.developer.system-extension.install</key><true/>'

cp -R "$HERE/../../build/mac/Windfall.app" .
export WINDFALL_APP=$TMP/Windfall.app
refuses() { local why=$1 out; shift; if out=$("$HERE/sign.sh" "$@" 2>&1) || ! grep -q "$why" <<<"$out"; then echo "FAILED: should say $why: $out"; exit 1; fi; }
refuses 'lacks com.apple.developer.driverkit.allow-any' "Windfall test" half.provisionprofile app.provisionprofile
refuses 'not for org.windfall.mac.driver' "Windfall test" app.provisionprofile driver.provisionprofile
refuses 'not a provisioning profile' "Windfall test" driver.plist app.provisionprofile
"$HERE/sign.sh" "Windfall test" driver.provisionprofile app.provisionprofile 2>&1 | tee sign.log
grep -q "isn't in driver.provisionprofile" sign.log
DEXT=$WINDFALL_APP/Contents/Library/SystemExtensions/org.windfall.mac.driver.dext
codesign -d --entitlements - --xml "$DEXT" 2>/dev/null | plutil -convert json -o - - | tee signed.json
python3 - <<'END'
import json
p = "com.apple.developer.driverkit"
assert json.load(open("signed.json")) == {"com.apple.application-identifier": "TEAM123456.org.windfall.mac.driver", p: True,
    p + ".allow-any-userclient-access": True, p + ".transport.pci": [{"IOPCIPrimaryMatch": "0xFFFFFFFF&0x00000000"}]}
END
cmp driver.provisionprofile "$DEXT/embedded.provisionprofile"
codesign -dv "$DEXT" 2>&1 | grep 'flags=.*runtime'
echo "sign.sh works"
