/* Fuzz target: telnet from the network both ways it comes: a bulletin
 * board's octets to the bbs service (telnet.c, telnet_rx) and a client of
 * the dial-out modem with RFC 2217 (rfc2217.c, rfc2217_rx), and the
 * caller's typing at the board prompt (bbs.c, bbs_edit). The first octet
 * says which; the rest goes in in pieces of the sizes its own octets give,
 * and what comes back out is sent through the other way (telnet_tx,
 * rfc2217_tx). Test side only. */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include "telnet.h"
#include "rfc2217.h"
#include "bbs.h"

static volatile unsigned sink;

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    static uint8_t data[4096], rep[4096], tx[8192];
    size_t i;
    if (n < 1) return 0;
    switch (d[0] % 3) {
    case 0: {
        telnet_t t;
        telnet_init(&t);
        d++; n--;
        while (n) {
            size_t piece = 1 + d[0] % 64, data_n = 0, rep_n = 0, txn = 0, took;
            if (piece > n) piece = n;
            took = telnet_rx(&t, d, piece, data, sizeof data, &data_n, rep, sizeof rep, &rep_n);
            if (took > piece || data_n > sizeof data || rep_n > sizeof rep) abort();
            took = telnet_tx(&t, data, data_n, tx, sizeof tx, &txn);
            if (took > data_n || txn > sizeof tx) abort();
            d += piece; n -= piece;
        }
        break;
    }
    case 1: {
        rfc2217_t t;
        int changed = 0;
        rfc2217_init(&t);
        sink += (unsigned)rfc2217_hello(&t, rep, sizeof rep);
        d++; n--;
        while (n) {
            size_t piece = 1 + d[0] % 64, data_n = 0, rep_n = 0, took = 0, k;
            if (piece > n) piece = n;
            t.purge = 0;
            rfc2217_rx(&t, d, piece, data, &data_n, rep, &rep_n, sizeof rep);
            if (data_n > piece || rep_n > sizeof rep) abort();
            k = rfc2217_tx(&t, data, data_n, tx, sizeof tx, &took);
            if (took > data_n || k > sizeof tx) abort();
            sink += (unsigned)rfc2217_modemstate(&t, d[0] & 1, d[0] & 2, rep, sizeof rep);
            sink += (unsigned)rfc2217_dtr(&t, &changed);
            d += piece; n -= piece;
        }
        break;
    }
    default: {
        bbs_edit_t e;
        uint8_t echo[3];
        size_t echo_n;
        bbs_edit_init(&e);
        for (i = 1; i < n; i++) {
            echo_n = 0;
            if (bbs_edit(&e, d[i], echo, &echo_n)) bbs_edit_init(&e);
            if (echo_n > 3) abort();
        }
        break;
    }
    }
    return 0;
}
