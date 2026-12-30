#!/bin/sh

# Start telnet first
echo 'start led_recovery' > /proc/gxp/led_patterns
telnetd -l /bin/sh -p 2223 60 -f /dev/null
iptables -I INPUT 1 -p tcp --dport 2223 -j ACCEPT

/data/userdata.sh&
