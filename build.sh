#!/usr/bin/env bash
# Build this project in the ds3-arm Docker toolchain image.
# Image is defined at tools/docker/Dockerfile:  docker build -t ds3-arm tools/docker
#
# Run from Git Bash, from anywhere. Extra args are passed through to make:
#   ./build.sh              # build build/daisyseed3libtest.{elf,hex,bin}
#   ./build.sh -j8          # parallel
#   ./build.sh clean        # remove build/
#   ./build.sh libdaisy     # force a rebuild of libDaisy's static library
#   ./build.sh dump         # readelf/size the elf
set -euo pipefail

cd "$(dirname "$0")"

IMAGE=ds3-arm
# Docker on Windows needs a native path for -v; pwd -W gives one (MSYS/Git Bash).
REPO_W="$(pwd -W)"
JOBS="$(nproc 2>/dev/null || echo 4)"

run_make() {
    local workdir="$1"
    shift
    MSYS_NO_PATHCONV=1 docker run --rm -v "$REPO_W":/w -w "$workdir" "$IMAGE" make "$@"
}

# libDaisy's nested submodules (HAL driver, CMSIS, CMSIS-DSP, USB device lib)
# are a separate checkout from libs/libDaisy itself, and their absence shows up
# only as a confusing "No rule to make target .../stm32h7xx_hal.o".
if [ ! -f libs/libDaisy/Drivers/STM32H7xx_HAL_Driver/Src/stm32h7xx_hal.c ]; then
    echo "build.sh: libDaisy's own submodules are not checked out." >&2
    echo "build.sh: run:  git submodule update --init --recursive" >&2
    exit 1
fi

# The app links against -ldaisy; nothing in the app's Makefile builds it.
if [ ! -f libs/libDaisy/build/libdaisy.a ]; then
    echo "build.sh: libs/libDaisy/build/libdaisy.a is missing; building libDaisy first."
    run_make /w/libs/libDaisy -j"$JOBS"
fi

run_make /w "$@"
