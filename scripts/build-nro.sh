#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${KAIBENCH_NRO_BUILD_DIR:-build-ns2}"
DOCKER_IMAGE="${KAIBENCH_DEVKIT_IMAGE:-kaibench-ns2:latest}"

if [[ -n "${DEVKITPRO:-}" && -f "${DEVKITPRO}/libounce/cmake/Switch2.cmake" ]]; then
    echo "Building kaibench.nro using local DEVKITPRO=${DEVKITPRO}"
    "${ROOT_DIR}/scripts/compile-shaders.sh" --check
    cmake -S "${ROOT_DIR}" -B "${ROOT_DIR}/${BUILD_DIR}" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="${DEVKITPRO}/libounce/cmake/Switch2.cmake" \
        -DKAIBENCH_BUILD_TESTS=OFF \
        -DKAIBENCH_WARNINGS_AS_ERRORS=ON
    cmake --build "${ROOT_DIR}/${BUILD_DIR}"
else
    if ! command -v docker >/dev/null 2>&1; then
        echo "Error: neither local DEVKITPRO/libounce nor docker is available." >&2
        exit 1
    fi
    DOCKER_PLATFORM_ARGS=()
    case "$(uname -m)" in
        arm64|aarch64)
            DOCKER_PLATFORM_ARGS=(--platform linux/amd64)
            ;;
    esac
    echo "Building kaibench.nro using Docker image ${DOCKER_IMAGE}"
    docker run --rm \
        "${DOCKER_PLATFORM_ARGS[@]}" \
        --user "$(id -u):$(id -g)" \
        -e HOME=/tmp \
        -v "${ROOT_DIR}:/work" \
        -w /work \
        "${DOCKER_IMAGE}" \
        bash -c 'set -euo pipefail
            . /opt/devkitpro/switch2vars.sh
            /work/scripts/compile-shaders.sh --check
            cmake -S /work -B "$1" -G Ninja \
                -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/libounce/cmake/Switch2.cmake \
                -DKAIBENCH_BUILD_TESTS=OFF \
                -DKAIBENCH_WARNINGS_AS_ERRORS=ON
            cmake --build "$1"' bash "/work/${BUILD_DIR}"
fi

test -f "${ROOT_DIR}/${BUILD_DIR}/kaibench.nro"
echo "Built: ${ROOT_DIR}/${BUILD_DIR}/kaibench.nro"
