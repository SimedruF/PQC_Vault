#!/usr/bin/env bash
# Builds PQCWallet.exe and its tests for Windows x64, on Linux, with every library inside.
# Needs the MinGW-w64 compiler with POSIX threads, cmake, ninja, make, perl, curl and git.
#
# build_windows.sh [OUTPUT]   Default: build/windows-mingw

set -Eeuo pipefail

PROJECT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
OUTPUT="$(realpath -m -- "${1:-$PROJECT/build/windows-mingw}")"
DEPS="$OUTPUT/deps"
PREFIX="$DEPS/install"
JOBS="${JOBS:-4}"
TOOLCHAIN="$PROJECT/release/mingw-w64.cmake"

OPENSSL=3.5.10
OPENSSL_SHA256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03

fetch() { # name, repository, tag, commit
    [[ -d "$DEPS/$1" ]] || git -c advice.detachedHead=false clone -q --branch "$3" --depth 1 \
        "https://github.com/$2.git" "$DEPS/$1"
    [[ "$(git -C "$DEPS/$1" rev-parse HEAD)" == "$4" ]] || { echo "$1: unexpected commit" >&2; exit 1; }
}
library() { # source directory, name of the result, options...
    local source="$1" result="$2"
    shift 2
    [[ ! -f "$PREFIX/lib/$result" ]] || return 0
    cmake -S "$source" -B "$source/build-windows" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=OFF "$@" >/dev/null
    cmake --build "$source/build-windows" --target install --parallel "$JOBS" >/dev/null
}

mkdir -p -- "$DEPS"
if [[ ! -f "$PREFIX/lib/libcrypto.a" ]]; then
    archive="$DEPS/openssl.tar.gz"
    curl -fsSL -o "$archive" \
        "https://github.com/openssl/openssl/releases/download/openssl-$OPENSSL/openssl-$OPENSSL.tar.gz"
    echo "$OPENSSL_SHA256  $archive" | sha256sum --check --quiet
    tar -xzf "$archive" -C "$DEPS"
    (cd "$DEPS/openssl-$OPENSSL"
     ./Configure mingw64 no-shared no-tests no-apps no-docs no-module \
         --cross-compile-prefix=x86_64-w64-mingw32- --prefix="$PREFIX" --libdir=lib >/dev/null
     make -j"$JOBS" >/dev/null 2>&1
     make install_dev >/dev/null 2>&1)
fi
fetch glfw glfw/glfw 3.4 7b6aead9fb88b3623e3b3725ebb42670cbe4c579
library "$DEPS/glfw" libglfw3.a -DGLFW_BUILD_DOCS=OFF -DGLFW_BUILD_TESTS=OFF \
    -DGLFW_BUILD_EXAMPLES=OFF
fetch zstd facebook/zstd v1.5.7 f8745da6ff1ad1e7bab384bd1f9d742439278e99
library "$DEPS/zstd/build/cmake" libzstd.a -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_SHARED=OFF \
    -DZSTD_BUILD_TESTS=OFF
fetch liboqs open-quantum-safe/liboqs 0.17.0 53cad902c0e2b9104de2497c0cf2c86d1f6a2b83
library "$DEPS/liboqs" liboqs.a -DOQS_BUILD_ONLY_LIB=ON -DOPENSSL_ROOT_DIR="$PREFIX"

cmake -S "$PROJECT" -B "$OUTPUT/app" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" -DCMAKE_PREFIX_PATH="$PREFIX" \
    -DOPENSSL_ROOT_DIR="$PREFIX" -DOPENSSL_USE_STATIC_LIBS=ON \
    -DOQS_LIBRARY="$PREFIX/lib/liboqs.a" -DOQS_INCLUDE_DIR="$PREFIX/include"
cmake --build "$OUTPUT/app" --parallel "$JOBS"
