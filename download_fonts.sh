#!/usr/bin/env bash

# Descarcă fonturile libere folosite de PQC Wallet, din surse oficiale.
# Versiunile sunt fixate, iar fiecare fișier este verificat prin SHA-256.

set -Eeuo pipefail

FONTS_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)/fonts"
ROBOTO_ZIP="https://github.com/googlefonts/roboto-3-classic/releases/download/v3.016/Roboto_v3.016.zip"
ROBOTO_RAW="https://raw.githubusercontent.com/googlefonts/roboto-3-classic/v3.016"
OPENSANS_RAW="https://raw.githubusercontent.com/googlefonts/opensans/6cbc400d4855abee59d85c4ed871d510399bce7b"
DEJAVU_ZIP="https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/dejavu-fonts-ttf-2.37.zip"

for required_command in curl sha256sum unzip; do
    command -v "$required_command" >/dev/null 2>&1 || {
        printf 'Eroare: comanda "%s" nu este instalată.\n' "$required_command" >&2
        exit 1
    }
done

mkdir -p "$FONTS_DIR"
WORK_DIR="$(mktemp -d)"
trap 'rm -rf -- "$WORK_DIR"' EXIT
FAILED=0

# install_font FIȘIER SHA256 URL [CALE_ÎN_ARHIVĂ]
install_font() {
    local filename="$1" checksum="$2" url="$3" member="${4:-}"
    local target="$FONTS_DIR/$filename" download candidate

    if [[ -f "$target" ]] && sha256sum --status -c <<<"$checksum  $target"; then
        printf 'Există deja: %s\n' "$filename"
        return
    fi

    # --fail: o pagină de eroare HTTP nu este salvată ca font.
    download="$WORK_DIR/$(sha256sum <<<"$url" | cut -c1-16)"
    candidate="$WORK_DIR/$filename.new"
    if [[ ! -f "$download" ]] && \
        ! curl --fail --silent --show-error --location --max-time 120 \
            --output "$download" "$url"; then
        rm -f -- "$download"
        printf 'Eroare la descărcare: %s\n' "$filename" >&2
        FAILED=1
        return
    fi
    if [[ -n "$member" ]]; then
        unzip -p "$download" "$member" >"$candidate" || true
    else
        cp -- "$download" "$candidate"
    fi
    if ! sha256sum --status -c <<<"$checksum  $candidate"; then
        printf 'Sumă de control greșită, fișier ignorat: %s\n' "$filename" >&2
        FAILED=1
        return
    fi
    install -m 644 -- "$candidate" "$target"
    printf 'Instalat: %s\n' "$filename"
}

install_font DejaVuSans.ttf 7da195a74c55bef988d0d48f9508bd5d849425c1770dba5d7bfc6ce9ed848954 \
    "$DEJAVU_ZIP" dejavu-fonts-ttf-2.37/ttf/DejaVuSans.ttf
install_font DejaVuSans-Bold.ttf e6476c1b80502924294eed40894c5b18e06c181444ca953e5334262df9c27724 \
    "$DEJAVU_ZIP" dejavu-fonts-ttf-2.37/ttf/DejaVuSans-Bold.ttf
install_font Roboto-Regular.ttf 39548fd9d6250717a5fcfe00b1b0ade234c1f5be8a40818c37e995c13c844df1 \
    "$ROBOTO_ZIP" unhinted/static/Roboto-Regular.ttf
install_font Roboto-Bold.ttf 15216b8c5fd9ccfe4ecfc316eb8038ecb556814cea2f1eabda4c9d41e434becb \
    "$ROBOTO_ZIP" unhinted/static/Roboto-Bold.ttf
install_font Roboto-LICENSE.txt 061402327a96aadb0bfb694a960ed289ecd38d383e396243831ab81feb109c41 \
    "$ROBOTO_RAW/OFL.txt"
install_font OpenSans-Regular.ttf c53aceea2dcf5b4098099c0c4d0a061d17e178a049317b42a422b1a9f7f8eb59 \
    "$OPENSANS_RAW/fonts/ttf/OpenSans-Regular.ttf"
install_font OpenSans-Bold.ttf 27da758f4dcac9a65abe914c13b463b42982b9909bc65713424099f4810bd1e6 \
    "$OPENSANS_RAW/fonts/ttf/OpenSans-Bold.ttf"
install_font OpenSans-LICENSE.txt 01cd5ffb3a528c219a86e49a814c6c53bd8a69b9a3c305dd237074ba1c811af7 \
    "$OPENSANS_RAW/OFL.txt"

if ((FAILED)); then
    printf 'Unele fonturi nu au putut fi instalate.\n' >&2
    exit 1
fi
printf 'Toate fonturile sunt valide. Repornește aplicația pentru a le folosi.\n'
