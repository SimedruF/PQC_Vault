#!/usr/bin/env bash
# Instalează sau elimină legătura dintre browser și PQCWallet, numai pentru
# utilizatorul curent. Nu cere și nu acceptă drepturi de administrator.

set -Eeuo pipefail

readonly HOST_NAME="ro.pqcwallet.bridge"
# Singurele extensii care pot porni programul. Identificatorul Chromium rezultă din
# cheia publică din browser_bridge/README.md.
readonly CHROMIUM_EXTENSION_ID="fbjfbfppdmjogofdlcimdomalooenobp"
readonly FIREFOX_EXTENSION_ID="extension@pqcwallet.local"

usage() {
    cat <<EOF
Utilizare:
  $(basename -- "$0") [--bridge FIȘIER]   instalează programul și manifestele
  $(basename -- "$0") --status            arată ce este instalat, fără modificări
  $(basename -- "$0") --uninstall         elimină programul și manifestele

Sunt configurate numai browserele găsite: Chrome, Chromium, Brave și Firefox.
Implicit este folosit build/pqcwallet-bridge. Rulează din nou după actualizare.
EOF
}

fail() {
    printf 'Eroare: %s\n' "$*" >&2
    exit 1
}

ACTION=install
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
BRIDGE="$SCRIPT_DIR/../build/pqcwallet-bridge"
while (($# > 0)); do
    case "$1" in
        --bridge)
            (($# >= 2)) || fail "--bridge necesită un fișier."
            BRIDGE="$2"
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
# Calea ajunge într-un fișier JSON, deci nu acceptăm caractere cu rol special.
[[ "$HOME" != *[\"\\]* && "$HOME" != *[[:cntrl:]]* ]] || fail "HOME conține caractere neacceptate."

readonly INSTALL_DIR="$HOME/.local/lib/pqcwallet"
readonly INSTALLED_BRIDGE="$INSTALL_DIR/pqcwallet-bridge"
readonly MANIFEST="$HOST_NAME.json"

# Un browser instalat ca snap poate porni programe și deschide socketuri numai din directorul
# lui, deci are propria copie a programului. PQCWallet deschide acolo un al doilea socket.
readonly SNAP_CHROMIUM="$HOME/snap/chromium/common"
readonly SNAP_BRAVE="$HOME/snap/brave"
readonly BRAVE_HOSTS=".config/BraveSoftware/Brave-Browser"

# Nume | director care arată că browserul există | directorul manifestului | tip |
# directorul programului
BROWSERS=(
    "Chrome|$HOME/.config/google-chrome|$HOME/.config/google-chrome/NativeMessagingHosts|chromium|$INSTALL_DIR"
    "Chromium|$HOME/.config/chromium|$HOME/.config/chromium/NativeMessagingHosts|chromium|$INSTALL_DIR"
    "Brave|$HOME/$BRAVE_HOSTS|$HOME/$BRAVE_HOSTS/NativeMessagingHosts|chromium|$INSTALL_DIR"
    "Firefox|$HOME/.mozilla|$HOME/.mozilla/native-messaging-hosts|firefox|$INSTALL_DIR"
    "Firefox snap|$HOME/snap/firefox|$HOME/.mozilla/native-messaging-hosts|firefox|$INSTALL_DIR"
    "Chromium snap|$SNAP_CHROMIUM/chromium|$SNAP_CHROMIUM/chromium/NativeMessagingHosts|chromium|$SNAP_CHROMIUM/pqcwallet"
    "Brave snap|$SNAP_BRAVE/current/$BRAVE_HOSTS|$SNAP_BRAVE/current/$BRAVE_HOSTS/NativeMessagingHosts|chromium|$SNAP_BRAVE/common/pqcwallet"
)
if [[ "$ACTION" == uninstall ]]; then
    # La actualizare, snapd copiază datele Brave, deci și manifestul, în altă revizie.
    for revision in "$SNAP_BRAVE"/[0-9]*; do
        BROWSERS+=("Brave snap|$revision|$revision/$BRAVE_HOSTS/NativeMessagingHosts|chromium|$SNAP_BRAVE/common/pqcwallet")
    done
fi
readonly BROWSERS

write_atomic() { # mod, destinație; conținutul vine din stdin
    local temporary
    temporary="$(mktemp -- "$2.XXXXXX")"
    if ! { cat >"$temporary" && chmod -- "$1" "$temporary" && mv -fT -- "$temporary" "$2"; }; then
        rm -f -- "${temporary:?}"
        fail "nu pot scrie $2"
    fi
}

install_program() { # director
    [[ ! -L "$1" ]] || fail "$1 este o legătură simbolică."
    mkdir -p -- "$1"
    write_atomic 755 "$1/pqcwallet-bridge" <"$BRIDGE"
    printf 'Program: %s\n' "$1/pqcwallet-bridge"
}

manifest() { # tip, directorul programului
    local allowed
    if [[ "$1" == chromium ]]; then
        allowed="\"allowed_origins\": [\"chrome-extension://$CHROMIUM_EXTENSION_ID/\"]"
    else
        allowed="\"allowed_extensions\": [\"$FIREFOX_EXTENSION_ID\"]"
    fi
    cat <<EOF
{
  "name": "$HOST_NAME",
  "description": "PQC Wallet bridge",
  "path": "$2/pqcwallet-bridge",
  "type": "stdio",
  $allowed
}
EOF
}

case "$ACTION" in
    install)
        [[ -f "$BRIDGE" && -x "$BRIDGE" ]] ||
            fail "nu găsesc $BRIDGE. Compilează întâi: cmake --build build --target pqcwallet-bridge"
        install_program "$INSTALL_DIR"
        found=0
        snap=0
        for browser in "${BROWSERS[@]}"; do
            IFS='|' read -r name marker directory kind program <<<"$browser"
            [[ -d "$marker" ]] || continue
            if [[ "$program" != "$INSTALL_DIR" ]]; then
                install_program "$program"
                chmod 700 -- "$program"
                snap=1
            fi
            mkdir -p -- "$directory"
            manifest "$kind" "$program" | write_atomic 644 "$directory/$MANIFEST"
            printf '%s: %s\n' "$name" "$directory/$MANIFEST"
            found=$((found + 1))
        done
        ((found > 0)) || printf 'Nu am găsit niciun browser. Deschide-l o dată, apoi rulează din nou.\n'
        ((snap == 0)) || printf 'Pentru browserele snap, repornește PQCWallet.\n'
        ;;
    status)
        if [[ -x "$INSTALLED_BRIDGE" ]]; then
            printf 'Program: instalat\n'
            if [[ -f "$BRIDGE" ]] && ! cmp -s -- "$BRIDGE" "$INSTALLED_BRIDGE"; then
                printf 'Versiunea instalată diferă de cea compilată; rulează din nou instalarea.\n'
            fi
        else
            printf 'Program: lipsește\n'
        fi
        for browser in "${BROWSERS[@]}"; do
            IFS='|' read -r name marker directory kind program <<<"$browser"
            [[ -d "$marker" ]] || continue
            state="neconfigurat"
            if [[ -f "$directory/$MANIFEST" ]]; then
                state="configurat"
                manifest "$kind" "$program" | cmp -s -- - "$directory/$MANIFEST" ||
                    state="manifest diferit"
                [[ -x "$program/pqcwallet-bridge" ]] || state="programul lipsește"
                if [[ "$program" != "$INSTALL_DIR" && "$state" == configurat ]] &&
                    ! cmp -s -- "$program/pqcwallet-bridge" "$INSTALLED_BRIDGE"; then
                    state="program diferit; rulează din nou instalarea"
                fi
            fi
            printf '%s: %s\n' "$name" "$state"
        done
        ;;
    uninstall)
        # Și pentru browserele eliminate între timp. Alte fișiere rămân neatinse.
        for browser in "${BROWSERS[@]}"; do
            IFS='|' read -r name marker directory kind program <<<"$browser"
            if [[ -e "$directory/$MANIFEST" || -L "$directory/$MANIFEST" ]]; then
                rm -f -- "${directory:?}/${MANIFEST:?}"
                printf 'Eliminat: %s\n' "$directory/$MANIFEST"
            fi
            if [[ -e "$program/pqcwallet-bridge" || -L "$program/pqcwallet-bridge" ]]; then
                rm -f -- "${program:?}/pqcwallet-bridge"
                printf 'Eliminat: %s\n' "$program/pqcwallet-bridge"
            fi
            if [[ "$program" != "$INSTALL_DIR" && -S "$program/browser.sock" ]]; then
                rm -f -- "${program:?}/browser.sock" # Lăsat de aplicație, dacă rulează
            fi
            rmdir -- "$program" 2>/dev/null || true
        done
        ;;
esac
