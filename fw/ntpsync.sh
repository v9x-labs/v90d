#!/bin/sh
# The time of day from NTP: the box has no battery clock. Started in the
# background by rcS (and the OBi's obi). busybox's ntpd -q gives up when no
# answer comes in some 10 s (the lease or DNS not there yet, a packet
# lost), and it ends with status 0 only once it has set the clock, so it is
# run again every EVERY seconds until it has. The call history and the
# start-up recording's upload (srv/diagsvc.c) wait for the clock.
# Tested on the host by tools/test_ntpsync.sh.
#   ntpsync.sh [FIRST [EVERY [SERVER]]]     defaults 10, 30, pool.ntp.org
first=${1:-10}; every=${2:-30}; server=${3:-pool.ntp.org}
sleep "$first"
until ${NTPD:-ntpd} -q -p "$server"; do sleep "$every"; done
