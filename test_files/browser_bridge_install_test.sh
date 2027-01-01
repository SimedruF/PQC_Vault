#!/usr/bin/env bash
# Verifică browser_bridge/install.sh într-un director HOME temporar.

set -Eeuo pipefail

BRIDGE="$1"
INSTALL="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../browser_bridge" && pwd -P)/install.sh"
WORK="$(mktemp -d)"
trap 'rm -rf -- "${WORK:?}"' EXIT
failures=0

check() { # descriere, comandă...
    local name="$1"
    shift
    if "$@"; then
        printf '[PASS] %s\n' "$name"
    else
        printf '[FAIL] %s\n' "$name"
        failures=$((failures + 1))
    fi
}
refused() { ! "$@" >/dev/null 2>&1; }
reports() { # text la începutul unei linii, argumente pentru --status
    local text="$1" output
    shift
    output="$("$INSTALL" "$@" --status)" && grep -q "^$text" <<<"$output"
}

export HOME="$WORK/home with space"
CHROME="$HOME/.config/google-chrome"
BRAVE="$HOME/.config/BraveSoftware/Brave-Browser"
FIREFOX="$HOME/.mozilla/native-messaging-hosts"
NAME=ro.pqcwallet.bridge.json
INSTALLED="$HOME/.local/lib/pqcwallet/pqcwallet-bridge"
CHROMIUM_SNAP="$HOME/snap/chromium/common"
BRAVE_SNAP="$HOME/snap/brave"
BRAVE_HOSTS=".config/BraveSoftware/Brave-Browser"
mkdir -p "$CHROME/NativeMessagingHosts" "$BRAVE" "$HOME/snap/firefox" "$CHROMIUM_SNAP/chromium" \
    "$BRAVE_SNAP/common" "$BRAVE_SNAP/1/$BRAVE_HOSTS" "$BRAVE_SNAP/2/$BRAVE_HOSTS"
ln -s 1 "$BRAVE_SNAP/current"
echo '{}' >"$CHROME/NativeMessagingHosts/other.json"

valid_manifest() { # fișier, câmp, valoare exactă
    python3 -I - "$1" "$2" "$3" "${4:-$INSTALLED}" <<'PY'
import json, os, sys
file, field, value, bridge = sys.argv[1:]
data = json.load(open(file, encoding="utf-8"))
ok = (data.pop(field) == [value] and data.pop("path") == bridge and os.access(bridge, os.X_OK)
      and data.pop("name") + ".json" == os.path.basename(file) and data.pop("type") == "stdio"
      and bool(data.pop("description")) and not data)
sys.exit(0 if ok else 1)
PY
}

# Identificatorul trebuie să corespundă cheii publice pe care o va purta extensia.
EXTENSION_ID="$(python3 -I - "$(dirname -- "$INSTALL")/README.md" <<'PY'
import base64, hashlib, re, sys
key = re.search(r"^MII[A-Za-z0-9+/=]+$", open(sys.argv[1], encoding="utf-8").read(), re.M)
digest = hashlib.sha256(base64.b64decode(key.group(0))).hexdigest()[:32]
print("".join(chr(ord("a") + int(c, 16)) for c in digest))
PY
)"

"$INSTALL" --status >/dev/null
check "starea nu modifică nimic" test ! -e "$HOME/.local" -a ! -e "$CHROMIUM_SNAP/pqcwallet"
check "program inexistent refuzat" refused "$INSTALL" --bridge "$WORK/missing"
check "nimic instalat după eroare" test ! -e "$HOME/.local"
"$INSTALL" --bridge "$BRIDGE" >/dev/null
check "program copiat" cmp -s "$BRIDGE" "$INSTALLED"
check "program nemodificabil de alții" test "$(stat -c %a "$INSTALLED")" = 755
check "manifest Chrome" valid_manifest "$CHROME/NativeMessagingHosts/$NAME" \
    allowed_origins "chrome-extension://$EXTENSION_ID/"
check "manifest Brave" valid_manifest "$BRAVE/NativeMessagingHosts/$NAME" \
    allowed_origins "chrome-extension://$EXTENSION_ID/"
check "manifest Firefox" valid_manifest "$FIREFOX/$NAME" \
    allowed_extensions "extension@pqcwallet.local"
for snap in "$CHROMIUM_SNAP" "$BRAVE_SNAP/common"; do
    check "program propriu pentru snap" cmp -s "$BRIDGE" "$snap/pqcwallet/pqcwallet-bridge"
    check "directorul lui este privat" test "$(stat -c %a "$snap/pqcwallet")" = 700
done
check "manifest Chromium snap" valid_manifest \
    "$CHROMIUM_SNAP/chromium/NativeMessagingHosts/$NAME" allowed_origins \
    "chrome-extension://$EXTENSION_ID/" "$CHROMIUM_SNAP/pqcwallet/pqcwallet-bridge"
check "manifest Brave snap, în revizia curentă" valid_manifest \
    "$BRAVE_SNAP/1/$BRAVE_HOSTS/NativeMessagingHosts/$NAME" allowed_origins \
    "chrome-extension://$EXTENSION_ID/" "$BRAVE_SNAP/common/pqcwallet/pqcwallet-bridge"
echo old >"$CHROMIUM_SNAP/pqcwallet/pqcwallet-bridge"
check "program vechi raportat" reports "Chromium snap: program diferit" --bridge "$BRIDGE"
"$INSTALL" --bridge "$BRIDGE" >/dev/null
check "reinstalarea îl înlocuiește" reports "Chromium snap: configurat" --bridge "$BRIDGE"
# snapd copiază datele la actualizare
cp -r "$BRAVE_SNAP/1/." "$BRAVE_SNAP/2/"
ln -sfn 2 "$BRAVE_SNAP/current"
check "configurat și după actualizarea Brave" reports "Brave snap: configurat" --bridge "$BRIDGE"
check "browser absent ignorat" test ! -e "$HOME/.config/chromium"
check "stare raportată" reports "Chrome: configurat" --bridge "$BRIDGE"

echo '{"path":"/other"}' >"$BRAVE/NativeMessagingHosts/$NAME"
check "manifest modificat raportat" reports "Brave: manifest diferit"
"$INSTALL" --bridge "$BRIDGE" >/dev/null
check "reinstalarea repară manifestul" reports "Brave: configurat"

ln -sf "$WORK/target" "$BRAVE/NativeMessagingHosts/$NAME"
"$INSTALL" --bridge "$BRIDGE" >/dev/null
check "o legătură simbolică nu este urmată" test ! -e "$WORK/target"
check "fără fișiere temporare" \
    test -z "$(find "$HOME" -name "$NAME.*" -o -name 'pqcwallet-bridge.*')"

"$INSTALL" --uninstall >/dev/null
check "dezinstalare completă" \
    test -z "$(find "$HOME" -name "$NAME" -o -name pqcwallet-bridge -o -name pqcwallet)"
check "alte manifeste rămân" test -f "$CHROME/NativeMessagingHosts/other.json"
check "dezinstalarea repetată reușește" "$INSTALL" --uninstall
rm -r "$CHROMIUM_SNAP/pqcwallet" 2>/dev/null || true
mkdir "$WORK/elsewhere"
ln -s "$WORK/elsewhere" "$CHROMIUM_SNAP/pqcwallet"
check "director snap înlocuit cu o legătură refuzat" refused "$INSTALL" --bridge "$BRIDGE"
check "nimic scris prin legătură" test -z "$(ls -A "$WORK/elsewhere")"
check "opțiune necunoscută refuzată" refused "$INSTALL" --force

((failures == 0)) && echo "All install tests passed"
exit "$((failures > 0))"
