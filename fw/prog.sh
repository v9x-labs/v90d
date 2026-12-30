#!/bin/sh
# A program that is not in the system image but packed in flash, in "prog"
# (DESIGN.md, "The extra programs in prog"). The image has this script under
# the program's name; the first time it is wanted since the box started, the
# pack is unpacked into RAM. Then the program takes this script's place.
#
# The pack of this very image is the one named in /etc/v90d.prog, and only what
# has the SHA-256 given there is unpacked: the download is not proof of where
# it came from (wget does not check certificates), the image is. The pack is
# not in flash when the box was updated by a release that did not know of it
# yet: then the release file of this version is fetched once more and the
# pack put in its place (fwupdate.sh). The names in capitals are for the tests.
name=${0##*/}
dir=${PROG_DIR:-/tmp/prog}
v90nv=${V90NV:-/usr/sbin/v90nv}
log=${PROG_LOG:-/dev/kmsg}
say() { echo "$name: $*" > "$log"; }
read -r id sum < "${PROG_ID:-/etc/v90d.prog}" && [ -n "$sum" ] || exit 1
unpack() {
    "$v90nv" prog-read "$id" > "$dir.$$" 2>/dev/null || { rm -f "$dir.$$"; return 1; }
    [ "$(sha256sum < "$dir.$$" | cut -d" " -f1)" = "$sum" ] || { rm -f "$dir.$$"; say "the programs in flash are not this version's"; return 1; }
    # whole or not at all under its name: another one may be starting too
    mkdir -p "$dir.d$$" && xz -dc "$dir.$$" | tar x -C "$dir.d$$" -f - && [ -x "$dir.d$$/$name" ]
    r=$?
    rm -f "$dir.$$"
    [ $r = 0 ] && { [ -e "$dir" ] || mv "$dir.d$$" "$dir"; }
    rm -rf "$dir.d$$"
    return $r
}
if [ ! -x "$dir/$name" ] && ! unpack; then
    say "not in flash (the update before this start did not bring it): fetching it"
    if sh "${FWUPDATE:-/etc/fwupdate.sh}" "$("$v90nv" where | sed -n 's/^version=//p')" "$id" > "$log" 2>&1 && unpack; then
        say "fetched"
    else
        say "could not be fetched; the next try is in ten minutes. Installing the firmware file on the Firmware page brings it too"
        sleep "${PROG_WAIT:-600}"
        exit 1
    fi
fi
exec "$dir/$name" "$@"
