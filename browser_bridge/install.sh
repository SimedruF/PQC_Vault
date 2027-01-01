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

# Nume | director care arată că browserul există | directorul manifestului | tip
readonly BROWSERS=(
    "Chrome|$HOME/.config/google-chrome|$HOME/.config/google-chrome/NativeMessagingHosts|chromium"
    "Chromium|$HOME/.config/chromium|$HOME/.config/chromium/NativeMessagingHosts|chromium"
    "Brave|$HOME/.config/BraveSoftware/Brave-Browser|$HOME/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts|chromium"
    "Firefox|$HOME/.mozilla|$HOME/.mozilla/native-messaging-hosts|firefox"
    "Firefox snap|$HOME/snap/firefox|$HOME/.mozilla/native-messaging-hosts|firefox"
)

write_atomic() { # mod, destinație; conținutul vine din stdin
    local temporary
    temporary="$(mktemp -- "$2.XXXXXX")"
    if ! { cat >"$temporary" && chmod -- "$1" "$temporary" && mv -fT -- "$temporary" "$2"; }; then
        rm -f -- "${temporary:?}"
        fail "nu pot scrie $2"
    fi
}

manifest() { # tip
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
  "path": "$INSTALLED_BRIDGE",
  "type": "stdio",
  $allowed
}
EOF
}

case "$ACTION" in
    install)
        [[ -f "$BRIDGE" && -x "$BRIDGE" ]] ||
            fail "nu găsesc $BRIDGE. Compilează întâi: cmake --build build --target pqcwallet-bridge"
        mkdir -p -- "$INSTALL_DIR"
        write_atomic 755 "$INSTALLED_BRIDGE" <"$BRIDGE"
        printf 'Program: %s\n' "$INSTALLED_BRIDGE"
        found=0
        for browser in "${BROWSERS[@]}"; do
            IFS='|' read -r name marker directory kind <<<"$browser"
            [[ -d "$marker" ]] || continue
            mkdir -p -- "$directory"
            manifest "$kind" | write_atomic 644 "$directory/$MANIFEST"
            printf '%s: %s\n' "$name" "$directory/$MANIFEST"
            found=$((found + 1))
        done
        ((found > 0)) || printf 'Nu am găsit niciun browser. Deschide-l o dată, apoi rulează din nou.\n'
        for name in chromium brave; do
            if [[ -d "$HOME/snap/$name" ]]; then
                printf 'Atenție: %s instalat ca snap nu poate folosi legătura; este necesară varianta .deb.\n' "$name"
            fi
        done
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
            IFS='|' read -r name marker directory kind <<<"$browser"
            [[ -d "$marker" ]] || continue
            state="neconfigurat"
            if [[ -f "$directory/$MANIFEST" ]]; then
                state="configurat"
                manifest "$kind" | cmp -s -- - "$directory/$MANIFEST" || state="manifest diferit"
            fi
            printf '%s: %s\n' "$name" "$state"
        done
        ;;
    uninstall)
        # Și pentru browserele eliminate între timp. Alte fișiere rămân neatinse.
        for browser in "${BROWSERS[@]}"; do
            IFS='|' read -r name marker directory kind <<<"$browser"
            if [[ -e "$directory/$MANIFEST" || -L "$directory/$MANIFEST" ]]; then
                rm -f -- "${directory:?}/${MANIFEST:?}"
                printf 'Eliminat: %s\n' "$directory/$MANIFEST"
            fi
        done
        if [[ -e "$INSTALLED_BRIDGE" || -L "$INSTALLED_BRIDGE" ]]; then
            rm -f -- "${INSTALLED_BRIDGE:?}"
            printf 'Eliminat: %s\n' "$INSTALLED_BRIDGE"
        fi
        rmdir -- "$INSTALL_DIR" 2>/dev/null || true
        ;;
esac
