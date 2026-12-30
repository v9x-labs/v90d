# HT8xxV2 userspace port

## First install

**The first install on the HT802V2 requires desoldering the SPI NAND flash
chip and soldering it back onto the board.** This can damage the chip or
lift pads on the board. The build below produces a userspace archive.
The stock firmware upgrade page cannot install it.

The first install was tested on the HT802V2.

1. Disconnect power, desolder the SPI NAND chip and read it with a programmer.
   Verify the dump against a second read and keep an untouched backup.
2. Mount the `userdata` UBIFS volume from a working copy of the dump.
   The v90d package goes on this volume, which stock Linux mounts at `/data`.
3. After installation, unmount the volume, write the updated image back to
   the chip and verify the readback. Account for NAND bad blocks and spare data.
4. Solder the chip back onto the board and boot on an isolated test network.

**Keep this development build isolated.** The current package enables a
Telnet root shell without a password. Anyone who can reach that service
can control the device.

## Factory reset and recovery

**A factory reset wipes the entire `userdata` partition.** It removes v90d,
its configuration, the root access added by this port and any other files
under `/data`. Back up anything you need before resetting.

To return to stock operation, power-cycle the unit and use the stock
factory-reset button procedure during the first **120 seconds after
power-on**. The 120 seconds describe the window for completing the reset.
The timer starts when `userdata.sh` runs during boot. After the delay the
script stops the stock `reset_poll` process. If you miss the window,
power-cycle the unit and try again.

## Build the package

For the RK3308 stock system running 32-bit ARM Linux (`uname -m` reports
`armv7l`), run these commands from the repository root:

```sh
sh fw/setup.sh --ht8xxv2
make -C fw HT8XXV2=1 -j"$(nproc)" parts
sh fw/ht8xxv2/mktar.sh
```

The first command installs Bootlin's ARMv7 EABI hard-float uClibc SDK under
`toolchain-ht8xxv2/` and prepares libv90modem, mbed TLS and TinyALSA.
`HT8XXV2=1 sh fw/setup.sh` selects the same setup. It builds static ARMv7
BusyBox from `fw/busybox.config` into `fw/ht8xxv2/build/busybox/busybox`
and skips the legacy kernel and VPN build. After `make -C fw/ht8xxv2 clean`,
rerun setup to restore BusyBox. Set `BUSYBOX_BIN` to package a custom binary.
Plain `sh fw/setup.sh` still prepares the
ARMv5 SDK in `toolchain/` and the original firmware build.

The package is `fw/ht8xxv2/build/v90d-ht8xxv2.tar.gz`. The binaries can
also be built separately:

```sh
make -C srv HT8XXV2=1 v90d-arm       # srv/build/ht8xxv2/v90d-arm
make -C arch HT8XXV2=1 v90arch-arm  # arch/build/ht8xxv2/v90arch-arm
make -C fw/ht8xxv2                  # fw/ht8xxv2/build/ht8xxv2line
```

The modem library and mbed TLS also have separate build directories for
this target. To fetch just TinyALSA, run `sh fw/setup-tinyalsa.sh`.
Use `TINYALSA_SRC=/absolute/path/to/tinyalsa` for a local checkout.
TinyALSA builds its objects in place, so avoid simultaneous builds of
the same checkout for different architectures.
