#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
if [[ ! -f "$ROOT/vendor/unicorn/CMakeLists.txt" ]]; then
    git -C "$ROOT" submodule update --init --recursive
fi

detect_ndk() {
    local cand sdk
    for cand in "${ANDROID_NDK_HOME:-}" "${ANDROID_NDK_ROOT:-}" "${NDK_HOME:-}"; do
        if [[ -n "$cand" && -f "$cand/build/cmake/android.toolchain.cmake" ]]; then
            echo "$cand"
            return 0
        fi
    done

    for sdk in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "$HOME/Android/Sdk" "$HOME/Library/Android/sdk"; do
        [[ -n "$sdk" ]] || continue
        if [[ -d "$sdk/ndk" ]]; then
            cand="$(ls -d "$sdk"/ndk/* 2>/dev/null | sort -V | tail -n 1 || true)"
            if [[ -n "$cand" && -f "$cand/build/cmake/android.toolchain.cmake" ]]; then
                echo "$cand"
                return 0
            fi
        fi
        if [[ -f "$sdk/ndk-bundle/build/cmake/android.toolchain.cmake" ]]; then
            echo "$sdk/ndk-bundle"
            return 0
        fi
    done

    return 1
}

find_ndk_llvm_bin() {
    local ndk_dir="$1"
    local host_tag prebuilt
    for host_tag in linux-x86_64 darwin-arm64 darwin-x86_64 windows-x86_64; do
        prebuilt="$ndk_dir/toolchains/llvm/prebuilt/$host_tag/bin"
        if [[ -d "$prebuilt" ]]; then
            echo "$prebuilt"
            return 0
        fi
    done
    return 1
}

BUILD_TYPE="${CMAKE_BUILD_TYPE:-Release}"

if [[ "${1:-}" == "android" || "${1:-}" == "pack" ]]; then
    if ! NDK_DIR="$(detect_ndk)"; then
        echo "error: Android NDK not found. Set ANDROID_NDK_HOME (or install NDK under ANDROID_HOME/ndk)." >&2
        exit 1
    fi
    ABI="${ANDROID_ABI:-arm64-v8a}"
    [[ "$ABI" == "arm64-v8a" ]] || { echo "Only arm64-v8a is supported" >&2; exit 2; }
    echo "Using Android NDK: $NDK_DIR"
    echo "Build type: $BUILD_TYPE"
    OUT_SO="$ROOT/build/android-arm64/libsplyra_emu.so"
    cmake -S "$ROOT" -B "$ROOT/build/android-arm64" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$NDK_DIR/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a \
        -DANDROID_PLATFORM=android-24 \
        -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
        -DBUILD_TESTING=OFF
    cmake --build "$ROOT/build/android-arm64" --target splyra_emu
    if [[ "${NO_STRIP:-0}" != "1" && ( "$BUILD_TYPE" == "Release" || "$BUILD_TYPE" == "MinSizeRel" ) ]]; then
        if LLVM_BIN="$(find_ndk_llvm_bin "$NDK_DIR")" && [[ -x "$LLVM_BIN/llvm-strip" ]]; then
            "$LLVM_BIN/llvm-strip" --strip-unneeded "$OUT_SO"
        else
            echo "warning: llvm-strip not found under $NDK_DIR; leaving binary unstripped" >&2
        fi
    fi
    ls -lh "$OUT_SO"
    if [[ "${1:-}" == "pack" ]]; then
        python3 "$ROOT/scripts/pack.py" --so "$OUT_SO" --abi "$ABI" --out-dir "$ROOT/dist"
    fi
else
    echo "Build type: $BUILD_TYPE"
    cmake -S "$ROOT" -B "$ROOT/build/host" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
    cmake --build "$ROOT/build/host" --target splyra_emu
    ls -lh "$ROOT/build/host/libsplyra_emu.so"
fi
