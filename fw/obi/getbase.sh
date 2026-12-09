#!/bin/sh
# Fetch the OBi firmware file the OBi200's v90d file is built from: the
# community firmware arrynrob14 (obifirmware.com; it replaced arrynrob13 there), checked against the
# SHA-256 the v90d builds were tested with. Prints the file's path.
#   sh fw/obi/getbase.sh            (into fw/obi/dl/)
#   make -C fw/obi image BASE=$(sh fw/obi/getbase.sh)
set -e
here=$(cd "$(dirname "$0")" && pwd)
NAME=OBi2xx-3-2-2-8680EX-arrynrob14.fw
URL=https://obifirmware.com/fw/$NAME
SHA=93ff89fa5f68734a9a3d5ab51cd3b0f56aa64d4123663770b59a3a4334db651c
F=$here/dl/$NAME
mkdir -p "$here/dl"
if ! { [ -f "$F" ] && echo "$SHA  $F" | sha256sum -c --status; }; then
    echo "fetching $URL" >&2
    curl -fsSL --retry 3 -o "$F.part" "$URL"
    echo "$SHA  $F.part" | sha256sum -c --status || { echo "$NAME: checksum does not match" >&2; rm -f "$F.part"; exit 1; }
    mv "$F.part" "$F"
fi
echo "$F"
