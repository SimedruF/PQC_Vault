#!/usr/bin/env bash
# Verifică install.sh într-un director HOME temporar, cu programele deja compilate.

set -Eeuo pipefail

INSTALL="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)/install.sh"
WORK="$(mktemp -d)"
RUNNING=""
trap '[[ -z "$RUNNING" ]] || kill "$RUNNING" 2>/dev/null || true; rm -rf -- "${WORK:?}"' EXIT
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
line() { grep -qxF -- "$2" "$1"; } # fișier, linia exactă

unset XDG_CONFIG_HOME XDG_DATA_HOME
export HOME="$WORK/home with space"
APP="$HOME/.local/lib/pqcwallet/PQCWallet"
MENU="$HOME/.local/share/applications/PQCWallet.desktop"
DESKTOP="$HOME/Desktop/PQCWallet.desktop"
DATA="$HOME/.local/share/pqcwallet"
MANIFEST="$HOME/.config/google-chrome/NativeMessagingHosts/ro.pqcwallet.bridge.json"
mkdir -p "$HOME/.config/google-chrome" "$WORK/build"
# Programe înlocuitoare: instalarea doar le copiază.
cp /bin/sleep "$WORK/build/PQCWallet"
cp /bin/true "$WORK/build/pqcwallet-bridge"
run() { "$INSTALL" --from "$WORK/build" "$@"; }

run --status >/dev/null
check "starea nu modifică nimic" test ! -e "$HOME/.local"
mv "$WORK/build/pqcwallet-bridge" "$WORK/bridge"
check "program lipsă refuzat" refused run
check "nimic instalat după eroare" test ! -e "$HOME/.local"
mv "$WORK/bridge" "$WORK/build/pqcwallet-bridge"
check "cale cu caractere speciale refuzată" refused run --data "$WORK/a\"b"

run --data "$DATA" >/dev/null
check "aplicația este instalată" cmp -s "$WORK/build/PQCWallet" "$APP"
check "legătura cu browserul este instalată" test -f "$MANIFEST"
check "extensia este pregătită" test -f "$WORK/build/browser_extension/chromium/manifest.json"
check "datele au un director privat" test "$(stat -c %a "$DATA")" = 700
check "fonturile sunt copiate" test -f "$DATA/fonts/DejaVuSans.ttf"
check "intrarea din meniu pornește aplicația în directorul datelor" \
    eval 'line "$MENU" "Exec=\"$APP\"" && line "$MENU" "Path=$DATA"'
if command -v desktop-file-validate >/dev/null; then
    check "intrarea din meniu este validă" desktop-file-validate "$MENU"
fi
check "iconița de pe desktop nu este creată" test ! -e "$DESKTOP"

# O instalare mai veche, cu datele în alt loc
old="$WORK/old place"
mkdir -p "$old/users" "$HOME/Desktop"
echo synthetic >"$old/users/ana.enc"
printf '[Desktop Entry]\nExec=/old/PQCWallet\nPath=%s\n' "$old" | tee "$MENU" >"$DESKTOP"
run >/dev/null
check "directorul datelor folosite este păstrat" line "$MENU" "Path=$old"
check "iconița existentă este actualizată" line "$DESKTOP" "Exec=\"$APP\""
output="$(run --data "$DATA")"
check "schimbarea directorului este anunțată" grep -q "nu au fost mutate" <<<"$output"
run --data "$old" >/dev/null
check "datele nu sunt atinse" test "$(cat "$old/users/ana.enc")" = synthetic

"$APP" 60 &
RUNNING=$!
sleep 0.3
check "dezinstalare refuzată cât timp aplicația rulează" refused run --uninstall
check "reinstalare permisă cât timp aplicația rulează" run --status
run >/dev/null
check "și aplicația veche este recunoscută după înlocuire" refused run --uninstall
kill "$RUNNING"
wait "$RUNNING" 2>/dev/null || true
RUNNING=""

run --uninstall >/dev/null
check "programele sunt eliminate" \
    test -z "$(find "$HOME" -name 'PQCWallet*' -o -name 'pqcwallet-bridge*' -o -name '*.bridge.json')"
check "datele rămân" test -f "$old/users/ana.enc" -a -d "$DATA"
check "dezinstalarea repetată reușește" run --uninstall
printf '[Desktop Entry]\nExec=/other/PQCWallet\n' >"$MENU"
run --uninstall >/dev/null
check "o scurtătură către alt program rămâne" test -f "$MENU"
check "opțiune necunoscută refuzată" refused run --force

((failures == 0)) && echo "All installation tests passed"
exit "$((failures > 0))"
