#!/usr/bin/env bash
# Pregătește extensia pentru fiecare tip de browser: sursa comună și manifestul potrivit.
# Fără pachete descărcate și fără cod generat.

set -Eeuo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
OUTPUT="${1:-$SCRIPT_DIR/../build/browser_extension}"

for target in chromium firefox; do
    mkdir -p -- "$OUTPUT/$target/icons"
    cp -- "$SCRIPT_DIR"/src/* "$OUTPUT/$target/"
    cp -- "$SCRIPT_DIR/manifests/$target.json" "$OUTPUT/$target/manifest.json"
    for size in 16 32 64 256; do
        cp -- "$SCRIPT_DIR/../assets/pqcwallet-icon-$size.png" "$OUTPUT/$target/icons/$size.png"
    done
    printf '%s: %s\n' "$target" "$(cd -- "$OUTPUT/$target" && pwd -P)"
done
