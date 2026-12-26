#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC_DIR="${SCRIPT_DIR}/native"
OUT_DIR="${1:-${SCRIPT_DIR}/libs/arm64-v8a}"

mkdir -p "${OUT_DIR}"

detect_ndk() {
    local cand sdk
    for cand in "${ANDROID_NDK_HOME:-}" "${ANDROID_NDK_ROOT:-}" "${NDK_HOME:-}"; do
        if [[ -n "${cand}" && -d "${cand}/toolchains/llvm/prebuilt" ]]; then
            echo "${cand}"
            return 0
        fi
    done

    for sdk in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}" "${HOME}/Android/Sdk" "${HOME}/Library/Android/sdk"; do
        [[ -n "${sdk}" ]] || continue
        if [[ -d "${sdk}/ndk" ]]; then
            cand="$(ls -d "${sdk}"/ndk/* 2>/dev/null | sort -V | tail -n 1 || true)"
            if [[ -n "${cand}" && -d "${cand}/toolchains/llvm/prebuilt" ]]; then
                echo "${cand}"
                return 0
            fi
        fi
        if [[ -d "${sdk}/ndk-bundle/toolchains/llvm/prebuilt" ]]; then
            echo "${sdk}/ndk-bundle"
            return 0
        fi
    done

    return 1
}

# Tool detection: explicit CLANG/LLD -> auto-detected Android NDK -> system clang/ld.lld
detect_tools() {
    if [[ -n "${CLANG:-}" && -n "${LLD:-}" ]]; then
        return
    fi

    local ndk_dir host_tag prebuilt
    if ndk_dir="$(detect_ndk)"; then
        for host_tag in linux-x86_64 darwin-arm64 darwin-x86_64 windows-x86_64; do
            prebuilt="${ndk_dir}/toolchains/llvm/prebuilt/${host_tag}/bin"
            if [[ -x "${prebuilt}/clang" && -x "${prebuilt}/ld.lld" ]]; then
                CLANG="${CLANG:-${prebuilt}/clang}"
                LLD="${LLD:-${prebuilt}/ld.lld}"
                return
            fi
        done
    fi

    CLANG="${CLANG:-$(command -v clang || true)}"
    LLD="${LLD:-$(command -v ld.lld || true)}"
    if [[ -z "${CLANG}" || -z "${LLD}" ]]; then
        echo "error: clang and ld.lld are required (set CLANG/LLD or ANDROID_NDK_HOME)" >&2
        exit 1
    fi
}

detect_tools

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "${TMP_DIR}"' EXIT

BASE_CFLAGS=(
    --target=aarch64-linux-android24
    -ffreestanding
    -fno-builtin
    -fPIC
    -O2
    -Wall
    -Wextra
    -Werror
    -I"${SRC_DIR}"
)

build_plain_lab() {
    local name="$1"
    local src="${SRC_DIR}/${name}.c"
    local obj="${TMP_DIR}/${name}.o"
    local out="${OUT_DIR}/lib${name}.so"

    "${CLANG}" "${BASE_CFLAGS[@]}" -fno-stack-protector -c -o "${obj}" "${src}"
    "${LLD}" -shared --export-dynamic --unresolved-symbols=ignore-all \
        -soname "lib${name}.so" -o "${out}" "${obj}"
}

echo "Using CLANG=${CLANG}"
echo "Using LLD=${LLD}"

build_plain_lab "lab02_xtea"
build_plain_lab "lab03_license"
build_plain_lab "lab04_callback"
build_plain_lab "lab05_bruteforce"

# Lab 06: dummy liblab06_env.so for a real DT_NEEDED entry + -fstack-protector-strong
"${CLANG}" "${BASE_CFLAGS[@]}" -fno-stack-protector -c \
    -o "${TMP_DIR}/lab06_env.o" "${SRC_DIR}/lab06_env.c"
"${LLD}" -shared --export-dynamic -soname "liblab06_env.so" \
    -o "${TMP_DIR}/liblab06_env.so" "${TMP_DIR}/lab06_env.o"

"${CLANG}" "${BASE_CFLAGS[@]}" -fstack-protector-strong -c \
    -o "${TMP_DIR}/lab06_crackme.o" "${SRC_DIR}/lab06_crackme.c"
"${LLD}" -shared --export-dynamic --unresolved-symbols=ignore-all \
    -soname "liblab06_crackme.so" \
    -L"${TMP_DIR}" -llab06_env \
    -o "${OUT_DIR}/liblab06_crackme.so" "${TMP_DIR}/lab06_crackme.o"

echo "Built Emu Lab libraries in ${OUT_DIR}:"
ls -lh "${OUT_DIR}"/liblab0*.so
