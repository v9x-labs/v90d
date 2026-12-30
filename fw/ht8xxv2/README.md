# HT8xxV2 userspace build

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
