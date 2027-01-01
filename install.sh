#!/usr/bin/env bash
# Instalează PQCWallet, legătura cu browserele și pregătește extensia, numai pentru
# utilizatorul curent. Nu cere și nu acceptă drepturi de administrator.

set -Eeuo pipefail

usage() {
    cat <<EOF
Utilizare:
  $(basename -- "$0") [--data DIRECTOR] [--from DIRECTOR]   compilează și instalează
  $(basename -- "$0") --status                              arată ce este instalat
  $(basename -- "$0") --uninstall                           elimină programele, nu și datele

Opțiuni:
  --data DIRECTOR  unde își ține aplicația seifurile, arhivele și setările. Implicit:
                   directorul folosit până acum; la prima instalare, ~/.local/share/pqcwallet.
                   Datele existente nu sunt mutate.
  --from DIRECTOR  instalează programele deja compilate acolo, fără compilare.
EOF
}

fail() {
    printf 'Eroare: %s\n' "$*" >&2
    exit 1
}

PROJECT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
BUILD="$PROJECT/build/release"
EXTENSION="$PROJECT/build/browser_extension"
COMPILE=1
# Versiunea testată; una mai veche din /usr/local ar fi găsită la fel de ușor.
readonly LIBOQS_VERSION="0.17.0"
DATA=""
ACTION=install
while (($# > 0)); do
    case "$1" in
        --data)
            (($# >= 2)) && [[ -n "$2" ]] || fail "--data necesită un director."
            DATA="$(realpath -m -- "$2")"
            shift 2
            ;;
        --from)
            (($# >= 2)) && [[ -d "$2" ]] || fail "--from necesită un director existent."
            BUILD="$(realpath -- "$2")"
            EXTENSION="$BUILD/browser_extension"
            COMPILE=0
            shift 2
            ;;
        --status) ACTION=status; shift ;;
        --uninstall) ACTION=uninstall; shift ;;
        -h | --help) usage; exit 0 ;;
        *) fail "opțiune necunoscută: $1" ;;
    esac
done

((EUID != 0)) || fail "rulează ca utilizator obișnuit, fără sudo."
[[ "${HOME:-}" == /?* && -d "$HOME" ]] || fail "HOME nu este un director valid."

readonly APP_DIR="$HOME/.local/lib/pqcwallet"
readonly APP="$APP_DIR/PQCWallet"
readonly ICON="$APP_DIR/pqcwallet-icon.png"
readonly SHORTCUT="PQCWallet.desktop"
readonly MENU="$HOME/.local/share/applications/$SHORTCUT"
DESKTOP="$(xdg-user-dir DESKTOP 2>/dev/null || printf '%s' "$HOME/Desktop")/$SHORTCUT"
readonly DESKTOP

write_atomic() { # mod, destinație; conținutul vine din stdin
    local temporary
    temporary="$(mktemp -- "$2.XXXXXX")"
    if ! { cat >"$temporary" && chmod -- "$1" "$temporary" && mv -fT -- "$temporary" "$2"; }; then
        rm -f -- "${temporary:?}"
        fail "nu pot scrie $2"
    fi
}

# Directorul din scurtătura existentă: acolo sunt datele folosite până acum.
saved_data() {
    local file path
    for file in "$MENU" "$DESKTOP"; do
        [[ -f "$file" ]] || continue
        path="$(sed -n 's/^Path=//p' -- "$file" | head -n 1)"
        if [[ "$path" == /* && -d "$path" ]]; then
            printf '%s' "$path"
            return
        fi
    done
}

is_ours() { # scurtătură care pornește programul instalat
    [[ -f "$1" ]] && grep -qxF -- "Exec=\"$APP\"" "$1"
}

is_running() {
    local process
    for process in $(pgrep -u "$EUID" -x PQCWallet || true); do
        [[ "$(readlink -- "/proc/$process/exe" 2>/dev/null)" != "$APP"* ]] || return 0
    done
    return 1
}

cached() { # variabilă, fișier CMakeCache.txt
    [[ ! -f "$2" ]] || sed -n "s/^$1:[A-Z]*=//p" -- "$2"
}

compile() {
    local options=(-DCMAKE_BUILD_TYPE=Release) library headers version
    if [[ ! -f "$BUILD/CMakeCache.txt" && ! -d "$PROJECT/liboqs/build" ]]; then
        # liboqs ales deja pentru proiect, în altă parte
        library="$(cached OQS_LIBRARY "$PROJECT/build/CMakeCache.txt")"
        headers="$(cached OQS_INCLUDE_DIR "$PROJECT/build/CMakeCache.txt")"
        if [[ -f "$library" && -d "$headers" ]]; then
            options+=("-DOQS_LIBRARY=$library" "-DOQS_INCLUDE_DIR=$headers")
        fi
    fi
    cmake -S "$PROJECT" -B "$BUILD" "${options[@]}" >/dev/null ||
        fail "configurarea a eșuat. Verifică dependențele din README.md."
    headers="$(cached OQS_INCLUDE_DIR "$BUILD/CMakeCache.txt")"
    version="$(sed -n 's/^#define OQS_VERSION_TEXT "\(.*\)"$/\1/p' -- "$headers/oqs/oqsconfig.h")"
    if [[ "$version" != "$LIBOQS_VERSION" ]]; then
        fail "liboqs ${version:-necunoscut} din $headers; este necesară versiunea $LIBOQS_VERSION.
Compileaz-o în proiect, conform README.md, apoi șterge $BUILD/CMakeCache.txt și repetă."
    fi
    printf 'Compilez aplicația, cu liboqs %s...\n' "$version"
    cmake --build "$BUILD" --target PQCWallet pqcwallet-bridge --parallel 2
}

shortcut() {
    cat <<EOF
[Desktop Entry]
Version=1.0
Type=Application
Name=PQC Wallet
Comment=Password manager and encrypted archives
Exec="$APP"
Path=$DATA
Icon=$ICON
Terminal=false
StartupNotify=true
Categories=Utility;Security;
Keywords=wallet;passwords;encryption;
StartupWMClass=PQC Wallet - Post-Quantum Cryptography Wallet
EOF
}

install_all() {
    local previous file
    previous="$(saved_data)"
    if [[ -z "$DATA" ]]; then
        if [[ -n "$previous" ]]; then
            DATA="$previous"
        elif compgen -G "$PROJECT/users/*.enc" >/dev/null; then
            DATA="$PROJECT" # Aplicația a fost pornită din proiect
        else
            DATA="$HOME/.local/share/pqcwallet"
        fi
    fi
    # Căile ajung în fișiere .desktop și JSON, deci nu acceptăm caractere cu rol special.
    for file in "$HOME" "$DATA"; do
        [[ "$file" != *[\"\\\$\`%]* && "$file" != *[[:cntrl:]]* ]] ||
            fail "calea conține caractere neacceptate: $file"
    done

    if ((COMPILE)); then
        compile
    fi
    for file in PQCWallet pqcwallet-bridge; do
        [[ -f "$BUILD/$file" && -x "$BUILD/$file" ]] || fail "lipsește $BUILD/$file."
    done

    mkdir -p -- "$APP_DIR" "${MENU%/*}"
    write_atomic 755 "$APP" <"$BUILD/PQCWallet"
    write_atomic 644 "$ICON" <"$PROJECT/assets/pqcwallet-icon-256.png"
    if [[ ! -d "$DATA" ]]; then
        mkdir -p -- "${DATA%/*}"
        mkdir -m 700 -- "$DATA"
    fi
    if [[ ! -e "$DATA/fonts" ]]; then
        cp -r -- "$PROJECT/fonts" "$DATA/fonts"
    fi
    shortcut | write_atomic 755 "$MENU"
    # Iconița de pe desktop este actualizată, nu creată.
    [[ ! -f "$DESKTOP" ]] || shortcut | write_atomic 755 "$DESKTOP"
    printf 'Aplicația: %s\nDatele: %s\n' "$APP" "$DATA"

    "$PROJECT/browser_bridge/install.sh" --bridge "$BUILD/pqcwallet-bridge"
    "$PROJECT/browser_extension/build.sh" "$EXTENSION" >/dev/null

    if [[ -n "$previous" && "$previous" != "$DATA" ]]; then
        printf '\nAtenție: datele din %s nu au fost mutate; aplicația nu le mai vede.\n' "$previous"
    fi
    cat <<EOF

Gata. Pornește „PQC Wallet” din meniu; dacă era deschis, închide-l și pornește-l din nou.
Pentru browser:
  1. În PQCWallet: Settings, „Allow browsers on this computer to connect”.
  2. Chrome, Chromium, Brave: chrome://extensions, „Developer mode”, „Load unpacked”,
     $EXTENSION/chromium
     Dacă extensia este deja încărcată, apasă „Reload”.
  3. Firefox: about:debugging, „Load Temporary Add-on”,
     $EXTENSION/firefox/manifest.json
Ghid și riscuri: $PROJECT/documentation/BROWSER_GUIDE.md
EOF
}

status() {
    if [[ -x "$APP" ]]; then
        printf 'Aplicația: instalată\n'
        if [[ -f "$BUILD/PQCWallet" ]] && ! cmp -s -- "$BUILD/PQCWallet" "$APP"; then
            printf 'Versiunea instalată diferă de cea compilată; rulează din nou instalarea.\n'
        fi
    else
        printf 'Aplicația: neinstalată\n'
    fi
    local data
    data="$(saved_data)"
    printf 'Datele: %s\n' "${data:-necunoscut, nu există scurtătură}"
    printf '\nLegătura cu browserele\n'
    "$PROJECT/browser_bridge/install.sh" --bridge "$BUILD/pqcwallet-bridge" --status
}

uninstall() {
    ! is_running || fail "închide întâi PQCWallet."
    local data file
    data="$(saved_data)"
    for file in "$MENU" "$DESKTOP"; do
        if is_ours "$file"; then
            rm -f -- "${file:?}"
            printf 'Eliminat: %s\n' "$file"
        fi
    done
    for file in "$APP" "$ICON"; do
        if [[ -e "$file" || -L "$file" ]]; then
            rm -f -- "${file:?}"
            printf 'Eliminat: %s\n' "$file"
        fi
    done
    "$PROJECT/browser_bridge/install.sh" --uninstall
    cat <<EOF

Programele au fost eliminate. Datele tale NU au fost șterse${data:+: $data}
Elimină și extensia din pagina de extensii a fiecărui browser; astfel se șterge și jetonul ei.
EOF
}

case "$ACTION" in
    install) install_all ;;
    status) status ;;
    uninstall) uninstall ;;
esac
