#!/usr/bin/env bash
# Randează iconița din assets/render_icon.py și scrie toate dimensiunile.
# Necesită Blender și ImageMagick; nu este nevoie de el la compilare sau instalare.
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

for tool in blender convert; do
    command -v "$tool" >/dev/null || { echo "Lipsește $tool." >&2; exit 1; }
done

WORK="$(mktemp -d)"
readonly WORK
trap 'rm -rf -- "${WORK:?}"' EXIT

render() {
    nice blender --background --factory-startup --python-exit-code 1 \
        --python assets/render_icon.py -- "$@" >"$WORK/log" 2>&1 ||
        { cat "$WORK/log" >&2; exit 1; }
    [ -s "$1" ] || { cat "$WORK/log" >&2; exit 1; }
}

resize() { # SURSĂ DIMENSIUNE DESTINAȚIE
    convert "$1" -filter Lanczos -resize "$2x$2" -strip -depth 8 "PNG32:$3"
}

echo "Randare (aproximativ un minut)..."
render "$WORK/large.png"
render "$WORK/small.png" small

resize "$WORK/small.png" 16 assets/pqcwallet-icon-16.png
resize "$WORK/small.png" 32 assets/pqcwallet-icon-32.png
resize "$WORK/large.png" 64 assets/pqcwallet-icon-64.png
resize "$WORK/large.png" 128 assets/pqcwallet-icon.png
resize "$WORK/large.png" 256 assets/pqcwallet-icon-256.png
convert assets/pqcwallet-icon-16.png assets/pqcwallet-icon-32.png assets/pqcwallet-icon-64.png \
    assets/pqcwallet-icon.png assets/pqcwallet-icon-256.png assets/pqcwallet-icon.ico

echo "Gata: assets/pqcwallet-icon*.png și assets/pqcwallet-icon.ico"
