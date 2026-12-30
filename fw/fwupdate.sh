#!/bin/sh
# Install the v90d release named by $1 (a version like 0.6.0): download our own
# release file for this box and hand it to the box's flash tool. The daemon
# runs this for the Firmware page's Install button, only after the owner
# clicked, and only with a version it found on GitHub itself. Only our own
# release URL is fetched, and the version is checked here too. Overridable in
# the daemon with -U (tests); FWUPDATE_TMP names another place for the
# download (tests).
#
# With a second word, the ID of a pack of extra programs (fw/prog.sh), only
# that pack is taken from the file: the system in flash stays, and the box
# does not restart. HT80x only.
#
# One script for both images, /etc/fwupdate.sh in each (mkinitramfs.sh,
# obi/Makefile). Which box this is, its flash tool says:
#   HT80x    v90nv writes the inactive copy; then the init script is asked to
#            restart into it
#   OBi200   obinv (only there) takes the file as the Firmware page's upload
#            gives it, writes what differs and restarts the box
set -e
ver="$1"
pack="$2"
repo="${V90D_REPO:-v9x-labs/v90d}"
v90nv="${V90NV:-/usr/sbin/v90nv}"
obinv="${OBINV:-/usr/sbin/obinv}"
case "$ver" in
    '' | *[!0-9.]*) echo "fwupdate: bad version '$ver'" >&2; exit 2 ;;
esac
rel="https://github.com/$repo/releases/download/v$ver"
if [ -x "$obinv" ]; then
    board=obi200
    url="$rel/v90d-obi200.fw"
    tmp="${FWUPDATE_TMP:-/tmp/v90d-update.fw}"
    max=16777216        # FILE_MAX (obi/obinv.c): the largest file obinv takes
else
    board=ht80x
    # the release file for this box's model (`v90nv where`); HT802 if it does not say
    model=$("$v90nv" where 2>/dev/null | sed -n 's/^model=//p')
    case "$model" in
        ht801 | ht802 | ht812 | ht813) ;;
        *) model=ht802 ;;
    esac
    url="$rel/v90d-${model}fw.bin"
    tmp="${FWUPDATE_TMP:-/tmp/v90d-update.bin}${pack:+.$$}"      # (an update may be under way beside it)
    max=7340032         # NV_FILE_MAX (tools/nv.h): the largest file v90nv upgrade reads
fi
trap 'rm -f "$tmp" "$tmp.ok"' EXIT
rm -f "$tmp" "$tmp.ok"
echo "fwupdate: fetching $url"
# at most one octet more than the largest firmware, so that /tmp (in RAM)
# cannot be filled; a file that long is refused, never cut short and written.
# The note says wget finished (its status is lost in the pipe).
{ wget -q -T 60 -O - "$url" && : > "$tmp.ok"; } | head -c $((max + 1)) > "$tmp"
if [ $(wc -c < "$tmp") -gt $max ]; then
    echo "fwupdate: the file is larger than $max octets, too large to be a firmware for this box" >&2; exit 1
fi
[ -e "$tmp.ok" ] || { echo "fwupdate: the download failed" >&2; exit 1; }
case $board in
obi200)
    "$obinv" check "$tmp"
    echo "fwupdate: writing the flash"
    # restarts the box once it is written (OBINV_FLASH and the rest come from /obi/obi)
    "$obinv" serve-upgrade "$(wc -c < "$tmp")" < "$tmp" > /dev/null
    rm -f "$tmp"
    echo "fwupdate: done"
    ;;
ht80x)
    if [ -n "$pack" ]; then
        V90NV_TAKE=1 "$v90nv" prog-write "$pack" "$tmp"
        exit 0
    fi
    echo "fwupdate: writing the flash"
    V90NV_TAKE=1 "$v90nv" upgrade "$tmp"        # (it uses the file up)
    rm -f "$tmp"
    # the same note the Restart button leaves; fw/rcS sees it and reboots
    # into the copy just written
    : > /tmp/v90d.restart
    echo "fwupdate: done, restarting"
    ;;
esac
