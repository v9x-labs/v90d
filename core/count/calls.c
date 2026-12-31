/* calls MODE ROLE EVENT: one call between two line halves (../../dce/dce_line.c) in blocks of 10 ms, for count.py.
 * The library is built with -finstrument-functions. For the near end the program counts in how many blocks each
 * function runs, apart for the start of the call, for data and for what follows EVENT.
 * MODE as in modes[], + options: b V.42bis and no V.44, n no error control, a A-law, c the line gives codewords,
 * w the near end offers the other modes too, l no more than 14400 bit/s.
 * ROLE: a the near end answers, o it places the call. EVENT as in events[]. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dce_line.h"

#define NI __attribute__((no_instrument_function))
#define BLOCK 80
enum { W_START, W_DATA, W_EVENT, WINDOWS };
extern char __executable_start[], etext[];
static uint32_t (*seen)[WINDOWS], *last, blocks[WINDOWS], block_no = 1;
static int counting, window;
NI void __cyg_profile_func_enter(void *fn, void *from)
{
    size_t i = (size_t)((char *)fn - __executable_start);
    (void)from;
    if (!counting || last[i] == block_no) return;
    last[i] = block_no; seen[i][window]++;
}
NI void __cyg_profile_func_exit(void *fn, void *from) { (void)fn; (void)from; }

static const struct { const char *name; unsigned mods; } modes[] = {
    { "v34", V90M_MOD_V34 }, { "v90", V90M_MOD_V90 | V90M_MOD_V34 },
    { "v92", V90M_MOD_V92 | V90M_MOD_V90 | V90M_MOD_V34 },
    { "v32bis", V90M_MOD_V32BIS }, { "v32terbo", V90M_MOD_V32BIS | V90M_MOD_V32TERBO },
    { "v22bis", V90M_MOD_V22 }, { "bell212a", V90M_MOD_V22 | V90M_MOD_BELL212A },
    { "v21", V90M_MOD_V21 }, { "bell103", V90M_MOD_BELL103 }, { "v23", V90M_MOD_V23 },
    { "vfc", V90M_MOD_VFC }, { "hst", V90M_MOD_HST | V90M_MOD_V22 },
    { "x2", V90M_MOD_X2 | V90M_MOD_V34 }, { "k56flex", V90M_MOD_K56 | V90M_MOD_V34 },
};
static const char *const events[] = { "none", "retrain", "far-retrain", "renegotiate", "far-renegotiate", "lost-sample", "extra-sample", "lost-block",
                                      "noise", "hangup", "far-hangup" };
enum { E_NONE, E_RETRAIN, E_FAR_RETRAIN, E_RENEG, E_FAR_RENEG, E_LOST, E_EXTRA, E_GAP, E_NOISE, E_HANGUP, E_FAR_HANGUP, EVENTS };

/* the owner of a line half: text without end each way, half of it hard to compress */
typedef struct { dce_line_t *line; unsigned n; int close; } end_t;
static uint32_t rnd = 1;
static uint32_t noise(void) { rnd = rnd * 1664525u + 1013904223u; return rnd >> 16; }
static void own_tick(void *c) { (void)c; }
static void own_link(void *c, dce_link_t w) { (void)c; (void)w; }
static size_t own_room(void *c) { (void)c; return 2048; }
static void own_octets(void *c, const uint8_t *b, size_t n) { (void)c; (void)b; (void)n; }
static int own_pending(void *c) { (void)c; return 1; }
static size_t own_fill(void *c, uint8_t *b, size_t max)
{
    static const char text[] = "The quick brown fox jumps over the lazy dog. 0123456789\r\n";
    end_t *e = c; size_t i;
    for (i = 0; i < max; i++, e->n++) b[i] = (e->n / 600) & 1 ? (uint8_t)noise() : (uint8_t)text[e->n % (sizeof text - 1)];
    return max;
}
static void own_turn(void *c) { (void)c; }
static dce_close_t own_after(void *c, int lost, dce_end_t *why) { end_t *e = c; *why = DCE_END_LOCAL; return !lost && e->close ? DCE_CLOSE_RELEASE : DCE_GO_ON; }
static const dce_owner_t OWNER = { own_tick, own_link, own_room, own_octets, own_pending, own_fill, own_turn, own_after };

static dce_line_t near_, far_;
static end_t en, ef;

static void init(dce_line_t *d, end_t *e, int m, int originate, int near, const char *opt)
{
    dce_line_cfg_t c;
    memset(&c, 0, sizeof c);
    c.tx_level = 3000; c.modulations = modes[m].mods; c.originate = originate; c.alaw = strchr(opt, 'a') != NULL;
    if (near && strchr(opt, 'w')) c.modulations |= V90M_MOD_V34 | V90M_MOD_V90 | V90M_MOD_V32BIS | V90M_MOD_V32TERBO | V90M_MOD_V22 | V90M_MOD_V21
        | V90M_MOD_BELL103 | V90M_MOD_BELL212A | (originate ? 0 : V90M_MOD_V92 | V90M_MOD_VFC | V90M_MOD_X2 | V90M_MOD_K56);
    if (strchr(opt, 'l')) c.max_down = c.max_up = 14400;
    v90m_ec_cfg_default(&c.v42, originate);
    if (modes[m].mods & V90M_MOD_HST) { c.v42.mnp.enable = 1; if (!originate) c.options = V90M_OPT_HST_XID; }
    if (strchr(opt, 'b')) c.v42.lapm.v44_tx = c.v42.lapm.v44_rx = 0;
    c.plain = strchr(opt, 'n') != NULL;
    c.rx_linear = near && !strchr(opt, 'c');
    e->line = d;
    dce_line_init_zeroed(d, &c, &OWNER, e);
    /* the near end is on a digital line, the far end behind an analogue one */
    if (d->modem && (c.modulations & V90M_MOD_V90) && originate == near) (void)v90m_set_v90_sides(d->modem, near ? V90M_V90_DIGITAL : V90M_V90_ANALOG);
}

/* a block of the near end, as the second core's program runs it */
static __attribute__((noinline)) void near_block(const int16_t *rx, uint8_t *tx)
{
    int i = 0, n;
    counting = 1;
    while (i < BLOCK) {
        n = dce_line_run_len(&near_);
        if (n > BLOCK - i) n = BLOCK - i;
        if (n > 0) { (void)dce_line_run_lin(&near_, rx + i, tx + i, n); i += n; }
        else { (void)dce_line_tick_lin(&near_, rx[i], tx + i); i++; }
    }
    counting = 0;
    block_no++; blocks[window]++;
}

int main(int argc, char **argv)
{
    static int16_t up[BLOCK]; int16_t down[BLOCK], heard[BLOCK]; uint8_t tx[BLOCK];
    const char *opt = "";
    int m, ev, i; long b, begun = -1, at = -1, moved = -1;
    size_t len = (size_t)(etext - __executable_start), k;
    char name[32];
    if (argc < 4) return 2;
    snprintf(name, sizeof name, "%s", argv[1]);
    if (strchr(name, '+')) { *strchr(name, '+') = 0; opt = strchr(argv[1], '+') + 1; }
    for (m = 0; m < (int)(sizeof modes / sizeof modes[0]) && strcmp(modes[m].name, name); m++) ;
    for (ev = 0; ev < EVENTS && strcmp(events[ev], argv[3]); ev++) ;
    if (m == (int)(sizeof modes / sizeof modes[0]) || ev == EVENTS) return 2;
    seen = calloc(len, sizeof *seen); last = calloc(len, sizeof *last);
    counting = 1;
    init(&near_, &en, m, argv[2][0] == 'o', 1, opt);
    counting = 0;
    init(&far_, &ef, m, argv[2][0] != 'o', 0, opt);
    memset(up, 0, sizeof up); memset(down, 0, sizeof down);
    for (b = 0; b < 9000; b++) {
        for (i = 0; i < BLOCK; i++) heard[i] = up[i];
        near_block(heard, tx);
        for (i = 0; i < BLOCK; i++) { int16_t x = down[i], y; (void)dce_line_tick(&far_, x, &y); up[i] = y; }
        for (i = 0; i < BLOCK; i++) down[i] = v90m_g711_decode(strchr(opt, 'a') != NULL, tx[i]);
        if (at >= 0 && b == at) {
            if (ev == E_RETRAIN) printf("asked %d\n", v90m_retrain(near_.modem));
            if (ev == E_FAR_RETRAIN) printf("asked %d\n", v90m_retrain(far_.modem));
            if (ev == E_RENEG) printf("asked %d\n", v90m_renegotiate(near_.modem));
            if (ev == E_FAR_RENEG) printf("asked %d\n", v90m_renegotiate(far_.modem));
            if (ev == E_LOST) { memmove(up, up + 1, (BLOCK - 1) * sizeof up[0]); up[BLOCK - 1] = 0; }
            if (ev == E_EXTRA) { memmove(up + 1, up, (BLOCK - 1) * sizeof up[0]); }
            if (ev == E_GAP) memset(up, 0, sizeof up);
            if (ev == E_HANGUP) en.close = 1;
            if (ev == E_FAR_HANGUP) ef.close = 1;
        }
        if (ev == E_NOISE && at >= 0 && b >= at && b < at + 3) for (i = 0; i < BLOCK; i++) up[i] = (int16_t)(up[i] + (int)(noise() % 4000) - 2000);
        if (begun < 0 && near_.now.state == DCE_ONLINE && near_.now.moving
            && (!(modes[m].mods & V90M_MOD_HST) || near_.now.modulation == V90M_CONN_HST)) begun = b;
        if (begun >= 0 && window == W_START && b > begun + 100) { window = W_DATA; at = b + 500; }
        if (window == W_DATA && ev && b == at) window = W_EVENT;
        if (at >= 0 && b > at) { if (near_.now.moving) { if (moved < 0) moved = b; } else moved = -1; }
        if (at >= 0 && b > at + 1500) break;
        if (at >= 0 && !ev && b > at) break;
        if (near_.now.state == DCE_ENDED) break;
    }
    if (begun < 0) printf("no data mode\n");
    printf("call %s %s %s: %s %d/%d, data after %ld ms, over after %ld ms, state %d; blocks %u %u %u\n", argv[1], argv[2], argv[3], v90m_conn_name(near_.now.modulation),
           near_.now.bitrate, near_.now.rx_bitrate, begun * 10, b * 10, (int)near_.now.state, blocks[0], blocks[1], blocks[2]);
    for (k = 0; k < len; k++) if (seen[k][0] | seen[k][1] | seen[k][2]) printf("%lx %u %u %u\n", (unsigned long)(uintptr_t)(__executable_start + k), seen[k][0], seen[k][1], seen[k][2]);
    return begun < 0;
}
