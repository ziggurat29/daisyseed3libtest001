# ds3-arm: ARM bare-metal toolchain for the Daisy Seed 3.
# Deliberately separate from other images.
#
#   docker build -t ds3-arm tools/docker
#   docker run --rm -v "$PWD":/w -w /w ds3-arm make ...
FROM debian:trixie-slim

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib \
        binutils-arm-none-eabi make cmake python3 git ca-certificates \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /w
