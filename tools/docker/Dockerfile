# ds3-arm: ARM bare-metal toolchain for the Daisy Seed 3.
# Deliberately separate from other images.
#
#   docker build -t ds3-arm tools/docker
#   docker run --rm -v "$PWD":/w -w /w ds3-arm make ...
FROM debian:trixie-slim

# Debian dropped gdb-arm-none-eabi; gdb-multiarch is the replacement and
# auto-detects the ARM target from the ELF. The symlink is so that libDaisy's
# core/Makefile, which invokes $(PREFIX)gdb, finds it under the expected name.
# netcat-openbsd is for that same Makefile's `nc -z` reachability probe.
#
# gdb here only speaks the GDB remote protocol over TCP to an openocd running on
# the HOST -- Docker Desktop on Windows cannot pass the ST-LINK's USB through to
# a container. See debug.sh and debug/openocd.cfg.
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
        gcc-arm-none-eabi libnewlib-arm-none-eabi libstdc++-arm-none-eabi-newlib \
        binutils-arm-none-eabi make cmake python3 git ca-certificates \
        gdb-multiarch netcat-openbsd \
 && rm -rf /var/lib/apt/lists/* \
 && ln -s /usr/bin/gdb-multiarch /usr/bin/arm-none-eabi-gdb

WORKDIR /w
