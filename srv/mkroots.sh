#!/bin/sh
# The certificates v90capup trusts, as C: mkroots.sh NAME FILE.pem... > OUT.h
# Each file holds one PEM certificate; the header gets its DER octets and a
# table NAME[] of them (capup.c parses them at start). Used for the image's
# roots (roots/*.pem: capup_roots.h) and the host tests' (test/tls: their
# own test roots). Ours.
set -e
name=$1
shift
echo "/* made by mkroots.sh from $*: do not edit */"
i=0
for f in "$@"; do
    echo "static const unsigned char ${name}_$i[] = {"
    sed -e '/-----BEGIN CERTIFICATE-----/,/-----END CERTIFICATE-----/!d' -e '/-----/d' "$f" \
        | base64 -d | od -An -v -tx1 | sed -e 's/ \([0-9a-f][0-9a-f]\)/0x\1,/g' -e 's/^/   /'
    echo "};"
    i=$((i + 1))
done
echo "static const struct { const unsigned char *der; unsigned len; } ${name}[] = {"
i=0
for f in "$@"; do
    echo "    { ${name}_$i, sizeof ${name}_$i },"
    i=$((i + 1))
done
echo "};"
