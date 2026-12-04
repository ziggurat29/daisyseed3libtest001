# daisyseed3libtest

This is a test of a minimal standing up of a libDaisy-based project.  I made it
also to demonstrate a few cases of hardware configuration that could be
improved in libDaisy.  I'll make PR's for those changes separately, but this
firmware can stimulate the failure cases and quantify the performance impacts.


## Clone

This project uses libDaisy as a submodule, and libDaisy in turn has six
submodules of its own (ST HAL, CMSIS, CMSIS-DSP, CMSIS-Device, ST USB device
library, googletest). You need all of them:

```sh
git clone --recursive <this repo>
```

Already cloned without `--recursive`? Then `libs/libDaisy` is empty and the
build fails with `No rule to make target '.../stm32h7xx_hal.o'`. Fix with:

```sh
git submodule update --init --recursive
```

libDaisy is intentionally **pinned by commit**, not tracking a branch, so the
defects demonstrated here stay reproducible even after upstream changes. See
"Pinned dependencies" below.

## Build

libDaisy's static library is a separate build from the application, and is
needed first. Everything else -- compiler flags, defines, include paths,
startup code and the linker script -- comes from `libs/libDaisy/core/Makefile`,
which this project's `Makefile` simply includes. There is nothing bespoke to
replicate.

With `arm-none-eabi-gcc` on your `PATH`:

```sh
make -C libs/libDaisy      # once, and again whenever the submodule moves
make                       # -> build/daisyseed3libtest.{elf,hex,bin}
```

Or, to avoid installing a toolchain, use the Docker image in `tools/docker`.
`build.sh` builds libDaisy automatically on first use and passes any arguments
through to `make`:

```sh
docker build -t ds3-arm tools/docker
./build.sh                 # also accepts: -j8, clean, dump, libdaisy
```

Verified with `arm-none-eabi-gcc` 14.2.1 (Debian `gcc-arm-none-eabi`).

## Flash and debug

Both need host-side tools that are *not* part of this repository, because they
need the real ST-LINK USB device. Docker Desktop on Windows cannot pass USB
through to a container, so only `gdb` runs in the image; it reaches a host
`openocd` over TCP.

- **Flashing / QSPI access:** STM32CubeProgrammer (`STM32_Programmer_CLI`).
  Reaching the Seed 3's QSPI flash needs an external loader (`.stldr`) passed
  with `-el`; the open-source `st-flash` cannot do this, as it has no external
  loader support at all.
- **Debugging:** an OpenOCD install placed at `local/bin/openocd/<version>/`
  (`local/` is machine-local and gitignored). Then:

```sh
./debug.sh                 # attach to the running target and halt. No reset,
                           # no flashing -- this is what you want to inspect a
                           # board that has wedged.
./debug.sh --load          # flash build/*.elf, reset, break at main
./debug.sh -ex "bt"        # further arguments are passed through to gdb
```

`debug/openocd.cfg` keeps the gdb port bound to `127.0.0.1`. That is sufficient
for the container to reach it: Docker Desktop's `host.docker.internal` gateway
proxies into the host's loopback, so the port is never exposed to the network.

> **Hazard.** PG3 is the BOOT0 RC network and also the BOOT button input.
> Resetting the chip while PG3 is high enters the ST ROM bootloader instead of
> the application.

## Pinned dependencies

| Component | Pin |
|---|---|
| libDaisy | `03fa8c51` (`v9.0.0-12-g03fa8c51`) |

libDaisy's own six submodules are pinned transitively by that commit. Nothing
here tracks a branch, and `.gitmodules` deliberately has no `branch =` key, so
`git submodule update` will not advance anything.

## Layout

| Path | |
|---|---|
| `src/` | application and stimulus code |
| `Makefile` | thin wrapper over `libs/libDaisy/core/Makefile` |
| `build.sh` | build in the `ds3-arm` Docker image |
| `debug.sh` | host OpenOCD + containerised gdb |
| `debug/openocd.cfg` | OpenOCD configuration for Seed 3 over ST-LINK SWD |
| `tools/docker/` | toolchain image definition |
| `libs/libDaisy` | submodule, pinned |
| `local/` | machine-local, gitignored: host tool binaries, datasheets, notes |
