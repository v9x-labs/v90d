#!/bin/sh
# What the lease handler (fw/udhcpc.script) leaves for the daemon: the name
# servers and the time servers of a lease. ifconfig, route and logger are
# replaced by programs that do nothing. Also fw/ntp.script, and that both
# images have it.
#   tools/test_udhcpc.sh [SHELL]       (default sh; give "busybox sh" too)
SH=${1:-sh}; here=$(cd "$(dirname "$0")" && pwd); d=$(mktemp -d); fail=0; n=0
ok() { n=$((n+1)); if ! eval "$1"; then echo "  FAIL: $1"; fail=$((fail+1)); fi; }
mkdir $d/bin
printf '#!/bin/sh\nexit 0\n' > $d/bin/logger
# notes the time servers there are when the address is set
printf '#!/bin/sh\ncat %s/ntp > %s/then 2>/dev/null\nexit 0\n' $d $d > $d/bin/ifconfig
printf '#!/bin/sh\n[ "$1" = add ]\n' > $d/bin/route
chmod +x $d/bin/*
lease() {   # EVENT DNS NTPSRV
    PATH=$d/bin:$PATH V90D_RESOLV=$d/resolv V90D_NTP=$d/ntp V90D_LED= interface=lan0 ip=192.0.2.10 \
        subnet=255.255.255.0 router=192.0.2.1 dns="$2" ntpsrv="$3" $SH $here/../udhcpc.script $1
}
lease bound "192.0.2.1 192.0.2.2" "192.0.2.3 192.0.2.4"
ok "[ \"\$(cat $d/ntp)\" = '192.0.2.3 192.0.2.4' ]"
ok "[ \"\$(cat $d/then)\" = '192.0.2.3 192.0.2.4' ]"
ok "[ \"\$(cat $d/resolv)\" = 'nameserver 192.0.2.1
nameserver 192.0.2.2' ]"
lease deconfig "" ""                        # the lease is gone: the servers stay until the next one
ok "[ \"\$(cat $d/ntp)\" = '192.0.2.3 192.0.2.4' ]"
lease renew "192.0.2.1" ""                  # a lease that names none
ok "[ -f $d/ntp ] && [ -z \"\$(cat $d/ntp)\" ]"
ok "[ ! -e $d/ntp.new ]"

ok "[ \"\$($SH $here/../ntp.script unsync 2>&1 >/dev/null)\" = 'ntp.script: unsync' ]"
ok "[ -x $here/../ntp.script ]"
ok "grep -qx 'file /etc/ntp.script \$fw/ntp.script 755 0 0' $here/../mkinitramfs.sh"
ok "grep -q '../ntp.script:/etc/ntp.script' $here/../obi/Makefile"
ok "! grep -qr 'ntpsync\\|ntpd -q' $here/../rcS $here/../obi/obi $here/../obi/Makefile $here/../mkinitramfs.sh"
rm -rf $d
echo "test_udhcpc: $n checks, $fail failures"
[ $fail -eq 0 ]
