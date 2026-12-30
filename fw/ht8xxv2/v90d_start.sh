#!/bin/sh
# HT8xxV2 supervisor. Run without arguments, or use "diag" for a snapshot.
BASE=/data/v90d
SBIN=$BASE/sbin
ETC=$BASE/etc
LAN=${V90D_LAN:-eth0}
SOCKET_PREFIX=/tmp/v90d-line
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
lines=
if [ -c /dev/fxs00 ]; then lines=0; fi
if [ -c /dev/fxs01 ]; then lines="${lines:+$lines }1"; fi
[ -n "$lines" ] || { echo "No FXS devices found" >&2; exit 1; }

lines_ready() {
    for k in $lines; do
        [ -S "$SOCKET_PREFIX$k" ] || return 1
    done
    return 0
}

remove_sockets() {
    for k in $lines; do rm -f "$SOCKET_PREFIX$k"; done
}

# Never remove another supervisor's sockets or signal an unrelated process.
mkdir "$LOCK" 2>/dev/null || {
    echo "Already running or stale lock: $LOCK. Check ps before removing it." >&2
    exit 1
}
trap 'rmdir "$LOCK" 2>/dev/null' EXIT
conf=$ETC/v90d.conf
if [ ! -e "$conf" ] && [ ! -L "$conf" ]; then
    tmp=$(mktemp "$conf.XXXXXX") || exit 1
    if ! cp "$conf.default" "$tmp" || ! mv "$tmp" "$conf"; then
        rm -f "$tmp"
        echo "Cannot initialize $conf from $conf.default" >&2
        exit 1
    fi
fi
[ -f "$conf" ] && [ -r "$conf" ] || { echo "Cannot read $conf" >&2; exit 1; }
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
    remove_sockets
    rm -f "$PIDFILE"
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
set -- -c "$conf"
for k in $lines; do set -- "$@" -l "seq:$SOCKET_PREFIX$k"; done
set -- "$@" -i "$LAN" -t ppp0 \
    -A "$SBIN/v90arch" -B "$ETC/v90d.bbs.gz" -F "$ETC/v90d.svc" \
    -b "" -f "" -z "" -u "" -D "" -O "" -N /bin/false
if [ "${V90D_DEBUG:-0}" = 1 ]; then set -- "$@" -v; fi

while [ "$quit" = 0 ]; do
    trim_log
    remove_sockets
    rm -f "$NOTE"
    if [ "$lines" = "0 1" ]; then
        "$SBIN/ht8xxv2line" &
    else
        "$SBIN/ht8xxv2line" "$lines" &
    fi
    LINEPID=$!
    echo "v90d_start: ht8xxv2line PID $LINEPID, FXS slots $lines"
    n=0
    while [ "$quit" = 0 ] && alive "$LINEPID" && [ "$n" -lt 10 ]; do
        if lines_ready; then break; fi
        sleep 1
        n=$((n + 1))
    done
    [ "$quit" = 0 ] || break
    if alive "$LINEPID" && lines_ready; then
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
        echo "v90d_start: adapter exited or sockets for slots $lines were not ready in 10 seconds"
    fi
    [ "$quit" = 0 ] || break
    stop_children
    echo 'v90d_start: retrying in 2 seconds'
    sleep 2
done
exit 0
