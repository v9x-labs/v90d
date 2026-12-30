/* See nv.h. The extra programs, packed, in our set's "prog" partition
 * (tools/mkprog.py makes the pack; DESIGN.md, "The extra programs in prog").
 *
 * The stock boot loader starts our set only while all three partitions add
 * up, so writing here must never leave "prog" bad. It cannot: the header
 * covers the stub in the partition's first sector and nothing else, and
 * that sector is never erased. A set that the stock upgrade page has just
 * installed has a header that covers the pack as well. Before the first
 * write behind it the header's length is cut down to the stub's: the length
 * ends in 0xE00 before and after, so this only clears bits, and since every
 * sector of the payload adds up to 0 by itself, any length in between that
 * a power cut could leave is a good one too. */
#include <stdio.h>
#include <string.h>
#include "nv.h"

static const uint8_t PK_MAGIC[4] = { 'V', '9', '0', 'P' };
static const uint8_t ZERO4[4] = { 0, 0, 0, 0 };
#define PK_ROOM (NV_PROG_SIZE - NV_SECTOR)      /* for the pack's sectors */

static void say(char *msg, size_t cap, const char *text) { if (cap) snprintf(msg, cap, "%s", text); }
static uint32_t sectors_of(uint32_t len) { return (NV_PK_HDR + len + NV_PK_DATA - 1) / NV_PK_DATA; }

/* The pack in a "prog" payload of a firmware file. 0: there is one and it
 * is whole, or there is none (pk->n 0). Else what is wrong with it. */
const char *nv_pack_check(const uint8_t *p, size_t n, nv_pack *pk)
{
    uint32_t len, i, left, crc = 0; const uint8_t *s;
    memset(pk, 0, sizeof *pk);
    if (n < NV_PK_STUB + NV_SECTOR || memcmp(p + NV_PK_STUB, PK_MAGIC, 4)) return 0;
    s = p + NV_PK_STUB;
    len = nv_le32(s + 4);
    if (len == 0 || len > PK_ROOM || sectors_of(len) > PK_ROOM / NV_SECTOR || n != NV_PK_STUB + (size_t)sectors_of(len) * NV_SECTOR)
        return "the programs in the firmware file are damaged";
    if (nv_gs_sum(p, NV_PK_STUB)) return "the programs in the firmware file are damaged";
    for (i = 0, left = len; i < sectors_of(len); i++) {
        uint32_t skip = i ? 0 : NV_PK_HDR, k = NV_PK_DATA - skip;
        if (k > left) k = left;
        if (nv_gs_sum(s + i * NV_SECTOR, NV_SECTOR)) return "the programs in the firmware file are damaged";
        crc = nv_crc32_more(crc, s + i * NV_SECTOR + skip, k);
        left -= k;
    }
    if (crc != nv_le32(s + 8)) return "the programs in the firmware file are damaged (their checksum is wrong)";
    pk->p = s; pk->n = sectors_of(len) * NV_SECTOR; pk->id = crc;
    return 0;
}

/* The pack in flash, if it is the one called id: its archive goes to out
 * (0: only looked at). 0 done, 1 not there, <0 flash trouble. */
int nv_prog_read(nvflash *f, const nv_where *w, uint32_t id, FILE *out)
{
    uint8_t b[NV_SECTOR]; uint32_t len, left, crc, at, i; int pass, r;
    if (!w->prog) return 1;
    at = w->prog + NV_SECTOR;
    if ((r = nf_read(f, at, b, NV_PK_HDR)) != NV_OK) return r;
    len = nv_le32(b + 4);
    if (memcmp(b, PK_MAGIC, 4) || nv_le32(b + 8) != id || len == 0 || len > PK_ROOM || sectors_of(len) > PK_ROOM / NV_SECTOR) return 1;
    for (pass = 0; pass < (out ? 2 : 1); pass++) {      /* added up first, then handed out */
        for (i = 0, left = len, crc = 0; left; i++) {
            uint32_t skip = i ? 0 : NV_PK_HDR, k = NV_PK_DATA - skip;
            if (k > left) k = left;
            if ((r = nf_read(f, at + i * NV_SECTOR, b, NV_SECTOR)) != NV_OK) return r;
            if (pass) { if (fwrite(b + skip, 1, k, out) != k) return NV_E_IO; }
            else crc = nv_crc32_more(crc, b + skip, k);
            left -= k;
        }
        if (!pass && crc != id) return 1;
    }
    return out && fflush(out) ? NV_E_IO : 0;
}

/* the header covers the stub alone */
static int prog_trim(nvflash *f, uint32_t prog)
{
    uint8_t b[NV_SECTOR], len[4]; uint32_t used; int r;
    if ((r = nf_read(f, prog, b, NV_SECTOR)) != NV_OK) return r;
    used = nv_le32(b + 12);
    if (used <= NV_PK_STUB) return NV_OK;
    if (used % NV_SECTOR != NV_PK_STUB || (uint16_t)(nv_gs_sum(b + LD_GS_HDR, NV_PK_STUB) + (b[0x12] | b[0x13] << 8))) return NV_E_RANGE;
    nv_put_le32(len, NV_PK_STUB);
    return nf_program(f, prog + 12, len, 4);
}

int nv_prog_write(nvflash *f, const nv_where *w, const nv_pack *pk, char *msg, size_t cap)
{
    uint8_t b[NV_SECTOR]; uint32_t at, i; int r, same = 1;
    if (!pk->n) { say(msg, cap, "the file holds no extra programs"); return 1; }
    if (!w->prog || !w->set_whole) { say(msg, cap, "there is no place for the extra programs: our set is not whole in flash"); return 1; }
    if (pk->n > PK_ROOM) return NV_E_RANGE;
    at = w->prog + NV_SECTOR;
    for (i = 0; i < pk->n && same; i += NV_SECTOR) {
        if ((r = nf_read(f, at + i, b, NV_SECTOR)) != NV_OK) return r;
        same = !memcmp(b, pk->p + i, NV_SECTOR);
    }
    if (same) { say(msg, cap, "the extra programs are already there"); return 0; }
    if ((r = prog_trim(f, w->prog)) != NV_OK) return r;
    /* the old pack stops being one, the new one becomes one with its last
     * write: a start in between finds none */
    if ((r = nf_read(f, at, b, 4)) != NV_OK) return r;
    if (!memcmp(b, PK_MAGIC, 4) && (r = nf_program(f, at, ZERO4, 4)) != NV_OK) return r;
    if ((r = nf_erase(f, at, pk->n)) != NV_OK) return r;
    if ((r = nf_program(f, at + 4, pk->p + 4, pk->n - 4)) != NV_OK) return r;
    if ((r = nf_program(f, at, PK_MAGIC, 4)) != NV_OK) return r;
    if ((r = nv_prog_read(f, w, pk->id, 0)) != 0) return r < 0 ? r : NV_E_VERIFY;
    say(msg, cap, "the extra programs are written");
    return 0;
}

/* The whole of an upgrade: the system, then the programs that came with it.
 * Programs that cannot be kept do not make the upgrade a failed one: the
 * box fetches them when they are wanted (fw/prog.sh). */
int nv_install(nvflash *f, const nv_where *w, const uint8_t *hdr, const uint8_t *img, size_t len, const nv_pack *pk, char *msg, size_t cap)
{
    char more[100] = ""; size_t n; int r = nv_upgrade_write(f, w, hdr, img, len, msg, cap);
    if (r || !pk->n) return r;
    if ((r = nv_prog_write(f, w, pk, more, sizeof more)) < 0) snprintf(more, sizeof more, "the extra programs could not be kept (%d)", r);
    n = strlen(msg);
    if (n < cap) snprintf(msg + n, cap - n, "; %s", more);
    return 0;
}
