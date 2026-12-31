/* The second core's program: the line halves of up to two calls
 * (../dce/dce_line.h), fed with blocks of samples from the exchange area.
 *
 * It lies in the daemon's own file (image.lds) and works on the daemon's
 * own memory: a call's dce_line_t is handed over between two blocks
 * (XC_TAKE, XC_GIVE), at the same address on both cores. In between the
 * daemon must not touch it. The most used pages of it and of the constant
 * tables are moved to the core's data memory by the page table.
 *
 * No static variables: they would lie in the daemon's memory. */
#include <string.h>
#include "dce.h"
#include "xchg.h"
#include "core.h"
#include "linsample.h"

#ifndef CORE_HOST
#define HEAD ((volatile struct xchg_head *)XCHG_BASE)
#define REPORT ((volatile uint32_t *)(XCHG_BASE + XCHG_REPORT))
#define V ((struct core_vars *)CORE_VARS)
#define CORE_POINTER(a) ((void *)(a))
#define TIMER (*(volatile const uint32_t *)0x05800024)      /* the main core's, counts down, HEAD->steps_ms a millisecond */
#define L2_ENTRY(va) ((volatile uint32_t *)(*(volatile uint32_t *)(XCHG_BASE + XCHG_L1 + ((va) >> 20 << 2)) & ~0x3FFu) + ((va) >> 12 & 255))
void core_clean(void);      /* start.S: data cache written back and emptied */
void core_forget(void);     /* start.S: translation buffer emptied */
#endif

#define STACK_MARK 0x5AFE57AC

typedef char now_fits[sizeof(dce_now_t) <= 4 * XB_NOW ? 1 : -1];
typedef char stack_fits[CORE_VARS + sizeof(struct core_vars) + 6144 <= CORE_STACK ? 1 : -1];
typedef char report_fits[sizeof(dce_report_t) <= CORE_REPORT_MAX ? 1 : -1];

/* ------------------------------------------------------------ the streams */
static uint32_t up_room(struct core_line *c) { return X_UP - (c->up_w - c->up_r); }

static void up_word(struct core_line *c, uint32_t v)
{
    c->x->up[c->up_w % X_UP / 4] = v;
    c->up_w += 4;
}

static void up_put(struct core_line *c, unsigned kind, uint32_t time, const uint8_t *b, size_t n)
{
    size_t i;
    up_word(c, kind | (uint32_t)n << 16);
    up_word(c, time);
    for (i = 0; i < n; i += 4) {
        uint32_t v = 0;
        memcpy(&v, b + i, n - i < 4 ? n - i : 4);
        up_word(c, v);
    }
}

static uint32_t down_word(struct core_line *c)
{
    uint32_t v = c->x->down[c->down_r % X_DOWN / 4];
    c->down_r += 4;
    return v;
}

/* whether octets for the line wait whose time has come */
static int down_ready(struct core_line *c)
{
    while (!c->left) {
        if (c->down_r == c->down_w) return 0;
        c->left = down_word(c) >> 16;
        c->time = down_word(c);
        c->have = 0;
    }
    return (int32_t)(c->line->now.call_ms - c->time) >= 0;
}

/* ------------------------------------------------- owner of the line half */
/* a message besides octets always finds room: octets leave this much */
#define UP_RESERVE (8 * XM_HEAD)

static void ticks_out(struct core_line *c)
{
    if (!c->ticks || up_room(c) < UP_RESERVE) return;
    up_put(c, XM_TICKS, c->ticks, NULL, 0);
    c->ticks = 0;
}

static void own_tick(void *ctx) { ((struct core_line *)ctx)->ticks++; }

static void own_link(void *ctx, dce_link_t what)
{
    struct core_line *c = ctx;
    ticks_out(c);
    if (up_room(c) < XM_HEAD) { c->lost++; return; }
    up_put(c, XM_LINK, (uint32_t)what, NULL, 0);
}

static size_t own_room(void *ctx)
{
    uint32_t n = up_room(ctx);
    return n > UP_RESERVE + XM_HEAD ? n - UP_RESERVE - XM_HEAD : 0;
}

static void own_octets(void *ctx, const uint8_t *b, size_t n) { up_put(ctx, XM_OCTETS, 0, b, n); }

static int own_pending(void *ctx) { return down_ready(ctx); }

static size_t own_fill(void *ctx, uint8_t *b, size_t max)
{
    struct core_line *c = ctx;
    size_t n = 0;
    while (n < max && down_ready(c)) {
        while (n < max && c->left) {
            if (!c->have) { c->word = down_word(c); c->have = 4; }
            b[n++] = (uint8_t)c->word;
            c->word >>= 8; c->have--; c->left--;
        }
    }
    return n;
}

static void own_turn(void *ctx) { (void)ctx; }

static dce_close_t own_after(void *ctx, int lost, dce_end_t *why)
{
    struct core_line *c = ctx;
    if (lost || !c->close) return DCE_GO_ON;
    *why = (dce_end_t)(c->close >> 16);
    return (dce_close_t)(c->close & 0xFFFF);
}

static const dce_owner_t OWNER = {
    own_tick, own_link, own_room, own_octets, own_pending, own_fill, own_turn, own_after
};

/* ------------------------------------------------------------- the blocks */
/* one block, samples in groups of up to 8 where the modem allows it */
static void block(struct core_line *c, const int16_t *rx, uint8_t *tx)
{
    int i = 0, n;
    while (i < XB_BLOCK) {
        n = dce_line_run_len(c->line);
        if (n > XB_BLOCK - i) n = XB_BLOCK - i;
        if (n > 0) { (void)dce_line_run_lin(c->line, rx + i, tx + i, n); i += n; }
        else { (void)dce_line_tick_lin(c->line, rx[i], tx + i); i++; }
    }
}

static void answer(struct core_line *c)
{
    union { uint32_t w[XB_BLOCK / 2]; int16_t s[XB_BLOCK]; } rx;
    union { uint32_t w[XB_BLOCK / 4]; uint8_t c[XB_BLOCK]; } tx;
    union { uint32_t w[XB_NOW]; dce_now_t n; } now;
    volatile struct xchg_line *x = c->x;
    volatile struct xchg_answer *a = &x->answer[c->n % XB_SLOTS];
    uint32_t t = TIMER;
    int i;
    c->up_r = x->up_r;
    c->close = x->close;        /* before down_w: the octets before it are then seen too */
    c->down_w = x->down_w;
    if (!c->ip_said && x->ip_ms) { c->ip_said = 1; dce_line_ip_up(c->line, x->ip_ms); }
    if (!c->hung_up && x->hangup) { c->hung_up = 1; dce_line_hangup(c->line); }
    for (i = 0; i < XB_BLOCK / 2; i++) rx.w[i] = x->rx[c->n % XB_SLOTS][i];
    if (c->codec) for (i = 0; i < XB_BLOCK; i++) rx.s[i] = line_lin_sample(rx.s[i]);
    block(c, rx.s, tx.c);
    ticks_out(c);
    memset(&now, 0, sizeof now);
    now.n = c->line->now;
    now.n.rec_phase = dce_line_rec_phase(c->line);
    for (i = 0; i < XB_BLOCK / 4; i++) a->tx[i] = tx.w[i];
    for (i = 0; i < XB_NOW; i++) a->now[i] = now.w[i];
    x->down_r = c->down_r;
    x->up_w = c->up_w;
    x->tx_w = ++c->n;
    t -= TIMER;
    x->work = c->work += t;
    if (t > c->longest) x->longest = c->longest = t;
}

/* ------------------------------------------- pages in the data memory */
#ifndef CORE_HOST
/* k: the line, or XCHG_LINES for what both use. Pages without a free place
 * stay in main memory: that costs time only. */
static void pages_in(int k, unsigned n)
{
    uint32_t took[CORE_SLOTS];
    unsigned i, j, m = 0;
    for (i = 0; i < n; i++) {
        uint32_t va = HEAD->page[i];
        for (j = 0; j < CORE_SLOTS && V->slot[j].va; j++) ;
        if (j == CORE_SLOTS) break;
        memcpy((void *)(CORE_DATA + j * 4096), (const void *)va, 4096);
        V->slot[j].va = va; V->slot[j].line = k; V->slot[j].entry = *L2_ENTRY(va);
        took[m++] = j;
    }
    core_clean();
    for (i = 0; i < m; i++)     /* read and write, no cache */
        *L2_ENTRY(V->slot[took[i]].va) = (CORE_DATA + took[i] * 4096) | 0xFF2;
    core_forget();
}

static void pages_out(int k)
{
    unsigned j;
    for (j = 0; j < CORE_SLOTS; j++)
        if (V->slot[j].va && V->slot[j].line == k) *L2_ENTRY(V->slot[j].va) = V->slot[j].entry;
    core_forget();
    for (j = 0; j < CORE_SLOTS; j++)
        if (V->slot[j].va && V->slot[j].line == k) {
            memcpy((void *)V->slot[j].va, (const void *)(CORE_DATA + j * 4096), 4096);
            V->slot[j].va = 0;
        }
    core_clean();
}
#endif

/* ----------------------------------------------------------- the commands */
uint32_t core_report(void *line, void *buf, uint32_t n)
{
    if (n < sizeof(dce_report_t)) return 1;
    dce_line_report(line, buf);
    return 0;
}

typedef uint32_t (*report_fn)(void *obj, void *buf, uint32_t n);

static uint32_t command(uint32_t cmd, uint32_t k)
{
    struct core_line *c = &V->line[k % XCHG_LINES];
    switch (cmd) {
    case XC_TAKE:
        if (k == XCHG_LINES) { pages_in(XCHG_LINES, HEAD->arg[1]); return 0; }
        pages_in((int)k, HEAD->arg[1]);
        memset(c, 0, sizeof *c);
        c->x = CORE_POINTER(HEAD->arg[2]);
        c->codec = (int)HEAD->arg[3];
        c->line = CORE_POINTER(HEAD->arg[0]);
        c->owner = c->line->owner; c->ctx = c->line->ctx;
        c->line->owner = &OWNER; c->line->ctx = c;
        return 0;
    case XC_GIVE:
        if (!c->line) return 1;
        c->up_r = c->x->up_r;
        ticks_out(c);
        c->x->up_w = c->up_w;
        c->line->owner = c->owner; c->line->ctx = c->ctx;
        c->line = NULL;
        pages_out((int)k);
        return c->lost;
    case XC_CALL: {
        /* a function of the program on its own object, between two blocks:
         * what it writes to its second argument is the report */
        uint32_t n = HEAD->arg[2], r, i;
        if (n > sizeof V->report) return 0;
        memset(V->report, 0, sizeof V->report);
        r = ((report_fn)CORE_POINTER(HEAD->arg[0]))(CORE_POINTER(HEAD->arg[1]), V->report, n);
        for (i = 0; i < (n + 3) / 4; i++) REPORT[i] = V->report[i];
        return r;
    }
    }
    return 0;
}

#ifndef CORE_HOST
#define STACK_LOW ((volatile uint32_t *)(CORE_VARS + sizeof(struct core_vars)))
#define STACK_WORDS ((CORE_STACK - CORE_VARS - sizeof(struct core_vars)) / 4)
static void stack_look(void)
{
    uint32_t i;
    for (i = 0; i < STACK_WORDS && STACK_LOW[i] == STACK_MARK; i++) ;
    HEAD->stack_left = 4 * i;
}
#else
static void stack_look(void) { }
#endif

/* one round: every line one block, then a command. 1: there was something to do */
int core_round(void)
{
    int k, did = 0;
    uint32_t t = TIMER;
    for (k = 0; k < XCHG_LINES; k++) {
        struct core_line *c = &V->line[k];
        if (c->line && c->x->rx_w != c->n) { answer(c); did = 1; }
    }
    if (V->done != HEAD->asked) {
        uint32_t cmd = HEAD->cmd;
        if (cmd == XC_STOP) return -1;
        HEAD->result = command(cmd, HEAD->line);
        HEAD->done = ++V->done;
        did = 1;
    }
    if (V->beat_at - t >= HEAD->steps_ms) {
        V->beat_at = t; HEAD->beat = ++V->beat;
        if (V->beat % 1024 == 0) stack_look();
    }
    return did;
}

#ifndef CORE_HOST
void core_main(void)
{
    uint32_t i;
    int r;
    memset(V, 0, sizeof *V);
    for (i = 0; i < STACK_WORDS - 64; i++) STACK_LOW[i] = STACK_MARK;
    V->beat_at = TIMER;
    while ((r = core_round()) >= 0) {
        /* nothing to do: some 200 us without the bus, then look again */
        if (!r) for (i = 0; i < 20000; i++) __asm__ volatile("");
    }
    stack_look();
}
#endif
