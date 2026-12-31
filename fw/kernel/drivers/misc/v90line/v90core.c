// SPDX-License-Identifier: GPL-2.0
/*
 * The second processor core of the DVF99 as /dev/v90core, for the modems
 * of the dial-up daemon (uapi/linux/v90core.h). What the core is and how it
 * is started is in fw/drv/core2.c, which is tested on the host; this file
 * gives it the hardware, the caller's pages and the line's interrupt.
 *
 * The two cores' caches know nothing of each other. The core reads and
 * writes the caller's pages only between XC_TAKE and XC_GIVE of a line, and
 * empties its cache of them in both; here the cache is emptied before the
 * one and after the other.
 */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_clk.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/platform_data/dvf99-cmu.h>
#include <uapi/linux/v90core.h>
#include <asm/cacheflush.h>

#include "core2.h"
#include "v90core.h"

#define FREE_TIMER	0x05800024	/* counts down */
#define MEM_MAX		0x100000	/* octets of one range of the caller's */
#define PINS		512		/* pages held in all */
#define ANSWER_MS	200		/* for a command */
#define DETACH_MS	200		/* 8 blocks at 10 ms at most, and some */
#define COPY_SIZE	(C2_COPIES * C2_RECORD)

int v90core_on;

static struct {
	struct device *dev;
	struct mutex lock;		/* the ioctls */
	spinlock_t irq_lock;		/* what v90core_tick uses */
	struct c2 c;
	int open, held, running;	/* held: opened, the clocks on */
	struct page *pin[PINS];
	unsigned int pins;
	void __iomem *itcm, *ram, *timer;
	u32 up[X_UP / 4], report[CORE_REPORT_MAX / 4];
	u8 down[X_DOWN];
	u32 irq_longest, irq_work, irqs;
} s;

/* ---- what core2.c asks for ---- */

void c2_gate(unsigned int nr, int on) { dvf99_cmu_gate(nr, on); }
void c2_reset(unsigned int nr, int assert) { dvf99_cmu_reset(nr, assert); }
void c2_wait(unsigned int us) { usleep_range(us, 2 * us); }
uint32_t c2_ms(void) { return jiffies_to_msecs(jiffies); }

/* ---- the interrupt ---- */

void v90core_tick(void)
{
	u32 t = readl_relaxed(s.timer);
	int k;

	spin_lock(&s.irq_lock);
	c2_beat(&s.c);
	for (k = 0; k < XCHG_LINES; k++)
		c2_tick(&s.c, k);
	spin_unlock(&s.irq_lock);
	t -= readl_relaxed(s.timer);
	s.irq_work += t;
	s.irqs++;
	if (t > s.irq_longest)
		s.irq_longest = t;
}

int v90core_port_state(int port)
{
	int r = 0;

	if (!s.c.line[port].copy)
		return 0;
	spin_lock(&s.irq_lock);
	if (c2_record_ready(&s.c, port))
		r = 1;
	else if (s.c.line[port].pump)
		r = -1;
	spin_unlock(&s.irq_lock);
	return r;
}

int v90core_record(int port, u8 *rec)
{
	int r;

	spin_lock(&s.irq_lock);
	r = c2_record(&s.c, port, rec);
	spin_unlock(&s.irq_lock);
	return r;
}

void v90core_drop(int port)
{
	if (!s.c.line[port].copy)
		return;
	spin_lock(&s.irq_lock);
	c2_drop(&s.c, port);
	s.c.line[port].copy_r = s.c.line[port].tx_r;
	spin_unlock(&s.irq_lock);
}

/* ---- start and stop ---- */

static void core_stop(void)
{
	unsigned long flags;
	int k;

	spin_lock_irqsave(&s.irq_lock, flags);
	v90core_on = 0;			/* no access to the shared RAM from here on */
	for (k = 0; k < XCHG_LINES; k++)
		c2_drop(&s.c, k);
	spin_unlock_irqrestore(&s.irq_lock, flags);
	if (s.held) {
		c2_stop(&s.c);
		/* the shared RAM as the boot loader leaves it: reachable */
		c2_reset(C2_BUS, 0);
		c2_gate(C2_BUS, 1);
		flush_cache_all();
	}
	s.held = s.running = 0;
	if (s.pins)
		unpin_user_pages(s.pin, s.pins);
	s.pins = 0;
}

/* pages of the caller into the core's page table */
static int core_map(u32 at, u32 len, int writable)
{
	unsigned int n, i;
	int r;

	if (!len || (at | len) & ~PAGE_MASK || len > MEM_MAX || at + len < at)
		return -EINVAL;
	n = len / PAGE_SIZE;
	if (s.pins + n > PINS)
		return -ENOMEM;
	/* read-only pages are the program file's and never written; a
	 * long-term pin would make a private copy of each */
	r = pin_user_pages_fast(at, n, writable ? FOLL_LONGTERM | FOLL_WRITE : 0, s.pin + s.pins);
	if (r < 0)
		return r;
	i = s.pins;
	s.pins += r;
	if (r != n)
		return -EFAULT;
	for (; n--; i++, at += PAGE_SIZE)
		if (c2_map(&s.c, at, page_to_phys(s.pin[i]), writable))
			return -EINVAL;
	flush_cache_all();
	return 0;
}

static int core_load(u32 from, u32 to, u32 len)
{
	u32 *b, at, n;
	int r = 0;

	if (len > CORE_HOT_MAX || to > CORE_HOT_MAX || (to | len) % 4)
		return -EINVAL;
	b = kmalloc(PAGE_SIZE, GFP_KERNEL);
	if (!b)
		return -ENOMEM;
	for (at = 0; at < len && !r; at += n) {
		n = min_t(u32, len - at, PAGE_SIZE);
		if (copy_from_user(b, (void __user *)(from + at), n))
			r = -EFAULT;
		else if (c2_load(&s.c, to + at, b, n / 4))
			r = -EIO;
	}
	kfree(b);
	return r;
}

static int core_hold(const struct v90core_open *a)
{
	u8 *copy[XCHG_LINES];
	int r, i;

	if (s.held)
		return -EBUSY;
	s.held = 1;
	for (i = 0; i < XCHG_LINES; i++)
		copy[i] = s.c.line[i].copy;
	c2_open(&s.c);
	for (i = 0; i < XCHG_LINES; i++)
		s.c.line[i].copy = copy[i];
	r = core_map(a->cold, a->cold_len, 0);
	if (r)
		core_stop();
	return r;
}

static int core_run(void)
{
	unsigned long flags;
	int i;

	c2_run(&s.c);
	for (i = 0; i < 50 && c2_mark(&s.c) != MARK_RUNNING; i++)
		usleep_range(200, 500);
	if (c2_mark(&s.c) != MARK_RUNNING) {
		dev_err(s.dev, "second core does not start: mark %08x\n", c2_mark(&s.c));
		core_stop();
		return -EIO;
	}
	s.running = 1;
	s.irq_longest = s.irq_work = s.irqs = 0;
	spin_lock_irqsave(&s.irq_lock, flags);
	v90core_on = 1;
	spin_unlock_irqrestore(&s.irq_lock, flags);
	return 0;
}

/* ---- the calls ---- */

static int core_cmd(struct v90core_cmd *a)
{
	u32 page[X_PAGES];

	if (a->cmd == XC_NONE || a->cmd > XC_CALL || a->line > XCHG_LINES || a->pages > X_PAGES)
		return -EINVAL;
	if (a->cmd == XC_CALL && a->arg[2] > CORE_REPORT_MAX)
		return -EINVAL;
	if (a->cmd != XC_CALL && a->line < XCHG_LINES && s.c.line[a->line].pump)
		return -EBUSY;
	if (copy_from_user(page, (void __user *)a->page, a->pages * 4))
		return -EFAULT;
	if (a->cmd != XC_CALL)
		flush_cache_all();
	if (c2_command(&s.c, a->cmd, a->line, a->arg, page, a->pages, ANSWER_MS, &a->result))
		return a->cmd == XC_CALL ? -EBUSY : -EIO;
	if (a->cmd != XC_CALL)
		flush_cache_all();
	return 0;
}

static int core_report_out(struct v90core_report *a)
{
	unsigned int i;

	if (a->len > CORE_REPORT_MAX)
		return -EINVAL;
	if (!c2_done(&s.c, &a->result))
		return -EAGAIN;
	for (i = 0; i < DIV_ROUND_UP(a->len, 4); i++)
		s.report[i] = s.c.ram[XCHG_REPORT / 4 + i];
	return copy_to_user((void __user *)a->to, s.report, a->len) ? -EFAULT : 0;
}

static int core_xfer(struct v90core_xfer *a)
{
	struct c2_line *l;
	unsigned long flags;
	u32 at, h[2];

	if (a->line >= XCHG_LINES)
		return -EINVAL;
	l = &s.c.line[a->line];
	if (a->up_max)
		a->up_n = c2_up(&s.c, a->line, s.up, min_t(u32, a->up_max, sizeof(s.up)));
	a->answers = c2_now(&s.c, a->line, a->now);
	/* a block may have ended in between: what it said belongs to now */
	if (a->up_max)
		a->up_n += c2_up(&s.c, a->line, s.up + a->up_n / 4, min_t(u32, a->up_max, sizeof(s.up)) - a->up_n);
	if (a->up_n && copy_to_user((void __user *)a->up, s.up, a->up_n))
		return -EFAULT;
	for (at = 0; at + XM_HEAD <= a->down_n; at += xm_size(h[0] >> 16)) {
		if (copy_from_user(h, (void __user *)(a->down + at), XM_HEAD))
			return -EFAULT;
		if ((h[0] & 0xffff) != XM_OCTETS || xm_size(h[0] >> 16) > min_t(u32, a->down_n - at, X_DOWN))
			return -EINVAL;
		if (copy_from_user(s.down, (void __user *)(a->down + at + XM_HEAD), h[0] >> 16))
			return -EFAULT;
		if (c2_down(&s.c, a->line, h[1], s.down, h[0] >> 16))
			break;
	}
	a->down_done = at;
	/* the core reads close before the octets' counter, so it goes last */
	if (a->ip_ms)
		l->x->ip_ms = a->ip_ms;
	if (a->hangup)
		l->x->hangup = a->hangup;
	if (a->close)
		l->x->close = a->close;
	spin_lock_irqsave(&s.irq_lock, flags);
	a->blocks = l->rx_w;
	a->copy_lost = l->copy_lost;
	a->stuck = l->stuck;
	a->attached = l->pump != NULL;
	a->dead = l->dead;
	a->late = l->pump ? l->pump->underruns : 0;
	spin_unlock_irqrestore(&s.irq_lock, flags);
	a->mark = c2_mark(&s.c);
	a->down_used = c2_down_used(&s.c, a->line);
	return 0;
}

static int core_port(const struct v90core_port *a)
{
	struct c2_line *l;
	unsigned long flags;
	pump_t *pump;
	unsigned long until;
	int r = 0;

	if (a->line >= XCHG_LINES)
		return -EINVAL;
	l = &s.c.line[a->line];
	if (!l->copy && a->on) {
		l->copy = kmalloc(COPY_SIZE, GFP_KERNEL);
		if (!l->copy)
			return -ENOMEM;
	}
	pump = a->on ? v90line_pump(a->line) : NULL;
	if (a->on && !pump)
		return -EINVAL;
	spin_lock_irqsave(&s.irq_lock, flags);
	if (!a->on)
		c2_detach(&s.c, a->line);
	else if (l->pump || l->dead)
		r = -EBUSY;
	else
		c2_attach(&s.c, a->line, pump);
	spin_unlock_irqrestore(&s.irq_lock, flags);
	until = jiffies + msecs_to_jiffies(DETACH_MS) + 1;
	while (!a->on && READ_ONCE(l->pump) && !c2_stopped(&s.c) && !time_after(jiffies, until))
		usleep_range(500, 1000);
	if (!a->on && READ_ONCE(l->pump)) {
		spin_lock_irqsave(&s.irq_lock, flags);
		c2_drop(&s.c, a->line);
		spin_unlock_irqrestore(&s.irq_lock, flags);
		r = -EIO;
	}
	return r;
}

static void core_state(struct v90core_state *a)
{
	volatile struct xchg_head *h = (volatile struct xchg_head *)s.c.ram;
	int i;

	a->mark = h->mark;
	for (i = 0; i < 4; i++)
		a->fault[i] = h->fault[i];
	a->beat = h->beat;
	a->done = h->done;
	a->asked = h->asked;
	a->stack_left = h->stack_left;
	for (i = 0; i < XCHG_LINES; i++) {
		a->answers[i] = s.c.line[i].x->tx_w;
		a->longest[i] = s.c.line[i].x->longest;
		a->work[i] = s.c.line[i].x->work;
	}
	a->irq_longest = s.irq_longest;
	a->irq_work = s.irq_work;
	a->irqs = s.irqs;
	a->steps_ms = s.c.steps_ms;
}

static long core_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	union {
		struct v90core_open open;
		struct v90core_load load;
		struct v90core_port port;
		struct v90core_mem mem;
		struct v90core_cmd cmd;
		struct v90core_report report;
		struct v90core_xfer xfer;
		struct v90core_state state;
	} a;
	unsigned int n = _IOC_SIZE(cmd);
	long r = 0;

	if (_IOC_TYPE(cmd) != '9' || n > sizeof(a))
		return -ENOTTY;
	memset(&a, 0, sizeof(a));
	if (_IOC_DIR(cmd) & _IOC_WRITE && copy_from_user(&a, (void __user *)arg, n))
		return -EFAULT;
	mutex_lock(&s.lock);
	if (cmd == V90CORE_OPEN)
		r = core_hold(&a.open);
	else if (cmd == V90CORE_STOP)
		core_stop();
	else if (!s.held)
		r = -ENODEV;
	else if (cmd == V90CORE_MEM)
		r = core_map(a.mem.at, a.mem.len, 1);
	else if (cmd == V90CORE_LOAD && !s.running)
		r = core_load(a.load.from, a.load.at, a.load.len);
	else if (cmd == V90CORE_RUN && !s.running)
		r = core_run();
	else if (!s.running)
		r = -ENODEV;
	else if (cmd == V90CORE_PORT)
		r = core_port(&a.port);
	else if (cmd == V90CORE_CMD)
		r = core_cmd(&a.cmd);
	else if (cmd == V90CORE_REPORT)
		r = core_report_out(&a.report);
	else if (cmd == V90CORE_XFER)
		r = core_xfer(&a.xfer);
	else if (cmd == V90CORE_STATE)
		core_state(&a.state);
	else
		r = -ENOTTY;
	mutex_unlock(&s.lock);
	if (!r && _IOC_DIR(cmd) & _IOC_READ && copy_to_user((void __user *)arg, &a, n))
		r = -EFAULT;
	return r;
}

static int core_open(struct inode *inode, struct file *f)
{
	int r = 0;

	mutex_lock(&s.lock);
	if (s.open)
		r = -EBUSY;
	else
		s.open = 1;
	mutex_unlock(&s.lock);
	return r ? r : stream_open(inode, f);
}

static int core_release(struct inode *inode, struct file *f)
{
	mutex_lock(&s.lock);
	core_stop();
	s.open = 0;
	mutex_unlock(&s.lock);
	return 0;
}

static const struct file_operations core_fops = {
	.owner = THIS_MODULE,
	.open = core_open,
	.release = core_release,
	.unlocked_ioctl = core_ioctl,
	.llseek = no_llseek,
};

static struct miscdevice core_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "v90core",
	.fops = &core_fops,
};

/* the free timer's steps in a millisecond, one step is 16 bus clocks; 0: no such timer */
static u32 timer_steps_ms(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "dspg,dvf99-timer");
	struct clk *clk = np ? of_clk_get(np, 0) : NULL;
	u32 n = 0;

	if (!IS_ERR_OR_NULL(clk)) {
		n = clk_get_rate(clk) / 16 / 1000;
		clk_put(clk);
	}
	of_node_put(np);
	return n;
}

int v90core_register(struct device *dev)
{
	BUILD_BUG_ON(V90CORE_NOW != XB_NOW);
	s.dev = dev;
	s.c.steps_ms = timer_steps_ms();
	if (!s.c.steps_ms)
		return -ENODEV;
	mutex_init(&s.lock);
	spin_lock_init(&s.irq_lock);
	s.itcm = devm_ioremap(dev, C2_ITCM, CORE_HOT_MAX);
	s.ram = devm_ioremap(dev, XCHG_BASE, XCHG_SIZE);
	s.timer = devm_ioremap(dev, FREE_TIMER, 4);
	if (!s.itcm || !s.ram || !s.timer)
		return -ENOMEM;
	s.c.itcm = (volatile uint32_t __force *)s.itcm;
	s.c.ram = (volatile uint32_t __force *)s.ram;
	return misc_register(&core_misc);
}

void v90core_unregister(void)
{
	misc_deregister(&core_misc);
}
