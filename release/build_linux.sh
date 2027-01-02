#!/usr/bin/env bash
# Builds PQCWallet and its tests for Linux x64, with the pinned liboqs inside. The release is
# built on Ubuntu 22.04 with GCC 12 (CC and CXX), so that it also runs on newer systems.
#
# build_linux.sh [OUTPUT]   Default: build/linux-release

set -Eeuo pipefail

PROJECT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
OUTPUT="$(realpath -m -- "${1:-$PROJECT/build/linux-release}")"
OQS="$OUTPUT/deps/liboqs"
JOBS="${JOBS:-4}"

mkdir -p -- "$OUTPUT/deps"
[[ -d "$OQS" ]] || git -c advice.detachedHead=false clone -q --branch 0.17.0 --depth 1 \
    https://github.com/open-quantum-safe/liboqs.git "$OQS"
[[ "$(git -C "$OQS" rev-parse HEAD)" == 53cad902c0e2b9104de2497c0cf2c86d1f6a2b83 ]] ||
    { echo "liboqs: unexpected commit" >&2; exit 1; }
if [[ ! -f "$OQS/build/lib/liboqs.a" ]]; then
    cmake -S "$OQS" -B "$OQS/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DOQS_BUILD_ONLY_LIB=ON -DBUILD_SHARED_LIBS=OFF >/dev/null
    cmake --build "$OQS/build" --parallel "$JOBS" >/dev/null
fi
cmake -S "$PROJECT" -B "$OUTPUT/app" -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
    -DOQS_LIBRARY="$OQS/build/lib/liboqs.a" -DOQS_INCLUDE_DIR="$OQS/build/include"
cmake --build "$OUTPUT/app" --parallel "$JOBS"
