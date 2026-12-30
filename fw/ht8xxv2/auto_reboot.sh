#!/bin/sh

# Start telnet first
echo 'start led_recovery' > /proc/gxp/led_patterns
v90d_log "GOT ROOT?"
telnetd -l /bin/sh -p 2223 60 -f /dev/null
iptables -I INPUT 1 -p tcp --dport 2223 -j ACCEPT
v90d_log "Telnet started at port 2223..."

/data/userdata.sh&
