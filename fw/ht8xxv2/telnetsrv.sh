#!/bin/bash
BUTTON=/proc/gxp/reset_button

# Wait for userdata.sh to finish it's work.
sleep 120

# read reset button and start telnet if pressed
last=0
while :; do
    state=$(cat "$BUTTON" 2>/dev/null) || exit 1

    case "$state" in
        0|1)
            if [ "$last" = 0 ] && [ "$state" = 1 ]; then
                echo "reset button pressed, starting telnet"
                logger -p user.debug -t "" \
                  "$(nvram get syslog_id) RESET_BUTTON starting telnet"

                  echo 'start led_recovery' > /proc/gxp/led_patterns
                  telnetd -l /bin/sh -p 22223 60 -f /dev/null
                  iptables -I INPUT 1 -p tcp --dport 22223 -j ACCEPT
            fi
            last=$state
            ;;
    esac

    sleep 1
done

