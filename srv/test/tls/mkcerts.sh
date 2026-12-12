#!/bin/sh
# The certificates test/test_diagsvc.c's TLS server shows the upload's
# client (capup.c), made once with OpenSSL 3 and kept in the tree (the
# tests do not need OpenSSL). Test keys only: they guard nothing.
#   sh mkcerts.sh        (in this directory) writes them all again
#
#   root-rsa.pem, root-ec.pem   the roots the test client trusts
#                               (build/capup_testroots.h): RSA 2048, P-384
#   int-ec.pem                  an intermediate under root-ec (P-256)
#   srv-ec.pem     localhost, P-256, under int-ec (the chain: srv-ec-chain.pem)
#   srv-rsa.pem    localhost, RSA, under root-rsa
#   srv-other.pem  other.example (a name not asked for), under int-ec
#   srv-expired.pem localhost, valid in 2020 only, under int-ec
#   srv-lapsed.pem  localhost, valid from 2024-06 to 2025-06, under int-ec:
#                   expired after the tests' build time (2024-01-01) and
#                   before today
#   srv-untrusted.pem localhost, under a root the client does not have
#   srv-*-key.pem  the servers' keys (the roots' are not kept)
set -e
cd "$(dirname "$0")"
umask 022
far=20461231000000Z
now=20260101000000Z

ca_ext() { printf 'basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\nsubjectKeyIdentifier=hash\n' > ca.ext; }
leaf_ext() { printf 'basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=DNS:%s\nauthorityKeyIdentifier=keyid\n' "$1" > leaf.ext; }

# a self-signed root: name keyalg-args...
root() {
    n=$1; shift
    openssl genpkey "$@" -out "$n-key.pem" 2>/dev/null
    openssl req -new -key "$n-key.pem" -subj "/O=v90d tests/CN=$n" -out "$n.csr"
    ca_ext
    openssl x509 -req -in "$n.csr" -key "$n-key.pem" -extfile ca.ext -not_before $now -not_after $far -out "$n.pem" 2>/dev/null
    rm -f "$n.csr"
}
# a certificate signed by ca: name ca ext-kind(ca|DNSNAME) not_before not_after keyalg-args...
cert() {
    n=$1 ca=$2 kind=$3 nb=$4 na=$5; shift 5
    openssl genpkey "$@" -out "$n-key.pem" 2>/dev/null
    openssl req -new -key "$n-key.pem" -subj "/O=v90d tests/CN=$n" -out "$n.csr"
    if [ "$kind" = ca ]; then ca_ext; ext=ca.ext; else leaf_ext "$kind"; ext=leaf.ext; fi
    openssl x509 -req -in "$n.csr" -CA "$ca.pem" -CAkey "$ca-key.pem" -set_serial "0x$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')" \
        -extfile "$ext" -not_before "$nb" -not_after "$na" -out "$n.pem" 2>/dev/null
    rm -f "$n.csr"
}

EC256="-algorithm EC -pkeyopt ec_paramgen_curve:P-256"
EC384="-algorithm EC -pkeyopt ec_paramgen_curve:P-384"
RSA="-algorithm RSA -pkeyopt rsa_keygen_bits:2048"

root root-rsa $RSA
root root-ec $EC384
root root-other $EC256
cert int-ec root-ec ca $now $far $EC256
cert srv-ec int-ec localhost $now $far $EC256
cert srv-rsa root-rsa localhost $now $far $RSA
cert srv-other int-ec other.example $now $far $EC256
cert srv-expired int-ec localhost 20200101000000Z 20201231000000Z $EC256
cert srv-lapsed int-ec localhost 20240601000000Z 20250601000000Z $EC256
cert srv-untrusted root-other localhost $now $far $EC256
cat srv-ec.pem int-ec.pem > srv-ec-chain.pem
cat srv-other.pem int-ec.pem > srv-other-chain.pem
cat srv-expired.pem int-ec.pem > srv-expired-chain.pem
cat srv-lapsed.pem int-ec.pem > srv-lapsed-chain.pem
rm -f ca.ext leaf.ext root-other-key.pem root-ec-key.pem root-rsa-key.pem int-ec-key.pem
