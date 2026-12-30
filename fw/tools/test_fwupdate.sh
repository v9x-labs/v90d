#!/bin/sh
# The update download (fw/fwupdate.sh, the same script on the HT80x and on
# the OBi200), without the network or a flash: files made here, served by a
# stand-in for wget, handed to stand-ins for the flash tools. The board is
# told by the flash tool there is: obinv only on the OBi200. A file larger
# than the flash tool takes is refused before it fills /tmp, never cut short
# and written.
set -e
fw=$(cd "$(dirname "$0")/.." && pwd)
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
fail=0
check() { if [ "$2" = "$3" ]; then :; else echo "  FAIL $1"; echo "    got:  $2"; echo "    want: $3"; fail=1; fi; }
no() { [ ! -e "$2" ] || { echo "  FAIL $1"; fail=1; }; }

mkdir "$d/site" "$d/bin"
# stand-in: the last argument is the URL; serve its file name from the site
# directory to the file after -O (- is standard output), failing as wget
# does when there is none
good_wget() {
cat > "$d/bin/wget" <<EOF2
#!/bin/sh
out=; prev=
for a; do [ "\$prev" = -O ] && out=\$a; prev=\$a; u=\$a; done
echo "\$u" >> "$d/asked"
f="$d/site/\${u##*/}"
[ -f "\$f" ] || exit 8
if [ "\$out" = - ]; then cat "\$f"; else cat "\$f" > "\$out"; fi
EOF2
chmod +x "$d/bin/wget"
}
# a download that breaks off
broken_wget() { printf '#!/bin/sh\nhead -c 1000 /dev/zero; exit 4\n' > "$d/bin/wget"; }
# the flash tools: say what they were given, and write nothing (v90nv then
# fails, so that the script stops before its note for the restart). The
# model v90nv names is in $d/model.
cat > "$d/bin/v90nv" <<EOF2
#!/bin/sh
echo "\$1" >> "$d/v90nv-ran"
case "\$1" in
    where) [ -s "$d/model" ] || exit 2; echo model=\$(cat "$d/model") ;;
    upgrade) wc -c < "\$2" | tr -d ' ' > "$d/flashed"; exit 3 ;;
esac
EOF2
cat > "$d/bin/obinv" <<EOF2
#!/bin/sh
case "\$1" in
    check) wc -c < "\$2" | tr -d ' ' > "$d/checked" ;;
    serve-upgrade) echo "\$2" > "$d/flashed"; cat > /dev/null ;;
esac
EOF2
chmod +x "$d/bin/v90nv" "$d/bin/obinv"
good_wget
big() { rm -f "$d/site/"*; head -c "$1" /dev/zero > "$d/site/$2"; }
run() {     # run BOARD [VERSION]: the script as that board's image runs it
    rm -f "$d/flashed" "$d/checked" "$d/asked" "$d/v90nv-ran"
    if [ "$1" = obi ]; then o="$d/bin/obinv"; else o="$d/no-obinv"; fi
    PATH="$d/bin:$PATH" V90NV="$d/bin/v90nv" OBINV="$o" FWUPDATE_TMP="$d/tmp" sh "$fw/fwupdate.sh" "${2-1.2.3}" > "$d/out" 2>&1
}
rel=https://github.com/v9x-labs/v90d/releases/download/v1.2.3

# both: a version that is not one is refused before anything is fetched
for b in ht obi; do
    rc=0; run $b '1.2;reboot' || rc=$?
    check "$b: a bad version" $rc 2
    no "$b: something fetched for a bad version" "$d/asked"
done

# the HT80x: v90nv upgrade reads at most NV_FILE_MAX (fw/tools/nv.h)
max=7340032
grep -q "define NV_FILE_MAX *0x700000ul" "$fw/tools/nv.h" || { echo "  FAIL NV_FILE_MAX is no longer 7 MiB"; fail=1; }
echo ht802 > "$d/model"
big $max v90d-ht802fw.bin
if run ht; then echo "  FAIL the stand-in v90nv refused, yet success"; fail=1; fi
check "the URL" "$(cat "$d/asked")" "$rel/v90d-ht802fw.bin"
check "a file of exactly the largest size is written whole" "$(cat "$d/flashed" 2>/dev/null)" "$max"
no "the HT80x: obinv's step taken" "$d/checked"
no "the download is left behind" "$d/tmp"
big $((max + 1)) v90d-ht802fw.bin
if run ht; then echo "  FAIL a file too large, yet success"; fail=1; fi
no "a file too large was written" "$d/flashed"
grep -q "larger than $max" "$d/out" || { echo "  FAIL no word of the file being too large: $(cat "$d/out")"; fail=1; }
no "the download is left behind" "$d/tmp"
rm "$d/site/v90d-ht802fw.bin"
if run ht; then echo "  FAIL nothing fetched, yet success"; fail=1; fi
no "nothing fetched, yet written" "$d/flashed"
broken_wget
if run ht; then echo "  FAIL a download that broke off, yet success"; fail=1; fi
no "a download that broke off was written" "$d/flashed"
good_wget
# the file for the model v90nv names; the HT802's when it names none
for m in ht801 ht802 ht812 ht813 ''; do
    echo $m > "$d/model"
    big 1000 v90d-${m:-ht802}fw.bin
    run ht || :
    check "the file for model '$m'" "$(cat "$d/asked")" "$rel/v90d-${m:-ht802}fw.bin"
    check "the file for model '$m' is written" "$(cat "$d/flashed" 2>/dev/null)" 1000
done

# the OBi200: obinv takes at most FILE_MAX (fw/obi/obinv.c)
max=16777216
grep -q "define FILE_MAX *(16u << 20)" "$fw/obi/obinv.c" || { echo "  FAIL obinv's FILE_MAX is no longer 16 MiB"; fail=1; }
big $max v90d-obi200.fw
run obi || { echo "  FAIL the OBi200's update failed: $(cat "$d/out")"; fail=1; }
check "the OBi200's URL" "$(cat "$d/asked")" "$rel/v90d-obi200.fw"
check "the OBi200: the file is checked first" "$(cat "$d/checked" 2>/dev/null)" "$max"
check "the OBi200: a file of exactly the largest size is written whole" "$(cat "$d/flashed" 2>/dev/null)" "$max"
check "the OBi200: the last word" "$(tail -n 1 "$d/out")" "fwupdate: done"
no "the OBi200: v90nv was run" "$d/v90nv-ran"
no "the OBi200's download is left behind" "$d/tmp"
big $((max + 1)) v90d-obi200.fw
if run obi; then echo "  FAIL the OBi200: a file too large, yet success"; fail=1; fi
no "the OBi200: a file too large was checked" "$d/checked"
no "the OBi200: a file too large was written" "$d/flashed"
grep -q "larger than $max" "$d/out" || { echo "  FAIL the OBi200: no word of the file being too large"; fail=1; }
no "the OBi200's download is left behind" "$d/tmp"
rm "$d/site/v90d-obi200.fw"
if run obi; then echo "  FAIL the OBi200: nothing fetched, yet success"; fail=1; fi
no "the OBi200: nothing fetched, yet written" "$d/flashed"
broken_wget
if run obi; then echo "  FAIL the OBi200: a download that broke off, yet success"; fail=1; fi
no "the OBi200: a download that broke off was handed on" "$d/checked"
no "the OBi200: a download that broke off was written" "$d/flashed"
good_wget

# each image installs this one script as /etc/fwupdate.sh
grep -q '^file /etc/fwupdate.sh \$fw/fwupdate.sh ' "$fw/mkinitramfs.sh" || { echo "  FAIL the HT80x image does not take fw/fwupdate.sh"; fail=1; }
grep -q '\.\./fwupdate.sh:/etc/fwupdate.sh' "$fw/obi/Makefile" || { echo "  FAIL the OBi200 image does not take fw/fwupdate.sh"; fail=1; }

[ $fail = 0 ] && echo "fwupdate: all checks pass" || { echo "fwupdate: FAILED"; exit 1; }
