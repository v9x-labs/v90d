#!/bin/sh
# Pack what is already built into build/v90d-ht8xxv2.tar.gz. Compiles nothing.
# Unpack on the box with: tar -xzf v90d-ht8xxv2.tar.gz -C /
set -e
here=$(cd "$(dirname "$0")" && pwd)
top=$(cd "$here/../.." && pwd)
out=$here/build/v90d-ht8xxv2.tar.gz
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT

put() { # put MODE SOURCE DESTINATION
    [ -f "$2" ] || { echo "mktar.sh: missing $2" >&2; exit 1; }
    mkdir -p "$(dirname "$stage/$3")"
    cp "$2" "$stage/$3"
    chmod "$1" "$stage/$3"
}
put 755 "$top/srv/build/ht8xxv2/v90d-arm"       data/v90d/sbin/v90d
put 755 "$top/arch/build/ht8xxv2/v90arch-arm"   data/v90d/sbin/v90arch
put 755 "$here/build/ht8xxv2line"       data/v90d/sbin/ht8xxv2line
busybox=${BUSYBOX_BIN:-"$here/build/busybox/busybox"}
if [ ! -f "$busybox" ]; then
    echo "mktar.sh: missing $busybox. Run sh fw/setup.sh --ht8xxv2 or set BUSYBOX_BIN." >&2
    exit 1
fi
put 755 "$busybox"                              data/v90d/bin/busybox
ln -s /data/v90d/bin/busybox "$stage/data/v90d/bin/sh"
ln -s /data/v90d/bin/busybox "$stage/data/v90d/bin/login"
put 755 "${DROPBEAR_BIN:-$here/build/dropbear/dropbear}" data/v90d/sbin/dropbear
put 755 "$here/v90d_start.sh"           data/v90d/sbin/v90d_start.sh
put 600 "$top/fw/v90d.conf"             data/v90d/etc/v90d.conf.default
put 644 "$top/lists/services.txt"       data/v90d/etc/v90d.svc
put 755 "$here/auto_reboot.sh"          data/auto_reboot.sh
put 755 "$here/userdata.sh"          data/userdata.sh
: > "$stage/data/telnetenabled"
chmod 644 "$stage/data/telnetenabled"
gzip -9 -n -c "$top/lists/bbs.txt" >"$stage/data/v90d/etc/v90d.bbs.gz"
chmod 644 "$stage/data/v90d/etc/v90d.bbs.gz"

mkdir -p "$here/build"
# Omit directory entries so extraction preserves the permissions of /data.
(cd "$stage" && find data \( -type f -o -type l \) | sort | tar --owner=0 --group=0 --numeric-owner -czf "$out" -T -)
tar -tzvf "$out"
