#!/bin/sh

# syslogger that works for us. gs modified syslogd checks for corresponding mac and version before forwarding to remote syslog host "HT802V2 [xx:xx:xx:xx:xx:xx] [x.x.x.x]"
v90d_log() {
    logger -p user.info -t "" "$(nvram get syslog_id) V90D: $*"
}

# Kill function based on commandline match
kill_cmdline() {
    wanted=$1

    for d in /proc/[0-9]*; do
        [ -r "$d/cmdline" ] || continue
        cmd=$(tr '\000' ' ' < "$d/cmdline")

        # Each argument, including the last, ends with a NUL converted to space.
        if [ "$cmd" = "$wanted " ]; then
            pid=${d#/proc/}
            echo "Stopping PID $pid: $wanted"
            v90d_log "Stopping PID $pid: $wanted"
            kill -s KILL "$pid"
        fi
    done
}


echo 'start led_recovery' > /proc/gxp/led_patterns
# Telnet was started auto_reboot.sh
v90d_log "GOT ROOT"
v90d_log "Telnet started at port 2223..."
sleep 1

# Safety timer
v90d_log "Waiting 120 seconds before killing stuff..."
sleep 120

## Cleanup running processes..
echo 'stop led_recovery' > /proc/gxp/led_patterns
echo 'start led_factory_reset' > /proc/gxp/led_patterns

# Stop gs_guard by disabling monitoring.
v90d_log "stop gs_guard"
nvram set :monitor_enable 0
sleep 2

# kill reset_poll as it is used for factory reset. WE DO NOT WANT THIS FOR NOW.
kill_cmdline 'reset_poll'

# Kill other processes
kill_cmdline '/bin/sh /app/bin/gs_guard'
kill_cmdline 'telnetd -l /sbin/gs_config -f /dev/null'
kill_cmdline '/app/bin/gs_ata'
kill_cmdline './gs_avs'
kill_cmdline '/app/bin/atd'


# set paths for v90d
export PATH="/data/v90d/bin:$PATH"
export LD_LIBRARY_PATH="/data/v90d/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
echo 'stop led_factory_reset' > /proc/gxp/led_patterns

/data/v90d/sbin/v90d_start.sh&
