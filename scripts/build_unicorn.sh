#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ ! -f "$ROOT/vendor/unicorn/CMakeLists.txt" ]]; then
    git -C "$ROOT" submodule update --init --recursive
fi

if [[ "${1:-}" == "android" ]]; then
    : "${ANDROID_NDK_HOME:?Set ANDROID_NDK_HOME to an installed Android NDK}"
    ABI="${ANDROID_ABI:-arm64-v8a}"
    [[ "$ABI" == "arm64-v8a" ]] || { echo "Only arm64-v8a is supported" >&2; exit 2; }
    cmake -S "$ROOT" -B "$ROOT/build/android-arm64" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-24 -DCMAKE_BUILD_TYPE=Release
    cmake --build "$ROOT/build/android-arm64" --target splyra_emu
else
    cmake -S "$ROOT" -B "$ROOT/build/host" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
    cmake --build "$ROOT/build/host" --target splyra_emu
fi
