#!/bin/sh
# HT8xxV2 supervisor. Run without arguments, or use "diag" for a snapshot.
BASE=/data/v90d
SBIN=$BASE/sbin
ETC=$BASE/etc
LAN=${V90D_LAN:-eth0}
L0=/tmp/v90d-line0
L1=/tmp/v90d-line1
NOTE=/tmp/v90d.restart
LOG=/tmp/v90d.log
PIDFILE=/tmp/v90d_start.pid
LOCK=/tmp/v90d_start.lock
LINEPID=
DPID=
quit=0

alive() {
    [ -n "$1" ] && kill -0 "$1" 2>/dev/null
}

diag() {
    echo '--- Processes and kernel wait channels ---'
    for name in v90d ht8xxv2line zcat; do
        for pid in $(pidof "$name" 2>/dev/null); do
            for thread in /proc/"$pid"/task/*; do
                [ -d "$thread" ] || continue
                printf '%s pid=%s thread=%s ' "$name" "$pid" "${thread##*/}"
                cat "$thread/wchan" 2>/dev/null || printf 'unavailable'
                echo
            done
        done
    done
    echo '--- Configured web listener ---'
    awk '/^\[/{s=($0 ~ /^\[status\]/)} s && /^[ \t]*(port|listen)[ \t]*=/{print}' "$ETC/v90d.conf"
    echo '--- TCP listeners ---'
    netstat -lnt
    for f in /proc/asound/card0/pcm0[cp]/sub0/status; do
        [ -r "$f" ] || continue
        echo "--- $f ---"
        cat "$f"
    done
    echo '--- Recent log ---'
    if [ -f "$LOG" ] && [ ! -L "$LOG" ]; then tail -n 40 "$LOG"; fi
}

case "${1:-}" in
    diag) diag; exit 0 ;;
    stop)
        [ -f "$PIDFILE" ] && [ ! -L "$PIDFILE" ] || { echo "Supervisor PID file missing"; exit 1; }
        pid=$(cat "$PIDFILE")
        case "$pid" in ''|*[!0-9]*) echo "Invalid supervisor PID"; exit 1 ;; esac
        [ "$pid" -gt 1 ] && alive "$pid" || { echo "Supervisor is not running"; exit 1; }
        # A stale PID file must not cause an unrelated process to be stopped.
        args=$(tr '\000' ' ' < "/proc/$pid/cmdline") || exit 1
        case "$args" in
            *v90d_start.sh*) ;;
            *) echo "PID $pid is not the supervisor"; exit 1 ;;
        esac
        kill -TERM "$pid" || exit 1
        echo "Stopping supervisor PID $pid"
        exit 0 ;;

    '') ;;
    *) echo "Usage: $0 [stop|diag]" >&2; exit 2 ;;
esac

umask 077
for f in "$SBIN/ht8xxv2line" "$SBIN/v90d" "$SBIN/v90arch"; do
    [ -x "$f" ] || { echo "Missing executable: $f" >&2; exit 1; }
done
[ -r "$ETC/v90d.conf" ] || { echo "Cannot read $ETC/v90d.conf" >&2; exit 1; }

# Never remove another supervisor's sockets or signal an unrelated process.
mkdir "$LOCK" 2>/dev/null || {
    echo "Already running or stale lock: $LOCK. Check ps before removing it." >&2
    exit 1
}
trap 'rmdir "$LOCK" 2>/dev/null' EXIT
if [ -L "$PIDFILE" ] || [ -L "$LOG" ] || { [ -e "$LOG" ] && [ ! -f "$LOG" ]; }; then
    echo "Unexpected PID or log file type" >&2
    exit 1
fi
if [ -f "$PIDFILE" ]; then
    old=$(cat "$PIDFILE")
    case "$old" in
        ''|*[!0-9]*) echo "Invalid $PIDFILE" >&2; exit 1 ;;
        *) if alive "$old"; then echo "Supervisor PID $old is still running" >&2; exit 1; fi ;;
    esac
fi
for name in v90d ht8xxv2line; do
    if pidof "$name" >/dev/null 2>&1; then
        echo "$name is already running. Stop the old instance first." >&2
        exit 1
    fi
done

stop_children() {
    for child in "$DPID" "$LINEPID"; do
        if alive "$child"; then kill -TERM "$child" 2>/dev/null; fi
    done
    left=5
    while alive "$DPID" || alive "$LINEPID"; do
        [ "$left" -gt 0 ] || break
        sleep 1
        left=$((left - 1))
    done
    for child in "$DPID" "$LINEPID"; do
        [ -n "$child" ] || continue
        if alive "$child"; then
            echo "v90d_start: PID $child did not stop in 5 seconds"
            kill -KILL "$child" 2>/dev/null
        fi
        wait "$child" 2>/dev/null
        echo "v90d_start: PID $child exited with status $?"
    done
    DPID=
    LINEPID=
}

cleanup() {
    trap '' INT TERM HUP
    stop_children
    rm -f "$L0" "$L1" "$PIDFILE"
    rmdir "$LOCK"
}

# Both children inherit append mode. Keep a previous tail and truncate the
# active file in place so open descriptors continue writing to the same log.
trim_log() {
    size=$(wc -c <"$LOG") || return
    if [ "$size" -gt 262144 ]; then
        if tail -c 65536 "$LOG" >"$LOCK/previous"; then
            mv -f "$LOCK/previous" "$LOG.1"
        fi
        rm -f "$LOCK/previous"
        : >"$LOG"
        echo 'v90d_start: log trimmed'
    fi
}

trap 'quit=1' TERM INT HUP
echo "$$" >"$PIDFILE" || exit 1
trap cleanup EXIT
exec </dev/null >>"$LOG" 2>&1
chmod 600 "$LOG"
echo "v90d_start: supervisor=$$ LAN=$LAN"
if [ ! -c /dev/net/tun ]; then
    mkdir -p /dev/net && mknod /dev/net/tun c 10 200 || {
        echo 'v90d_start: cannot create /dev/net/tun'
        exit 1
    }
fi

# The web port comes from [status] in v90d.conf. Keep firmware writes off.
set -- -c "$ETC/v90d.conf" -l "seq:$L0" -l "seq:$L1" -i "$LAN" -t ppp0 \
    -A "$SBIN/v90arch" -B "$ETC/v90d.bbs.gz" -F "$ETC/v90d.svc" \
    -b "" -f "" -z "" -u "" -D "" -O "" -N /bin/false
if [ "${V90D_DEBUG:-0}" = 1 ]; then set -- "$@" -v; fi

while [ "$quit" = 0 ]; do
    trim_log
    rm -f "$L0" "$L1" "$NOTE"
    "$SBIN/ht8xxv2line" &
    LINEPID=$!
    echo "v90d_start: ht8xxv2line PID $LINEPID"
    n=0
    while [ "$quit" = 0 ] && alive "$LINEPID" && [ "$n" -lt 10 ]; do
        if [ -S "$L0" ] && [ -S "$L1" ]; then break; fi
        sleep 1
        n=$((n + 1))
    done
    [ "$quit" = 0 ] || break
    if alive "$LINEPID" && [ -S "$L0" ] && [ -S "$L1" ]; then
        "$SBIN/v90d" "$@" &
        DPID=$!
        echo "v90d_start: v90d PID $DPID"
        n=0
        while [ "$quit" = 0 ] && alive "$LINEPID" && alive "$DPID"; do
            if [ -f "$NOTE" ]; then
                echo 'v90d_start: restart requested'
                break
            fi
            sleep 2
            n=$((n + 1))
            if [ "$n" -ge 5 ]; then trim_log; n=0; fi
        done
    else
        echo 'v90d_start: adapter exited or both sockets were not ready in 10 seconds'
    fi
    [ "$quit" = 0 ] || break
    stop_children
    echo 'v90d_start: retrying in 2 seconds'
    sleep 2
done
exit 0
