/* See nv.h. The formats v90nv reads and writes. The stock firmware file
 * format is the one fw/tools/mkgsfw.py builds (HARDWARE.md, "Firmware image
 * format"); the AES is written here from FIPS-197, tables computed, because
 * a file for the stock upgrade page comes enciphered and the owner of a
 * box should be able to hand the same file to our own page. */
#include <stdio.h>
#include <string.h>
#include "nv.h"

/* The CRC-32 of zlib, the loader's (ld_crc32) eight bits at a time: v90nv
 * adds up the whole system image (2.2 MB) at every `where`, and the loader
 * keeps its table of 16 for its size. tools/test_nvcrc.c holds the two to
 * the same answers. */
static const uint32_t crc_table[256] = {
    0x00000000ul, 0x77073096ul, 0xEE0E612Cul, 0x990951BAul, 0x076DC419ul, 0x706AF48Ful,
    0xE963A535ul, 0x9E6495A3ul, 0x0EDB8832ul, 0x79DCB8A4ul, 0xE0D5E91Eul, 0x97D2D988ul,
    0x09B64C2Bul, 0x7EB17CBDul, 0xE7B82D07ul, 0x90BF1D91ul, 0x1DB71064ul, 0x6AB020F2ul,
    0xF3B97148ul, 0x84BE41DEul, 0x1ADAD47Dul, 0x6DDDE4EBul, 0xF4D4B551ul, 0x83D385C7ul,
    0x136C9856ul, 0x646BA8C0ul, 0xFD62F97Aul, 0x8A65C9ECul, 0x14015C4Ful, 0x63066CD9ul,
    0xFA0F3D63ul, 0x8D080DF5ul, 0x3B6E20C8ul, 0x4C69105Eul, 0xD56041E4ul, 0xA2677172ul,
    0x3C03E4D1ul, 0x4B04D447ul, 0xD20D85FDul, 0xA50AB56Bul, 0x35B5A8FAul, 0x42B2986Cul,
    0xDBBBC9D6ul, 0xACBCF940ul, 0x32D86CE3ul, 0x45DF5C75ul, 0xDCD60DCFul, 0xABD13D59ul,
    0x26D930ACul, 0x51DE003Aul, 0xC8D75180ul, 0xBFD06116ul, 0x21B4F4B5ul, 0x56B3C423ul,
    0xCFBA9599ul, 0xB8BDA50Ful, 0x2802B89Eul, 0x5F058808ul, 0xC60CD9B2ul, 0xB10BE924ul,
    0x2F6F7C87ul, 0x58684C11ul, 0xC1611DABul, 0xB6662D3Dul, 0x76DC4190ul, 0x01DB7106ul,
    0x98D220BCul, 0xEFD5102Aul, 0x71B18589ul, 0x06B6B51Ful, 0x9FBFE4A5ul, 0xE8B8D433ul,
    0x7807C9A2ul, 0x0F00F934ul, 0x9609A88Eul, 0xE10E9818ul, 0x7F6A0DBBul, 0x086D3D2Dul,
    0x91646C97ul, 0xE6635C01ul, 0x6B6B51F4ul, 0x1C6C6162ul, 0x856530D8ul, 0xF262004Eul,
    0x6C0695EDul, 0x1B01A57Bul, 0x8208F4C1ul, 0xF50FC457ul, 0x65B0D9C6ul, 0x12B7E950ul,
    0x8BBEB8EAul, 0xFCB9887Cul, 0x62DD1DDFul, 0x15DA2D49ul, 0x8CD37CF3ul, 0xFBD44C65ul,
    0x4DB26158ul, 0x3AB551CEul, 0xA3BC0074ul, 0xD4BB30E2ul, 0x4ADFA541ul, 0x3DD895D7ul,
    0xA4D1C46Dul, 0xD3D6F4FBul, 0x4369E96Aul, 0x346ED9FCul, 0xAD678846ul, 0xDA60B8D0ul,
    0x44042D73ul, 0x33031DE5ul, 0xAA0A4C5Ful, 0xDD0D7CC9ul, 0x5005713Cul, 0x270241AAul,
    0xBE0B1010ul, 0xC90C2086ul, 0x5768B525ul, 0x206F85B3ul, 0xB966D409ul, 0xCE61E49Ful,
    0x5EDEF90Eul, 0x29D9C998ul, 0xB0D09822ul, 0xC7D7A8B4ul, 0x59B33D17ul, 0x2EB40D81ul,
    0xB7BD5C3Bul, 0xC0BA6CADul, 0xEDB88320ul, 0x9ABFB3B6ul, 0x03B6E20Cul, 0x74B1D29Aul,
    0xEAD54739ul, 0x9DD277AFul, 0x04DB2615ul, 0x73DC1683ul, 0xE3630B12ul, 0x94643B84ul,
    0x0D6D6A3Eul, 0x7A6A5AA8ul, 0xE40ECF0Bul, 0x9309FF9Dul, 0x0A00AE27ul, 0x7D079EB1ul,
    0xF00F9344ul, 0x8708A3D2ul, 0x1E01F268ul, 0x6906C2FEul, 0xF762575Dul, 0x806567CBul,
    0x196C3671ul, 0x6E6B06E7ul, 0xFED41B76ul, 0x89D32BE0ul, 0x10DA7A5Aul, 0x67DD4ACCul,
    0xF9B9DF6Ful, 0x8EBEEFF9ul, 0x17B7BE43ul, 0x60B08ED5ul, 0xD6D6A3E8ul, 0xA1D1937Eul,
    0x38D8C2C4ul, 0x4FDFF252ul, 0xD1BB67F1ul, 0xA6BC5767ul, 0x3FB506DDul, 0x48B2364Bul,
    0xD80D2BDAul, 0xAF0A1B4Cul, 0x36034AF6ul, 0x41047A60ul, 0xDF60EFC3ul, 0xA867DF55ul,
    0x316E8EEFul, 0x4669BE79ul, 0xCB61B38Cul, 0xBC66831Aul, 0x256FD2A0ul, 0x5268E236ul,
    0xCC0C7795ul, 0xBB0B4703ul, 0x220216B9ul, 0x5505262Ful, 0xC5BA3BBEul, 0xB2BD0B28ul,
    0x2BB45A92ul, 0x5CB36A04ul, 0xC2D7FFA7ul, 0xB5D0CF31ul, 0x2CD99E8Bul, 0x5BDEAE1Dul,
    0x9B64C2B0ul, 0xEC63F226ul, 0x756AA39Cul, 0x026D930Aul, 0x9C0906A9ul, 0xEB0E363Ful,
    0x72076785ul, 0x05005713ul, 0x95BF4A82ul, 0xE2B87A14ul, 0x7BB12BAEul, 0x0CB61B38ul,
    0x92D28E9Bul, 0xE5D5BE0Dul, 0x7CDCEFB7ul, 0x0BDBDF21ul, 0x86D3D2D4ul, 0xF1D4E242ul,
    0x68DDB3F8ul, 0x1FDA836Eul, 0x81BE16CDul, 0xF6B9265Bul, 0x6FB077E1ul, 0x18B74777ul,
    0x88085AE6ul, 0xFF0F6A70ul, 0x66063BCAul, 0x11010B5Cul, 0x8F659EFFul, 0xF862AE69ul,
    0x616BFFD3ul, 0x166CCF45ul, 0xA00AE278ul, 0xD70DD2EEul, 0x4E048354ul, 0x3903B3C2ul,
    0xA7672661ul, 0xD06016F7ul, 0x4969474Dul, 0x3E6E77DBul, 0xAED16A4Aul, 0xD9D65ADCul,
    0x40DF0B66ul, 0x37D83BF0ul, 0xA9BCAE53ul, 0xDEBB9EC5ul, 0x47B2CF7Ful, 0x30B5FFE9ul,
    0xBDBDF21Cul, 0xCABAC28Aul, 0x53B39330ul, 0x24B4A3A6ul, 0xBAD03605ul, 0xCDD70693ul,
    0x54DE5729ul, 0x23D967BFul, 0xB3667A2Eul, 0xC4614AB8ul, 0x5D681B02ul, 0x2A6F2B94ul,
    0xB40BBE37ul, 0xC30C8EA1ul, 0x5A05DF1Bul, 0x2D02EF8Dul
};
uint32_t nv_crc32_more(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) crc = crc_table[(crc ^ *p++) & 255] ^ (crc >> 8);
    return ~crc;
}
uint32_t nv_crc32(const uint8_t *p, size_t n) { return nv_crc32_more(0, p, n); }
uint32_t nv_le32(const uint8_t *p) { return ld_le32(p); }
uint32_t nv_be32(const uint8_t *p) { return ld_be32(p); }
void nv_put_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static unsigned le16(const uint8_t *p) { return p[0] | ((unsigned)p[1] << 8); }

uint16_t nv_gs_sum(const uint8_t *p, size_t n)
{
    uint32_t s = 0; size_t i;
    for (i = 0; i + 1 < n; i += 2) s += le16(p + i);
    return (uint16_t)s;
}

/* ---- U-Boot image ---- */
int nv_uimage_hdr_ok(const uint8_t *h)
{
    uint8_t c[NV_UI_HDR];
    if (nv_be32(h) != NV_UI_MAGIC) return 0;
    memcpy(c, h, NV_UI_HDR); memset(c + 4, 0, 4);
    return nv_crc32(c, NV_UI_HDR) == nv_be32(h + 4);
}

/* the model an image names itself for: "v90d MODEL VERSION" -> out = MODEL.
 * 1 on success, 0 if the name is not "v90d MODEL VERSION" (a model token and
 * a version after it). */
int nv_image_model(const uint8_t *img, char *out, size_t cap)
{
    static const char pfx[] = LD_SYSTEM_NAME " ";    /* "v90d " */
    const char *name = (const char *)img + 32, *m, *e;
    size_t i;
    if (cap) out[0] = '\0';
    if (strncmp(name, pfx, sizeof pfx - 1)) return 0;
    m = name + sizeof pfx - 1;
    for (e = m; *e && *e != ' '; e++) ;
    if (e == m || *e != ' ' || e[1] == '\0') return 0;   /* need a model and a version after it */
    for (i = 0; i + 1 < cap && m + i < e; i++) out[i] = m[i];
    if (cap) out[i] = '\0';
    return 1;
}

const char *nv_uimage_check(const uint8_t *p, size_t n, size_t *len)
{
    static const char *const models[] = NV_MODELS;
    const char *name = (const char *)p + 32;
    char m[8]; uint32_t size; size_t i, mi; int known = 0;
    if (n < NV_UI_HDR || nv_be32(p) != NV_UI_MAGIC) return "this is not a v90d system image";
    if (!nv_uimage_hdr_ok(p)) return "the image header is damaged (its checksum is wrong)";
    if (memchr(p + 32, 0, 32) == 0) return "the image has no proper name";
    if (!strncmp(name, LD_LOADER_NAME, sizeof LD_LOADER_NAME - 1)) return "this is the loader, not a system image";
    /* name the image for an HT80x model: "v90d ht801 ..." or "v90d ht802 ..." */
    if (!nv_image_model(p, m, sizeof m)) return "the image is not a v90d system (its name is not \"v90d MODEL VERSION\")";
    for (mi = 0; mi < sizeof models / sizeof *models; mi++) if (!strcmp(m, models[mi])) known = 1;
    if (!known) return "the image is for an HT80x model this firmware does not know";
    for (i = 32; p[i]; i++) if (p[i] < 0x20 || p[i] > 0x7E) return "the image has no proper name";
    if (p[28] != 5 || p[29] != 2 || p[30] != 2 || p[31] != 0) return "the image is not an uncompressed ARM Linux kernel image";
    if (nv_be32(p + 16) != LD_LOAD || nv_be32(p + 20) != LD_LOAD) return "the image is built for another load address";
    size = nv_be32(p + 12);
    if (size == 0 || size > NV_IMAGE_MAX) return "the image does not fit the flash partition";
    if (size > n - NV_UI_HDR) return "the image is cut short";
    /* what follows may only be the padding of the firmware file format */
    if (n - NV_UI_HDR - size >= 32) return "the file is longer than the image in it";
    for (i = NV_UI_HDR + size; i < n; i++) if (p[i]) return "the file is longer than the image in it";
    if (nv_crc32(p + NV_UI_HDR, size) != nv_be32(p + 24)) return "the image is damaged (its checksum is wrong)";
    /* everything above is to say what is wrong; what counts is the loader's own test */
    if (ld_image_hdr(p) != size) return "the loader would not start this image";
    *len = NV_UI_HDR + size;
    return 0;
}

/* ---- AES-128, the inverse cipher only ---- */
static uint8_t sbox[256], inv[256];
static uint8_t xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1B : 0)); }
static uint8_t mul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    for (; b; b >>= 1, a = xt(a)) if (b & 1) r ^= a;
    return r;
}
static void tables(void)
{
    unsigned v, i; uint8_t e[255], l[256], x = 1;
    if (sbox[0]) return;
    for (i = 0; i < 255; i++) { e[i] = x; l[x] = (uint8_t)i; x ^= xt(x); }  /* powers of 3 */
    for (v = 0; v < 256; v++) {
        uint8_t q = v ? e[(255 - l[v]) % 255] : 0, s = q;
        for (i = 1; i < 5; i++) s ^= (uint8_t)((q << i) | (q >> (8 - i)));
        sbox[v] = s ^ 0x63;
    }
    for (v = 0; v < 256; v++) inv[sbox[v]] = (uint8_t)v;
}
static void decrypt_block(const uint8_t rk[176], uint8_t s[16])
{
    int r, i; uint8_t t[16];
    for (i = 0; i < 16; i++) s[i] ^= rk[160 + i];
    for (r = 9; ; r--) {
        for (i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = inv[s[i]];    /* rows back, octets back */
        for (i = 0; i < 16; i++) s[i] = t[i] ^ rk[16 * r + i];
        if (r == 0) return;
        for (i = 0; i < 16; i += 4) {
            uint8_t a = s[i], b = s[i + 1], c = s[i + 2], d = s[i + 3];
            s[i]     = mul(a, 14) ^ mul(b, 11) ^ mul(c, 13) ^ mul(d, 9);
            s[i + 1] = mul(a, 9) ^ mul(b, 14) ^ mul(c, 11) ^ mul(d, 13);
            s[i + 2] = mul(a, 13) ^ mul(b, 9) ^ mul(c, 14) ^ mul(d, 11);
            s[i + 3] = mul(a, 11) ^ mul(b, 13) ^ mul(c, 9) ^ mul(d, 14);
        }
    }
}
void nv_aes128_decrypt_units(const uint8_t key[16], uint8_t *p, size_t n)
{
    static const uint8_t iv[16] = { 'G', 'r', 'a', 'n', 'd', 's', 't', 'r', 'e', 'a', 'm', ' ', 'I', 'n', 'c', '.' };
    uint8_t rk[176], prev[16], c[16], rcon = 1; size_t at; int i;
    tables();
    memcpy(rk, key, 16);
    for (i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, rk + i - 4, 4);
        if (i % 16 == 0) {
            uint8_t u = t[0];
            t[0] = sbox[t[1]] ^ rcon; t[1] = sbox[t[2]]; t[2] = sbox[t[3]]; t[3] = sbox[u];
            rcon = xt(rcon);
        }
        rk[i] = rk[i - 16] ^ t[0]; rk[i + 1] = rk[i - 15] ^ t[1]; rk[i + 2] = rk[i - 14] ^ t[2]; rk[i + 3] = rk[i - 13] ^ t[3];
    }
    /* the chain starts again, from the same vector, every two blocks */
    for (at = 0; at + 16 <= n; at += 16) {
        memcpy(c, p + at, 16);
        decrypt_block(rk, p + at);
        for (i = 0; i < 16; i++) p[at + i] ^= (at % 32) ? prev[i] : iv[i];
        memcpy(prev, c, 16);
    }
}

/* The key of the first 32 octets of every file: what the stock upgrader
 * makes of this text when the unit has no key of its own (the same text and
 * the same odd conversion as in mkgsfw.py, which says more about it). It
 * protects nothing; the format has no signature. */
void nv_stock_header_key(uint8_t key[16])
{
    static const char t[] = "37d6ae8bc920374649426438bde35493";
    int i;
#define DIGIT(c) ((unsigned)((c) >= '0' && (c) <= '9' ? (c) - 0x30 : (c) - 0x37))
    for (i = 0; i < 32; i += 4) {
        unsigned hi = DIGIT(t[i + 1]) * 16 + DIGIT(t[i]), lo = DIGIT(t[i + 3]) * 16 + DIGIT(t[i + 2]);
        unsigned w = (hi * 0x100 + lo) & 0xFFFF;
        key[i / 2] = (uint8_t)(w >> 8); key[i / 2 + 1] = (uint8_t)w;
    }
#undef DIGIT
}

/* ---- the stock firmware file ---- */
#define DIR_LEN 0x288u
#define SLOTS   7
static int has_nocase(const char *s, size_t n, const char *word)
{
    size_t k = strlen(word), i, j;
    for (i = 0; i + k <= n && s[i]; i++) {
        for (j = 0; j < k && (s[i + j] | 0x20) == word[j]; j++) ;
        if (j == k) return 1;
    }
    return 0;
}

/* one file of a container, "MODELkind.bin", deciphered in place: *fp its
 * 512-octet header with the payload of *usedp octets behind it. *fp 0 and no
 * reason: the container has no such file. */
static const char *open_part(uint8_t *p, size_t n, const char *kind, unsigned id, uint32_t room, uint8_t **fp, size_t *usedp)
{
    /* either model's file: the system is the same */
    static const char *const models[] = NV_FILE_NAMES;
    char want[16]; const char *model = 0;
    uint8_t key[16], *f = 0; size_t at = DIR_LEN, fsize = 0, used; int i; unsigned m;
    *fp = 0;
    if (n < DIR_LEN || nv_le32(p) != NV_GS_MAGIC) return "this is not a firmware file";
    /* generation 1, or 0 (the HT813's files, the same flash layout) */
    if (le16(p + 0x206) > 1) return "the firmware file is for another flash layout";
    if (!memchr(p + 4, 0, 64)) return "this is not a firmware file";
    for (m = 0; m < sizeof models / sizeof *models && !model; m++)
        if (has_nocase((const char *)p + 4, 64, models[m])) model = models[m];
    if (!model) return "the firmware file is for another model";
    snprintf(want, sizeof want, "%s%s.bin", model, kind);
    for (i = 0; i < SLOTS; i++) {
        const char *name = (const char *)p + 4 + 64 * i; uint32_t size = nv_le32(p + 0x1C4 + 4 * i);
        if (!memchr(name, 0, 64)) return "this is not a firmware file";
        if (name[0] && !has_nocase(name, 64, model)) return "the firmware file is for another model";
        if (size > n - at) return "the firmware file is cut short";
        if (size && !strcmp(name, want)) { f = p + at; fsize = size; }
        at += size;
    }
    if (!f) return 0;
    if (fsize < LD_GS_HDR + 32 || (fsize - LD_GS_HDR) % 16) return "the firmware file is damaged";
    nv_stock_header_key(key);
    nv_aes128_decrypt_units(key, f, 32);
    if (nv_le32(f) != NV_GS_MAGIC) return "the firmware file is damaged, or enciphered for another unit";
    used = nv_le32(f + 12);
    if (used != fsize - LD_GS_HDR || used > room - LD_GS_HDR) return "the firmware file is damaged";
    if (le16(f + 0x10) != id) return "the firmware file is damaged";
    if (f[0x34] && strcmp((const char *)f + 0x34, "dvf9918") && strcmp((const char *)f + 0x34, "any"))
        return "the firmware file is for another processor";
    if (!memchr(f + 0x34, 0, 16)) return "the firmware file is damaged";
    if (le16(f + 0x54) > 1) return "the firmware file is for another flash layout";
    for (i = 0; i < 16; i += 2) { key[i] = f[16 + i + 1]; key[i + 1] = f[16 + i]; }
    nv_aes128_decrypt_units(key, f + LD_GS_HDR, used);
    if ((uint16_t)(nv_gs_sum(f + LD_GS_HDR, used) + le16(f + 0x12)) != 0) return "the firmware file is damaged (its checksum is wrong)";
    *fp = f; *usedp = used;
    return 0;
}

const char *nv_container_open(uint8_t *p, size_t n, const uint8_t **hdr, const uint8_t **img, size_t *len)
{
    uint8_t *f; size_t used; const char *why;
    if ((why = open_part(p, n, "base", 0x0D, LD_BASE_SIZE, &f, &used)) != 0) return why;
    if (!f) return "the firmware file holds no v90d system";
    if (nv_be32(f + LD_GS_HDR) != NV_UI_MAGIC) return "the firmware file is not a v90d release (a stock firmware goes on the stock firmware's own page)";
    if ((why = nv_uimage_check(f + LD_GS_HDR, used, len)) != 0) return why;
    *hdr = f; *img = f + LD_GS_HDR;
    return 0;
}

const char *nv_container_pack(uint8_t *p, size_t n, nv_pack *pk)
{
    uint8_t *f; size_t used; const char *why;
    memset(pk, 0, sizeof *pk);
    if ((why = open_part(p, n, "prog", 0x0E, NV_PROG_SIZE, &f, &used)) != 0) return why;
    return f ? nv_pack_check(f + LD_GS_HDR, used, pk) : 0;
}

/* ---- U-Boot's environment: CRC-32 (little endian), NAME=VALUE strings ---- */
#define ENV_DATA (NV_ENV_SIZE - 4)
int nv_env_ok(const uint8_t *env) { return nv_le32(env) == nv_crc32(env + 4, ENV_DATA) && env[NV_ENV_SIZE - 1] == 0; }
const char *nv_env_next(const char *p) { return p + strlen(p) + 1; }
const char *nv_env_find(const uint8_t *env, const char *name)
{
    const char *p; size_t k = strlen(name);
    for (p = (const char *)env + 4; *p; p = nv_env_next(p)) if (!strncmp(p, name, k) && p[k] == '=') return p + k + 1;
    return 0;
}
static size_t env_used(const uint8_t *env)
{
    const char *p = (const char *)env + 4;
    while (*p) p = nv_env_next(p);
    return (size_t)(p - (const char *)env - 4);
}
void nv_env_remove(uint8_t *env, const char *name)
{
    const char *v = nv_env_find(env, name); char *s, *e;
    if (!v) return;
    s = (char *)v - strlen(name) - 1; e = (char *)nv_env_next(s);
    memmove(s, e, (size_t)((char *)env + NV_ENV_SIZE - e));
}
int nv_env_add(uint8_t *env, const char *name, const char *value)
{
    size_t used = env_used(env), need = strlen(name) + 1 + strlen(value) + 1;
    if (!*name || strchr(name, '=') || used + need + 1 > ENV_DATA) return -1;
    sprintf((char *)env + 4 + used, "%s=%s", name, value);
    env[4 + used + need] = 0;
    return 0;
}
void nv_env_seal(uint8_t *env)
{
    size_t used = env_used(env);
    memset(env + 4 + used, 0, ENV_DATA - used);
    nv_put_le32(env, nv_crc32(env + 4, ENV_DATA));
}
