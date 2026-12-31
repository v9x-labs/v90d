/* See core2.h. */
#include "core2.h"
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif

#define HEAD(c) ((volatile struct xchg_head *)(c)->ram)
#define RAM(c, at) ((c)->ram[(at) / 4])

/* page table entries: sections and pages the core reads and writes without
 * its cache, pages with it (read only where no permission bit is set) */
#define SECTION		0xC12
#define PAGE_CACHED	0xFFE
#define PAGE_CONST	0x00E
#define TABLE		0x011
#define TIMERS		0x05800000	/* the main core's free timer lies here */

void c2_stop(struct c2 *c)
{
	(void)c;
	/* the resets take effect with the clocks running: both clocks off
	 * while the resets are set, on for a while, off again */
	c2_gate(C2_CORE, 0);
	c2_gate(C2_TRACE, 0);
	c2_reset(C2_CORE, 1);
	c2_reset(C2_TRACE, 1);
	c2_gate(C2_BUS, 1);
	c2_gate(C2_TRACE, 1);
	c2_gate(C2_CORE, 1);
	c2_wait(1000);
	c2_gate(C2_CORE, 0);
	c2_gate(C2_TRACE, 0);
	c2_gate(C2_BUS, 0);
	c2_reset(C2_BUS, 1);
	c2_gate(C2_BUS, 1);
	c2_wait(2000);
	c2_gate(C2_BUS, 0);
}

void c2_open(struct c2 *c)
{
	uint32_t i;

	c2_stop(c);
	c2_reset(C2_BUS, 0);
	c2_gate(C2_BUS, 1);
	c2_reset(C2_TRACE, 0);
	c2_wait(1000);
	c2_gate(C2_CORE, 1);
	c2_wait(1000);
	for (i = 0; i < XCHG_SIZE; i += 4)
		RAM(c, i) = 0;
	RAM(c, XCHG_L1) = SECTION;					/* the vectors */
	RAM(c, XCHG_L1 + (CORE_DATA >> 20 << 2)) = CORE_DATA | SECTION;
	RAM(c, XCHG_L1 + (CORE_HOT >> 20 << 2)) = SECTION;		/* the instruction memory again */
	RAM(c, XCHG_L1 + (TIMERS >> 20 << 2)) = TIMERS | SECTION;
	RAM(c, XCHG_L1 + (XCHG_BASE >> 20 << 2)) = XCHG_BASE | SECTION;
	c->asked = 0;
	c->tables = 0;
	memset(c->line, 0, sizeof(c->line));
	for (i = 0; i < XCHG_LINES; i++)
		c2_ring(c, (int)i, (volatile struct xchg_line *)(c->ram + XCHG_LINE(i) / 4), XCHG_BASE + XCHG_LINE(i));
}

void c2_ring(struct c2 *c, int k, volatile struct xchg_line *x, uint32_t at)
{
	c->line[k].x = x;
	c->line[k].x_at = at;
}

int c2_load(struct c2 *c, uint32_t at, const uint32_t *w, unsigned int n)
{
	unsigned int i;

	if (at + 4 * n > CORE_HOT_MAX)
		return -1;
	for (i = 0; i < n; i++)
		c->itcm[at / 4 + i] = w[i];
	for (i = 0; i < n; i++)
		if (c->itcm[at / 4 + i] != w[i])
			return -1;
	return 0;
}

static int map(struct c2 *c, uint32_t va, uint32_t entry)
{
	uint32_t mb = va >> 20, tab;
	unsigned int i;

	for (i = 0; i < c->tables && c->mb[i] != mb; i++)
		;
	tab = XCHG_L2 + 1024 * i;
	if (i == c->tables) {
		if (i == XCHG_L2_MAX || RAM(c, XCHG_L1 + (mb << 2)))
			return -1;
		c->mb[c->tables++] = mb;
		RAM(c, XCHG_L1 + (mb << 2)) = (XCHG_BASE + tab) | TABLE;
	}
	RAM(c, tab + (va >> 12 & 255) * 4) = entry;
	return 0;
}

int c2_map(struct c2 *c, uint32_t va, uint32_t phys, int writable)
{
	return map(c, va, (phys & ~4095u) | (writable ? PAGE_CACHED : PAGE_CONST));
}

void c2_run(struct c2 *c)
{
	HEAD(c)->stack = CORE_STACK;
	HEAD(c)->ttb = XCHG_BASE + XCHG_L1;
	HEAD(c)->steps_ms = c->steps_ms;
	(void)HEAD(c)->ttb;
	c->beat = HEAD(c)->beat;
	c->still = 0;
	c2_gate(C2_CORE, 0);
	c2_reset(C2_CORE, 0);
	c2_gate(C2_CORE, 1);
}

uint32_t c2_mark(const struct c2 *c) { return HEAD(c)->mark; }

void c2_beat(struct c2 *c)
{
	uint32_t beat = HEAD(c)->beat;

	c->still = beat == c->beat ? c->still + 1 : 0;
	c->beat = beat;
}

int c2_stopped(const struct c2 *c) { return c2_mark(c) != MARK_RUNNING || *(volatile const uint32_t *)&c->still >= C2_STILL; }

static void ask(struct c2 *c, uint32_t cmd, uint32_t line, const uint32_t arg[4], const uint32_t *page, unsigned int pages)
{
	volatile struct xchg_head *h = HEAD(c);
	unsigned int i;

	for (i = 0; i < 4; i++)
		h->arg[i] = arg[i];
	if (cmd == XC_TAKE) {
		if (pages > X_PAGES)
			pages = X_PAGES;
		for (i = 0; i < pages; i++)
			h->page[i] = page[i];
		h->arg[1] = pages;
		if (line < XCHG_LINES) {
			struct c2_line *l = &c->line[line];
			volatile uint32_t *w = (volatile uint32_t *)l->x;

			for (i = 0; i < 16; i++)	/* all counters */
				w[i] = 0;
			l->rx_w = l->tx_r = l->stuck = l->since = l->up_r = l->down_w = 0;
			l->copy_r = l->copy_lost = 0;
			l->dead = 0;
			h->arg[2] = l->x_at;
		}
	}
	h->line = line;
	h->cmd = cmd;
	h->asked = ++c->asked;
}

int c2_done(const struct c2 *c, uint32_t *result)
{
	if (HEAD(c)->done != c->asked)
		return 0;
	*result = HEAD(c)->result;
	return 1;
}

static int wait_done(struct c2 *c, uint32_t since, uint32_t limit_ms, uint32_t *result)
{
	while (!c2_done(c, result)) {
		if (c2_ms() - since > limit_ms || c2_stopped(c))
			return -1;
		c2_wait(500);
	}
	return 0;
}

int c2_command(struct c2 *c, uint32_t cmd, uint32_t line, const uint32_t arg[4], const uint32_t *page, unsigned int pages,
	       uint32_t limit_ms, uint32_t *result)
{
	uint32_t since = c2_ms();

	if (cmd == XC_CALL) {
		if (!c2_done(c, result))
			return -1;
		ask(c, cmd, line, arg, page, pages);
		*result = 0;
		return 0;
	}
	if (wait_done(c, since, limit_ms, result))
		return -1;
	ask(c, cmd, line, arg, page, pages);
	return wait_done(c, since, limit_ms, result);
}

void c2_attach(struct c2 *c, int k, pump_t *pump)
{
	c->line[k].stop = 0;
	c->line[k].pump = pump;
}

void c2_detach(struct c2 *c, int k) { c->line[k].stop = 1; }

void c2_drop(struct c2 *c, int k)
{
	struct c2_line *l = &c->line[k];
	uint8_t quiet[XB_BLOCK];

	if (!l->pump)
		return;
	memset(quiet, l->pump->idle, sizeof(quiet));
	for (; l->tx_r != l->rx_w; l->tx_r++) {
		(void)pump_write(l->pump, quiet);
		if (l->copy)
			memcpy(l->copy + l->tx_r % C2_COPIES * C2_RECORD + 2 * XB_BLOCK, quiet, XB_BLOCK);
	}
	l->pump = NULL;
}

int c2_record_ready(const struct c2 *c, int k) { return c->line[k].copy && c->line[k].copy_r != c->line[k].tx_r; }

int c2_record(struct c2 *c, int k, uint8_t rec[C2_RECORD])
{
	struct c2_line *l = &c->line[k];

	if (!c2_record_ready(c, k))
		return 0;
	memcpy(rec, l->copy + l->copy_r % C2_COPIES * C2_RECORD, C2_RECORD);
	l->copy_r++;
	return 1;
}

uint32_t c2_now(const struct c2 *c, int k, uint32_t now[XB_NOW])
{
	volatile const struct xchg_line *x = c->line[k].x;
	uint32_t n = x->tx_w, i;

	for (i = 0; n && i < XB_NOW; i++)
		now[i] = x->answer[(n - 1) % XB_SLOTS].now[i];
	return n;
}

uint32_t c2_down_used(const struct c2 *c, int k) { return c->line[k].down_w - c->line[k].x->down_r; }

void c2_tick(struct c2 *c, int k)
{
	struct c2_line *l = &c->line[k];
	volatile struct xchg_line *x = l->x;
	union { int16_t s[XB_BLOCK]; uint32_t w[XB_BLOCK / 2]; } rx;
	union { uint8_t c[XB_BLOCK]; uint32_t w[XB_BLOCK / 4]; } tx;
	int i;

	if (!l->pump)
		return;
	if (l->tx_r != l->rx_w && (int32_t)(x->tx_w - l->tx_r) > 0) {
		volatile const struct xchg_answer *a = &x->answer[l->tx_r % XB_SLOTS];

		for (i = 0; i < XB_BLOCK / 4; i++)
			tx.w[i] = a->tx[i];
		(void)pump_write(l->pump, tx.c);
		if (l->copy)
			memcpy(l->copy + l->tx_r % C2_COPIES * C2_RECORD + 2 * XB_BLOCK, tx.c, XB_BLOCK);
		l->tx_r++;
		l->since = 0;
	}
	if (l->stop) {
		if (l->tx_r == l->rx_w)
			l->pump = NULL;
		return;
	}
	if (!pump_ready(l->pump))
		return;
	if (l->rx_w - x->tx_w >= XB_SLOTS || l->rx_w - l->tx_r == XB_SLOTS) {
		l->stuck++;
		if (++l->since >= C2_DEAD) {
			l->dead = 1;
			c2_drop(c, k);
		}
		return;
	}
	(void)pump_read(l->pump, rx.s);
	if (l->copy) {
		if (l->rx_w - l->copy_r == C2_COPIES) {
			l->copy_r++;
			l->copy_lost++;
		}
		memcpy(l->copy + l->rx_w % C2_COPIES * C2_RECORD, rx.s, 2 * XB_BLOCK);
	}
	for (i = 0; i < XB_BLOCK / 2; i++)
		x->rx[l->rx_w % XB_SLOTS][i] = rx.w[i];
	x->rx_w = ++l->rx_w;
}

unsigned int c2_up(struct c2 *c, int k, uint32_t *w, unsigned int max)
{
	struct c2_line *l = &c->line[k];
	uint32_t have = l->x->up_w - l->up_r;
	unsigned int n = 0;

	while (n < have) {
		uint32_t head = l->x->up[l->up_r % X_UP / 4], size = xm_size(head >> 16), i;

		if (size > have - n || size > max - n)
			break;
		for (i = 0; i < size; i += 4)
			w[(n + i) / 4] = l->x->up[(l->up_r + i) % X_UP / 4];
		l->up_r += size;
		n += size;
	}
	if (n)
		l->x->up_r = l->up_r;
	return n;
}

int c2_down(struct c2 *c, int k, uint32_t time, const uint8_t *b, unsigned int n)
{
	struct c2_line *l = &c->line[k];
	uint32_t w, i;

	if (xm_size(n) > X_DOWN - (l->down_w - l->x->down_r))
		return -1;
	l->x->down[l->down_w % X_DOWN / 4] = XM_OCTETS | n << 16;
	l->x->down[(l->down_w + 4) % X_DOWN / 4] = time;
	for (i = 0; i < n; i += 4) {
		w = 0;
		memcpy(&w, b + i, n - i < 4 ? n - i : 4);
		l->x->down[(l->down_w + XM_HEAD + i) % X_DOWN / 4] = w;
	}
	l->down_w += xm_size(n);
	l->x->down_w = l->down_w;
	return 0;
}
