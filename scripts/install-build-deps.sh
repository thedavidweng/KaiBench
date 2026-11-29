#!/usr/bin/env bash
set -euo pipefail

prefix="${1:?Usage: install-build-deps.sh PREFIX [CMake options for zstd...]}"
shift
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cd "$work"

fetch() {
    curl -fsSL --retry 3 -o "$2" "$1"
    printf '%s  %s\n' "$3" "$2" | sha256sum --check
}

fetch https://github.com/Kitware/CMake/releases/download/v4.5.1/cmake-4.5.1-linux-x86_64.tar.gz \
    cmake.tar.gz 83b71181fb62b4fe8f26067a9321448572e7a43bd04ff6c7f54a24c33698f16d
fetch https://github.com/ninja-build/ninja/releases/download/v1.13.2/ninja-linux.zip \
    ninja.zip 5749cbc4e668273514150a80e387a957f933c6ed3f5f11e03fb30955e2bbead6
fetch https://github.com/meta/zstd/releases/download/v1.6.0/zstd-1.6.0.tar.gz \
    zstd.tar.gz 2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8

mkdir -p "$prefix/bin"
tar -xzf cmake.tar.gz -C "$prefix" --strip-components=1
unzip -q -o ninja.zip -d "$prefix/bin"
tar -xzf zstd.tar.gz

export PATH="$prefix/bin:$PATH"
cmake --version
ninja --version
jobs="${KAIBENCH_BUILD_JOBS:-}"
if [[ -z "$jobs" ]]; then
    jobs=4
    if command -v nproc >/dev/null 2>&1; then
        n="$(nproc)"
        if [[ "$n" -lt "$jobs" ]]; then
            jobs="$n"
        fi
    fi
    if [[ -r /proc/meminfo ]]; then
        mem_kb="$(awk '/MemTotal:/ {print $2}' /proc/meminfo)"
        if [[ -n "$mem_kb" && "$mem_kb" -lt 4194304 ]]; then
            jobs=1
        fi
    fi
fi

cmake -S zstd-1.6.0/build/cmake -B build-zstd -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib \
    -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON "$@"
cmake --build build-zstd --parallel "$jobs"
cmake --install build-zstd
