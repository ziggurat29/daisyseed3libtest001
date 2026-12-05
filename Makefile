# daisyseed3libtest: testing configuration of libDaisy on the Daisy Seed 3.
#
# Build in Docker from Git Bash:   ./build.sh
# or inside the toolchain image:   make
#
# Toolchain flags, -D defines, include paths, startup code and the linker
# script all come from libDaisy's core/Makefile, which this file includes.
# Deliberately NOT duplicated here: libDaisy's set is the authoritative one,
# and a hand-rolled copy silently drifts (e.g. HSE_VALUE, which the Seed 3
# needs at 16000000, not the HAL's 25 MHz default).

TARGET = daisyseed3libtest

LIBDAISY_DIR     = libs/libDaisy
SYSTEM_FILES_DIR = $(LIBDAISY_DIR)/core

CPP_SOURCES = src/main.cpp src/t0_need_for_speed.cpp src/t1_qspi_wedgie.cpp src/t2_sdram_refresh.cpp src/t3_sdram_row_timing.cpp

C_INCLUDES += -Isrc

# Per-build defines, so a proof and its remedy are the same source built twice
# rather than an edit in between. Run ./build.sh clean first, since changing
# this does not by itself invalidate the objects. For example:
#   ./build.sh clean && ./build.sh EXTRA_DEFS=-DFIX_SYSCFG_CLK=1
EXTRA_DEFS ?=
C_DEFS += $(EXTRA_DEFS)

# APP_TYPE selects the linker script and the flash destination:
#   BOOT_NONE   internal flash @ 0x08000000, core/STM32H750IB_flash.lds (default)
#   BOOT_SRAM   Daisy bootloader -> SRAM,    core/STM32H750IB_sram.lds
#   BOOT_QSPI   Daisy bootloader -> QSPI,    core/STM32H750IB_qspi.lds
APP_TYPE ?= BOOT_NONE

include $(SYSTEM_FILES_DIR)/Makefile

# libDaisy's static library (libs/libDaisy/build/libdaisy.a) is a link-time
# prerequisite but is not tracked by the rules above. Build it once, and again
# after the submodule moves. build.sh does this automatically on first use.
.PHONY: libdaisy
libdaisy:
	$(MAKE) -C $(LIBDAISY_DIR)

.PHONY: dump
dump: $(BUILD_DIR)/$(TARGET).elf
	$(PREFIX)readelf -h -S $<
	$(SZ) -A $<
