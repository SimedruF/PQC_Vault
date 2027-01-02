#!/usr/bin/env bash
# Packs what build_linux.sh or build_windows.sh made, with the licenses of its libraries.
#
# package.sh linux|windows VERSION BUILD_OUTPUT TEST_RESULTS DESTINATION

set -Eeuo pipefail

(($# == 5)) || { sed -n '2,4p' "$0" >&2; exit 2; }
PROJECT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
SYSTEM="$1" VERSION="$2"
BUILD="$(realpath -- "$3")" RESULTS="$(realpath -- "$4")"
mkdir -p -- "$5"
DESTINATION="$(realpath -- "$5")"
[[ "$SYSTEM" == linux || "$SYSTEM" == windows ]] && [[ "$VERSION" =~ ^v[0-9][0-9A-Za-z.-]*$ ]] ||
    { echo "invalid system or version" >&2; exit 2; }
WORK="$(mktemp -d)"
trap 'rm -rf -- "${WORK:?}"' EXIT

NAME="PQCWallet-$VERSION-$SYSTEM-x64"
ROOT="$WORK/$NAME"
TESTS="$WORK/PQCWallet-$VERSION-tests-$SYSTEM-x64"
mkdir -p -- "$ROOT/licenses" "$TESTS"

license() { cp -- "$1" "$ROOT/licenses/$2"; }
license "$PROJECT/imgui/LICENSE.txt" DearImGui.txt
license "$PROJECT/third_party/ImGuiFileDialog/LICENSE" ImGuiFileDialog.txt
license "$PROJECT/third_party/ImGuiFileDialog/dirent/LICENSE" dirent.txt
license "$PROJECT/third_party/ImGuiFileDialog/stb/LICENSE" stb.txt
license "$PROJECT/third_party/ada/LICENSE-MIT" ada.txt
license "$PROJECT/third_party/nlohmann/LICENSE.MIT" nlohmann-json.txt
license "$BUILD/deps/liboqs/LICENSE.txt" liboqs.txt
cp -r -- "$PROJECT/fonts" "$ROOT/fonts"
cp -- "$RESULTS" "$TESTS/results.txt"

if [[ "$SYSTEM" == linux ]]; then
    mkdir -- "$ROOT/programs"
    cp -- "$BUILD/app/PQCWallet" "$BUILD/app/pqcwallet-bridge" "$ROOT/programs/"
    strip -- "$ROOT"/programs/*
    cp -r -- "$PROJECT/install.sh" "$PROJECT/browser_bridge" "$PROJECT/browser_extension" \
        "$PROJECT/documentation" "$PROJECT/assets" "$ROOT/"
    cp -- "$PROJECT/release/README-linux.txt" "$ROOT/README.txt"
    find "$BUILD/app" -maxdepth 1 -type f -name '*_test' -exec cp -t "$TESTS" -- {} +
    strip -- "$TESTS"/*_test
    for directory in "$ROOT" "$TESTS"; do
        tar -C "$WORK" --owner=0 --group=0 --sort=name -czf "$DESTINATION/${directory##*/}.tar.gz" \
            "${directory##*/}"
    done
    # The extension alone, for a browser on a computer that already has the application
    EXTENSION="PQCWallet-$VERSION-browser-extension"
    "$PROJECT/browser_extension/build.sh" "$WORK/$EXTENSION" >/dev/null
    python3 -m zipfile -c "$DESTINATION/$EXTENSION.zip" "$WORK/$EXTENSION"
else
    license "$BUILD/deps/openssl-3.5.10/LICENSE.txt" OpenSSL.txt
    license "$BUILD/deps/glfw/LICENSE.md" GLFW.txt
    license "$BUILD/deps/zstd/LICENSE" zstd.txt
    license /usr/share/doc/mingw-w64-common/copyright MinGW-w64.txt
    license /usr/share/doc/gcc-mingw-w64-base/copyright GCC-runtime.txt
    mkdir -- "$ROOT/browser_bridge"
    cp -- "$BUILD/app/PQCWallet.exe" "$ROOT/"
    cp -- "$BUILD/app/pqcwallet-bridge.exe" "$PROJECT"/browser_bridge/windows/*.json \
        "$ROOT/browser_bridge/"
    x86_64-w64-mingw32-strip -- "$ROOT/PQCWallet.exe" "$ROOT/browser_bridge/pqcwallet-bridge.exe"
    # cmd.exe needs the line ends of Windows
    sed 's/$/\r/' "$PROJECT/browser_bridge/windows/connect_browser.cmd" >"$ROOT/connect_browser.cmd"
    "$PROJECT/browser_extension/build.sh" "$ROOT/browser_extension" >/dev/null
    cp -- "$PROJECT/release/README-windows.txt" "$ROOT/README.txt"
    cp -- "$BUILD"/app/*_test.exe "$BUILD/app/pqcwallet-bridge.exe" "$TESTS/"
    x86_64-w64-mingw32-strip -- "$TESTS"/*.exe
    for directory in "$ROOT" "$TESTS"; do
        python3 -m zipfile -c "$DESTINATION/${directory##*/}.zip" "$directory"
    done
fi
