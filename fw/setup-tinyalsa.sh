#!/bin/sh
# Fetch and unpack TinyALSA alone, like fw/setup-libv90m.sh.
#   sh fw/setup-tinyalsa.sh
set -eu
fw=$(CDPATH= cd "$(dirname "$0")" && pwd)
top=$(dirname "$fw")
# Keep the release pins together in fw/setup.sh.
TINYALSA_VER=$(sed -n 's/^TINYALSA_VER=//p' "$fw/setup.sh")
TINYALSA_SHA=$(sed -n 's/^TINYALSA_SHA=//p' "$fw/setup.sh")
: "${TINYALSA_VER:?missing TinyALSA version}" "${TINYALSA_SHA:?missing TinyALSA checksum}"
name=tinyalsa-$TINYALSA_VER
archive=$fw/dl/$name.tar.gz
src=$top/tinyalsa
url=https://github.com/tinyalsa/tinyalsa/archive/refs/tags/v$TINYALSA_VER.tar.gz

mkdir -p "$fw/dl"
work=$(mktemp -d "$top/.tinyalsa.XXXXXX")
trap 'rm -rf "$work"' EXIT
trap 'exit 1' HUP INT TERM

valid() {
    [ -f "$1" ] && printf '%s  %s\n' "$TINYALSA_SHA" "$1" | sha256sum -c --status
}

if valid "$archive"; then
    echo "have $name.tar.gz"
else
    echo "fetching $url"
    curl -fL --retry 3 --connect-timeout 30 -o "$work/archive" "$url"
    valid "$work/archive" || { echo "$name: checksum does not match" >&2; exit 1; }
    mv "$work/archive" "$archive"
fi

# Never replace a developer checkout or a symlink.
if [ -e "$src" ] || [ -L "$src" ]; then
    if [ -L "$src" ] || [ -e "$src/.git" ] || [ ! -f "$src/.tinyalsa-version" ]; then
        echo "Refusing to replace $src. Move it aside or use TINYALSA_SRC." >&2
        exit 1
    fi
    if [ -f "$src/src/Makefile" ] && [ -f "$src/include/tinyalsa/asoundlib.h" ] &&
       [ "$(cat "$src/.tinyalsa-version")" = "$TINYALSA_VER" ]; then
        exit 0
    fi
fi
echo "unpacking TinyALSA $TINYALSA_VER"
tar -C "$work" -xzf "$archive"
echo "$TINYALSA_VER" > "$work/$name/.tinyalsa-version"
if [ -d "$src" ]; then mv "$src" "$work/previous"; fi
mv -T "$work/$name" "$src"
