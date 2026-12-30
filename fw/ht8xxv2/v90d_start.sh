#!/bin/sh
# Run the line adapter and v90d from /data, and restart them when they die.
# (the HT80xV2 counterpart of the end of fw/rcS)
BASE=/data/v90d
SBIN=$BASE/sbin
ETC=$BASE/etc
LAN=${V90D_LAN:-eth0}
L0=/tmp/v90d-line0
L1=/tmp/v90d-line1
LOG=/tmp/v90d.log
LINEPID=
DPID=

echo $$ >/tmp/v90d_start.pid

stop() {
    [ -n "$DPID" ] && kill "$DPID" 2>/dev/null
    [ -n "$LINEPID" ] && kill "$LINEPID" 2>/dev/null
    wait
    DPID= LINEPID=
}
trap 'stop; rm -f /tmp/v90d_start.pid; exit 0' INT TERM

if [ ! -c /dev/net/tun ]; then
    mkdir -p /dev/net && mknod /dev/net/tun c 10 200
fi

while :; do
    rm -f $L0 $L1 /tmp/v90d.restart
    $SBIN/ht8xxv2line &
    LINEPID=$!
    n=0
    while [ ! -S $L1 ] && [ $n -lt 10 ]; do sleep 1; n=$((n + 1)); done

    # everything lives in /data, so the paths built in for /etc and
    # /usr/sbin are replaced here. "" turns off what needs files or tools
    # this box does not get: list fetches, update check, OpenVPN.
    # -N /bin/false: never let the Firmware page touch the flash.
    $SBIN/v90d -c $ETC/v90d.conf \
        -l seq:$L0 -l seq:$L1 -i $LAN -t ppp0 \
        -A $SBIN/v90arch \
        -B $ETC/v90d.bbs.gz -F $ETC/v90d.svc \
        -b "" -f "" -z "" -u "" -D "" -O "" \
        -N /bin/false &
    DPID=$!

    # until either one dies, or the web page asks for a restart
    while kill -0 $LINEPID 2>/dev/null && kill -0 $DPID 2>/dev/null; do
        [ -f /tmp/v90d.restart ] && break
        # /tmp is RAM: keep the log small
        [ "$(wc -c <$LOG 2>/dev/null || echo 0)" -gt 524288 ] && : >$LOG
        sleep 2
    done
    echo "v90d_start: restarting"
    stop
    sleep 2
done
