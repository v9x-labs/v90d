#!/bin/sh
# Is the clock asked for until NTP sets it (fw/ntpsync.sh)? A stand-in for
# ntpd that fails a given number of times (as busybox's does when no answer
# comes) and then succeeds: ntpsync runs it until it succeeds, with -q and
# the server, and stops there.
#   tools/test_ntpsync.sh [SHELL]       (default sh; give "busybox sh" too)
SH=${1:-sh}; here=$(cd "$(dirname "$0")" && pwd); d=$(mktemp -d); fail=0; n=0
ok() { n=$((n+1)); if ! eval "$1"; then echo "  FAIL: $1"; fail=$((fail+1)); fi; }
cat > $d/ntpd <<EOF
#!/bin/sh
echo "\$*" >> $d/calls
c=\$(wc -l < $d/calls)
[ \$c -gt \$(cat $d/fails) ]
EOF
chmod +x $d/ntpd
sync_() { : > $d/calls; echo $1 > $d/fails; NTPD=$d/ntpd $SH $here/../ntpsync.sh 0 0 $2; }

sync_ 0 pool.ntp.org; r=$?; ok "[ $r -eq 0 ]"
ok "[ \$(wc -l < $d/calls) -eq 1 ]"                 # set at once: asked once
ok "grep -qx -- '-q -p pool.ntp.org' $d/calls"
sync_ 3 ntp.example; r=$?; ok "[ $r -eq 0 ]"
ok "[ \$(wc -l < $d/calls) -eq 4 ]"                 # three failures, then set: asked four times
ok "[ \$(grep -cx -- '-q -p ntp.example' $d/calls) -eq 4 ]"
# the defaults: 10 s first, then every 30 s, pool.ntp.org (read, not waited for)
ok "grep -q 'first=\${1:-10}; every=\${2:-30}; server=\${3:-pool.ntp.org}' $here/../ntpsync.sh"
# both images start it in the background in place of a single ntpd -q
ok "grep -q '^/etc/ntpsync.sh >/dev/null 2>&1 &\$' $here/../rcS"
ok "! grep -q 'ntpd -q' $here/../rcS"
ok "grep -q 'ntpsync.sh 15' $here/../obi/obi"
ok "! grep -q 'ntpd -q' $here/../obi/obi"
ok "grep -q '^file /etc/ntpsync.sh ' $here/../mkinitramfs.sh"

rm -rf $d
echo "ntpsync ($SH): $n checks, $fail failures"
[ $fail -eq 0 ]
