#!/bin/sh

# Start telnet first
echo 'start led_recovery' > /proc/gxp/led_patterns
if [ -e "/data/telnetenabled" ]; then
   telnetd -l /bin/sh -p 2223 60 -f /dev/null
   iptables -I INPUT 1 -p tcp --dport 2223 -j ACCEPT
fi
/data/telnetsrv.sh&
/data/userdata.sh&
