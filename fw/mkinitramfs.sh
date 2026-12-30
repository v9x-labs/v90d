#!/bin/sh
# Write the list of what goes into the image's root file system, in the
# format of the kernel's gen_init_cpio (CONFIG_INITRAMFS_SOURCE).
#   fw/mkinitramfs.sh [debug] [dvf9919] [ht812] > build/initramfs.list
# "debug" adds a root shell on telnet and the bring-up tools. Never ship that.
# "dvf9919" (make DVF9919=1) adds the probe of an HT802 on the DVF9919
# (fw/probe/probe.sh), which does nothing on any other box. Without it the
# list is what it always was.
# "ht812" takes the flash tool built for the HT812.
set -e
debug=; dvf9919=; ht812=
for a in "$@"; do
    case "$a" in
    debug) debug=1 ;;
    dvf9919) dvf9919=1 ;;
    ht812) ht812=1 ;;
    *) echo "mkinitramfs.sh: unknown word $a" >&2; exit 1 ;;
    esac
done
fw=$(cd "$(dirname "$0")" && pwd)
top=$(dirname "$fw")
bb=$fw/build/busybox-1.36.1/busybox
[ -x "$bb" ] || { echo "build busybox first" >&2; exit 1; }
# the list of boards, gzipped: the initramfs is RAM (the daemon reads it
# through zcat, srv/lfile.h)
[ -f "$fw/build/v90d.bbs.gz" ] || { echo "make build/v90d.bbs.gz first" >&2; exit 1; }

cat <<LIST
dir /bin 755 0 0
dir /sbin 755 0 0
dir /usr 755 0 0
dir /usr/bin 755 0 0
dir /usr/sbin 755 0 0
dir /etc 755 0 0
dir /etc/init.d 755 0 0
dir /dev 755 0 0
dir /proc 755 0 0
dir /sys 755 0 0
dir /tmp 1777 0 0
dir /var 755 0 0
dir /var/run 755 0 0
dir /root 700 0 0
nod /dev/console 600 0 0 c 5 1
nod /dev/null 666 0 0 c 1 3
file /bin/busybox $bb 755 0 0
slink /init /bin/busybox 777 0 0
slink /sbin/init /bin/busybox 777 0 0
slink /bin/sh /bin/busybox 777 0 0
file /etc/inittab $fw/${dvf9919:+probe/}inittab 644 0 0
file /etc/init.d/rcS $fw/rcS 755 0 0
file /etc/udhcpc.script $fw/udhcpc.script 755 0 0
file /etc/dclease.script $fw/dclease.script 755 0 0
file /etc/v90d.conf $fw/v90d.conf 600 0 0
file /etc/v90d.bbs.gz $fw/build/v90d.bbs.gz 644 0 0
file /etc/v90d.svc $top/lists/services.txt 644 0 0
file /etc/bbsfetch.sh $fw/bbsfetch.sh 755 0 0
file /etc/ntp.script $fw/ntp.script 755 0 0
file /etc/updatecheck.sh $fw/updatecheck.sh 755 0 0
file /etc/fwupdate.sh $fw/fwupdate.sh 755 0 0
file /etc/confpack.sh $fw/confpack.sh 644 0 0
file /etc/startgood.sh $fw/startgood.sh 644 0 0
file /etc/quiet.sh $fw/quiet.sh 644 0 0
file /usr/sbin/v90d $top/srv/build/v90d-arm 755 0 0
file /usr/sbin/v90nv $fw/tools/v90nv${ht812:+-ht812}.arm 755 0 0
slink /etc/resolv.conf /tmp/resolv.conf 777 0 0
LIST
# the archive mode gateway (arch/), when it has been built
[ -f "$top/arch/build/v90arch-arm" ] || { echo "build the archive gateway first (make -C arch v90arch-arm)" >&2; exit 1; }
echo "file /usr/sbin/v90arch $top/arch/build/v90arch-arm 755 0 0"
# OpenVPN, as it is (fw/mkvpn.sh): the tunnel to the IWANGO games' network.
# Not in the image but packed in the flash partition "prog", unpacked when it
# is wanted (fw/prog.sh); the image carries the pack's ID
[ -f "$fw/build/vpn/openvpn" ] || { echo "build OpenVPN first (sh fw/mkvpn.sh; fw/setup.sh does it)" >&2; exit 1; }
[ -f "$fw/build/prog/id" ] || { echo "make build/prog/id first" >&2; exit 1; }
echo "file /etc/v90d.prog $fw/build/prog/id 644 0 0"
echo "file /usr/sbin/openvpn $fw/prog.sh 755 0 0"
if [ -n "$dvf9919" ]; then
    p=$fw/probe
    cat <<LIST
file /etc/init.d/probe $p/probe.sh 755 0 0
dir /etc/probe 755 0 0
file /etc/probe/probelib.sh $p/probelib.sh 644 0 0
dir /etc/probe/www 755 0 0
dir /etc/probe/www/firmware 755 0 0
dir /etc/probe/www/cgi-bin 755 0 0
LIST
    for c in index.cgi tree log facts stock; do
        echo "file /etc/probe/www/cgi-bin/$c $p/www/cgi-bin/$c 755 0 0"
    done
fi
if [ -n "$debug" ]; then
    echo "file /etc/debug $fw/debug.note 644 0 0"
    for t in peek slicpoke tdmpoke fxotool; do
        [ -f "$fw/tools/$t.arm" ] && echo "file /usr/sbin/$t $fw/tools/$t.arm 755 0 0"
    done
fi
exit 0
