#!/bin/sh
# Fetch and unpack what v90d is built from but is not ours: the cross
# toolchain (Bootlin, GCC with uClibc-ng for ARMv5), Linux, busybox,
# OpenVPN with mbed TLS (the VPN client for the IWANGO games; fw/mkvpn.sh),
# and libv90modem (the modem itself, pinned; unpacked at $top/libv90modem).
# Each download is checked against the SHA-256 written here; a file that is
# already there and checks is not fetched again. Then busybox is built with
# fw/busybox.config.
#   sh fw/setup.sh        (about 700 MB of downloads, 2.5 GB unpacked)
#   sh fw/setup.sh --ht8xxv2   (ARMv7 userspace only)
# Plain setup builds legacy firmware with make -C fw release.
# For HT8xxV2 use make -C fw HT8XXV2=1 parts (see ht8xxv2/README.md).
set -e
fw=$(cd "$(dirname "$0")" && pwd)
top=$(dirname "$fw")
TC7=armv7-eabihf--uclibc--stable-2023.08-1
TC=armv5-eabi--uclibc--stable-2023.08-1
KVER=6.6.63
BB=busybox-1.36.1
# the modem: libv90modem, pinned to a released source tarball (a GitHub
# release asset, so its bytes do not change under us). Bump both lines to
# move to a new modem; libv90m.mk builds whatever is unpacked at $top/libv90modem.
LIBV90M_VER=0.10.8
LIBV90M_SHA=e12b2f33ce47d6b330cdc35266d6bebdb8efac4e7abc3ef9361f272343ec29f1

# TinyALSA for the HT8xxV2 line adapter (fw/setup-tinyalsa.sh).
TINYALSA_VER=2.0.0
TINYALSA_SHA=573ae0b2d3480851c1d2a12503ead2beea27f92d44ed47b74b553ba947994ef1

get() { # get URL FILE SHA256 [MIRROR]: the mirror when URL does not answer, checked the same
    mkdir -p "$(dirname "$2")"
    if [ -f "$2" ] && echo "$3  $2" | sha256sum -c --status; then echo "have $(basename "$2")"; return; fi
    echo "fetching $1"
    curl -fL --retry 3 --connect-timeout 30 -o "$2.part" "$1" ||
        { [ -n "$4" ] && echo "fetching $4" && curl -fL --retry 3 --connect-timeout 30 -o "$2.part" "$4"; }
    echo "$3  $2.part" | sha256sum -c --status || { echo "$2: checksum does not match" >&2; exit 1; }
    mv "$2.part" "$2"
}

build_ht_busybox() (
    set -e
    cross="$sdk/$TC7/bin/arm-linux-"
    out="$fw/ht8xxv2/build/busybox"
    key="$BB $TC7 $(sha256sum < "$fw/busybox.config")"
    if [ -x "$out/busybox" ] && [ -f "$out/.built" ] &&
       [ "$(cat "$out/.built")" = "$key" ]; then
        echo "have HT8xxV2 $BB"
        exit 0
    fi
    echo "building HT8xxV2 $BB"
    mkdir -p "$out"
    work=$(mktemp -d "$out/.build.XXXXXX")
    trap 'rm -rf "$work"' EXIT
    tar -C "$work" -xjf "$fw/dl/$BB.tar.bz2"
    cp "$fw/busybox.config" "$work/$BB/.config"
    export TZ=UTC SOURCE_DATE_EPOCH=1684454400
    make -s -C "$work/$BB" ARCH=arm CROSS_COMPILE="$cross" oldconfig </dev/null >/dev/null
    make -s -C "$work/$BB" ARCH=arm CROSS_COMPILE="$cross" -j"$(nproc)" busybox
    test -x "$work/$BB/busybox"
    mv "$work/$BB/busybox" "$out/busybox"
    printf '%s\n' "$key" > "$out/.built"
)

case "$#" in
    0) ;;
    1) [ "$1" = --ht8xxv2 ] && HT8XXV2=1 || { echo "usage: sh fw/setup.sh [--ht8xxv2]" >&2; exit 2; } ;;
    *) echo "usage: sh fw/setup.sh [--ht8xxv2]" >&2; exit 2 ;;
esac

get https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-2.28.9/mbedtls-2.28.9.tar.bz2 \
    "$fw/dl/mbedtls-2.28.9.tar.bz2" e85ea97aaf78dd6c0a5ba2e54dd5932ffa15f39abfc189c26beef7684630c02b

sh "$fw/setup-libv90m.sh"
# Both targets use the same verified source archive and separate build trees.
get https://sources.buildroot.net/busybox/$BB.tar.bz2 \
    "$fw/dl/$BB.tar.bz2" b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314 \
    https://busybox.net/downloads/$BB.tar.bz2
if [ "${HT8XXV2:-}" = 1 ]; then
    # Keep this SDK outside toolchain/* so legacy builds still find one GCC.
    sdk=$top/toolchain-ht8xxv2
    get https://toolchains.bootlin.com/downloads/releases/toolchains/armv7-eabihf/tarballs/$TC7.tar.bz2 \
        "$sdk/$TC7.tar.bz2" 45b079fe0bb57ce5d8ae2d0e8d675b7abac7f5de58570a084df61a992224a961
    if [ ! -x "$sdk/$TC7/bin/arm-linux-gcc" ] || [ ! -f "$sdk/$TC7/.ready" ]; then
        echo "unpacking the HT8xxV2 toolchain"
        tar -C "$sdk" -xjf "$sdk/$TC7.tar.bz2"
        "$sdk/$TC7/relocate-sdk.sh"
        "$sdk/$TC7/bin/arm-linux-gcc" --version >/dev/null
        touch "$sdk/$TC7/.ready"
    fi
    if [ -z "${TINYALSA_SRC:-}" ]; then sh "$fw/setup-tinyalsa.sh"; fi
    build_ht_busybox
    echo "ready: make -C fw HT8XXV2=1 parts"
    exit 0
fi

get https://toolchains.bootlin.com/downloads/releases/toolchains/armv5-eabi/tarballs/$TC.tar.bz2 \
    "$top/toolchain/$TC.tar.bz2" b8e4a8426819eb226d30facf93288855b7710165b5aecc2224b65936b64bc3ad
get https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$KVER.tar.xz \
    "$fw/dl/linux-$KVER.tar.xz" d1054ab4803413efe2850f50f1a84349c091631ec50a1cf9e891d1b1f9061835
get https://swupdate.openvpn.org/community/releases/openvpn-2.6.12.tar.gz \
    "$fw/dl/openvpn-2.6.12.tar.gz" 1c610fddeb686e34f1367c347e027e418e07523a10f4d8ce4a2c2af2f61a1929
[ -x "$top/toolchain/$TC/bin/arm-linux-gcc" ] || { echo "unpacking the toolchain"; tar -C "$top/toolchain" -xjf "$top/toolchain/$TC.tar.bz2"; "$top/toolchain/$TC/relocate-sdk.sh" >/dev/null; }
mkdir -p "$fw/build"
[ -d "$fw/build/linux-$KVER" ] || { echo "unpacking Linux $KVER"; tar -C "$fw/build" -xJf "$fw/dl/linux-$KVER.tar.xz"; }
[ -d "$fw/build/$BB" ] || { echo "unpacking $BB"; tar -C "$fw/build" -xjf "$fw/dl/$BB.tar.bz2"; }
if [ ! -x "$fw/build/$BB/busybox" ]; then
    echo "building busybox"
    cp "$fw/busybox.config" "$fw/build/$BB/.config"
    # Its banner's date is its release's, not the build's: the same busybox
    # from every setup, so an image built here has the octets (and the size)
    # of the one CI builds from the same commit, whatever the time zone.
    TZ=UTC SOURCE_DATE_EPOCH=1684454400 make -s -C "$fw/build/$BB" ARCH=arm CROSS_COMPILE="$top/toolchain/$TC/bin/arm-linux-" oldconfig </dev/null >/dev/null
    TZ=UTC SOURCE_DATE_EPOCH=1684454400 make -s -C "$fw/build/$BB" ARCH=arm CROSS_COMPILE="$top/toolchain/$TC/bin/arm-linux-" -j"$(nproc)" busybox
fi
ls -l "$fw/build/$BB/busybox"
sh "$fw/mkvpn.sh"
echo "ready: make -C fw release"
