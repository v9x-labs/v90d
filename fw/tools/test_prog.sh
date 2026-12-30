#!/bin/sh
# fw/prog.sh with the real flash tool on a made-up box, and a stand-in for
# the download: a program in "prog" starts with its arguments, is unpacked
# once, and is fetched when the flash does not have it.
set -e
fw=$(cd "$(dirname "$0")/.." && pwd)
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
fail=0
check() { if [ "$2" = "$3" ]; then :; else echo "  FAIL $1"; echo "    got:  $2"; echo "    want: $3"; fail=1; fi; }
printf '#!/bin/sh\necho "ran $$ $*"\n' > "$d/openvpn"
python3 "$fw/tools/mkprog.py" "$d/prog.bin" "$d/id" openvpn="$d/openvpn" > /dev/null
python3 "$fw/tools/test_v90nv_prog.py" --make-box "$d/prog.bin" "$d/with.bin" "$d/without.bin" "$d/fw.bin"
mkdir "$d/sbin" "$d/bin"
cp "$fw/prog.sh" "$d/sbin/openvpn"
printf '#!/bin/sh\nexec "%s" -f "%s" "$@"\n' "$fw/tools/v90nv.host" "$d/box.bin" > "$d/v90nv"
chmod +x "$d/v90nv"
cat > "$d/bin/wget" <<EOF2
#!/bin/sh
for a; do u=\$a; done
echo "\$u" >> "$d/asked"
[ -f "$d/site" ] && cat "$d/site"
EOF2
chmod +x "$d/bin/wget"
run() {
    PATH="$d/bin:$PATH" V90NV="$d/v90nv" OBINV="$d/none" PROG_DIR="$d/ram" PROG_ID="$d/id" PROG_LOG="$d/log" PROG_WAIT=0 \
        FWUPDATE="$fw/fwupdate.sh" FWUPDATE_TMP="$d/dl" "$d/sbin/openvpn" "$@"
}
again() { rm -rf "$d/ram" "$d/asked" "$d/log" "$d/site"; }

# in flash: runs under the caller's process number, with the arguments
cp "$d/with.bin" "$d/box.bin"; again
PATH="$d/bin:$PATH" V90NV="$d/v90nv" PROG_DIR="$d/ram" PROG_ID="$d/id" PROG_LOG="$d/log" "$d/sbin/openvpn" --config 'a b' > "$d/out" &
pid=$!; wait $pid
check "it runs in the script's place" "$(cat "$d/out")" "ran $pid --config a b"
check "nothing is fetched" "$(cat "$d/asked" 2>/dev/null)" ""
check "nothing is left beside it" "$(ls -d "$d"/ram*)" "$d/ram"
cmp -s "$d/with.bin" "$d/box.bin" || { echo "  FAIL starting it wrote to the flash"; fail=1; }
# a second time it comes from RAM
cp "$d/without.bin" "$d/box.bin"
run x > "$d/out"; check "the second time" "$(sed 's/ran [0-9]*/ran/' "$d/out")" "ran x"

# not in flash: the file of this version is fetched, the pack kept
cp "$d/without.bin" "$d/box.bin"; again; cp "$d/fw.bin" "$d/site"
run y > "$d/out"; check "fetched" "$(sed 's/ran [0-9]*/ran/' "$d/out")" "ran y"
check "from the release of this version" "$(cat "$d/asked")" "https://github.com/v9x-labs/v90d/releases/download/v$(cat "$fw/VERSION")/v90d-ht802fw.bin"
again; run z > "$d/out"; check "and kept" "$(sed 's/ran [0-9]*/ran/' "$d/out")" "ran z"
check "not fetched again" "$(cat "$d/asked" 2>/dev/null)" ""

# no network, or a file with another pack: it says so and ends
cp "$d/without.bin" "$d/box.bin"
for site in none other; do
    again; [ $site = none ] || head -c 100000 /dev/zero > "$d/site"
    rc=0; run > "$d/out" || rc=$?
    check "$site: it ends" "$rc $(cat "$d/out")" "1 "
    grep -q "next try is in ten minutes" "$d/log" || { echo "  FAIL $site: no word in the log"; fail=1; }
    cmp -s "$d/without.bin" "$d/box.bin" || { echo "  FAIL $site: something was written"; fail=1; }
    check "$site: nothing is left" "$(ls -d "$d"/ram* "$d"/dl* 2>/dev/null)" ""
done
# a pack that has the right name but is not the one this image was made
# with (a CRC-32 can be forged): never unpacked, from flash or fetched
cp "$d/id" "$d/id.good"
sed 's/ .*/ 0000000000000000000000000000000000000000000000000000000000000000/' "$d/id.good" > "$d/id"
for box in with without; do
    again; cp "$d/$box.bin" "$d/box.bin"; cp "$d/fw.bin" "$d/site"
    rc=0; run > "$d/out" || rc=$?
    check "forged, $box: it does not run" "$rc $(cat "$d/out")" "1 "
    check "forged, $box: nothing is unpacked" "$(ls -d "$d"/ram* 2>/dev/null)" ""
done
cp "$d/id.good" "$d/id"
[ $fail = 0 ] && echo "prog: all checks pass" || { echo "prog: FAILED"; exit 1; }
