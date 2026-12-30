/* obiring.c against the simulated part: the values of a burst, and what the
 * port does with the daemon's orders, answers and faults. */
#include <stdio.h>
#include <string.h>
#include "chipsim.h"
#include "../obiring.h"
#include "../../../srv/line.h"
#include "test.h"

#define MARK 0x00400000u        /* RDC_SUM: the part rings, or has not ended it */
static chipsim C; static ps_bus B; static obiring R; static obiring_want W;
static uint32_t now, burst, off;
static int is, ends, end_ms, hook, bursts;     /* is: the state in effect */
static unsigned told;

/* LINEFEED: the state in effect in bits 4 to 6, the one ordered in bits 0 to
 * 2. Ordered back to service the part rings on for end_ms, then clears the
 * mark; -1: never. An open line has no mark. */
static void wrote(chipsim *c, uint8_t reg, uint8_t v)
{
    if (reg != PS_LINEFEED) return;
    if (is == 4 && v == 1) { ends = 1; off = now; }
    else { if (v == 4) { burst = now; bursts++; } ends = 0; is = v; if (!v) c->ram[1499] = 0; }
    c->reg[30] = (uint8_t)(is << 4 | v);
}
static void was_read(chipsim *c, uint8_t reg) { if (reg >= 18 && reg <= 21) c->reg[reg] = 0; }
static void event(int irq, uint8_t bits) { C.reg[irq] |= bits & C.reg[irq + 4]; }
static void part_starts(void)
{
    chipsim_init(&C); chipsim_bus(&C, &B); C.on_write = wrote; C.on_read = was_read;
    C.reg[0] = 0xC3; C.reg[30] = 0x11; C.reg[80] = 0x3E; C.ram[1547] = 0x00500000; C.ram[768] = 0x051EB82A; is = 1; ends = 0;
    CHECK_EQ_I(ps_user_mode(&B, 1), 0);
    obiring_start(&R);
}
static void fresh(void)
{
    memset(&R, 0, sizeof R); memset(&W, 0, sizeof W); W.may = 20; W.standby = 48;
    now = 0u - 3000u; end_ms = 60; hook = bursts = 0; told = 0; part_starts();
}
/* what the line program does, for ms */
static void run(int ms)
{
    for (; ms > 0; ms -= 10) {
        unsigned t;
        now += 10;
        if (C.reg[30] == 0x44 && now - burst >= 80) C.ram[1499] |= MARK;
        if (ends && end_ms >= 0 && now - off >= (uint32_t)end_ms) { ends = 0; is = 1; C.reg[30] = 0x11; C.ram[1499] &= ~MARK; }
        t = obiring_step(&B, &R, &W, hook, now);
        W.forget = 0;
        if (t & OBIRING_OVER) W.ring = 0;
        if (t & OBIRING_RESTART) part_starts();
        told |= t;
    }
}
static unsigned tells(void) { unsigned t = told; told = 0; return t; }

static void test_values(void)
{
    fresh();
    C.ram[1560] = 0x00200000;
    CHECK_EQ_I(obiring_setup(&B, 20), 0);
    CHECK_EQ_I((long)C.ram[845], 65 * 25301);               /* 65 V of peak */
    CHECK_EQ_I((long)C.ram[768], 0x05000000); CHECK(C.ram[768] < 0x051EB82A);
    CHECK_EQ_I((long)C.ram[749], 0x02800000); CHECK_EQ_I((long)C.ram[482], 0x02800000);
    CHECK_EQ_I((long)C.ram[844], 0x07EFD9D5);
    CHECK_EQ_I((long)C.ram[860], 0x00D16348); CHECK_EQ_I((long)C.ram[848], 0x00849950);
    CHECK_EQ_I((long)C.ram[850], 0x8000); CHECK_EQ_I((long)C.ram[849], 0x8000);
    CHECK_EQ_I((long)C.ram[753], 0x00C49BA0); CHECK_EQ_I((long)C.ram[1560], 0);
    CHECK_EQ_I((long)C.ram[1547], 0x00500000);              /* the converter's limit is not written */
    CHECK_EQ_I((long)C.ram[755], 0x00050000);
    /* 25 Hz: the same voltage */
    CHECK_EQ_I(obiring_setup(&B, 25), 0);
    CHECK_EQ_I((long)C.ram[845], 65 * 31649); CHECK_EQ_I((long)C.ram[768], 0x05000000); CHECK_EQ_I((long)C.ram[749], 0x02800000);
    CHECK_EQ_I((long)C.ram[844], 0x07E6C925); CHECK_EQ_I((long)C.ram[755], 0x00040000);
    CHECK_EQ_I((long)C.ram[860], 0x00D16348); CHECK_EQ_I((long)C.ram[848], 0x006A81A0);
    CHECK_EQ_I((long)C.ram[850], 0xA000); CHECK_EQ_I((long)C.ram[849], 0xA000); CHECK_EQ_I((long)C.ram[1547], 0x00500000);
    C.ram[1547] = 0x00600000; CHECK_EQ_I(obiring_setup(&B, 20), SLIC_E_RING);
    C.ram[1547] = 0x00500000; C.reg[0] = 0xB2; CHECK_EQ_I(obiring_setup(&B, 20), SLIC_E_RING);
    CHECK_EQ_I(C.bad, 0);
}

static void test_orders(void)
{
    CHECK_EQ_I(OBIRING_CAN, LINE_CAN_RING); CHECK_EQ_I(OBIRING_RINGS, LINE_RINGS);
    CHECK_EQ_I(OBIRING_ANSWERED, LINE_ANSWERED); CHECK_EQ_I(OBIRING_FAULT, LINE_FAULT);
    /* not allowed to ring: nothing but the voltage on hook */
    fresh(); W.may = 0; W.ring = W.audio = 1; run(1000); CHECK_EQ_I(bursts, 0); CHECK_EQ_I(R.bits, 0); CHECK_EQ_I(C.reg[30], 0x11);
    /* a ring, its end, then the audio path once the part has ended the ring */
    fresh(); run(10); CHECK_EQ_I(R.bits, OBIRING_CAN);
    W.ring = 1; run(10); CHECK_EQ_I(C.reg[30], 0x44); CHECK_EQ_I(R.bits, OBIRING_CAN | OBIRING_RINGS); CHECK_EQ_I(C.reg[80], 0x3F);
    run(1990); W.ring = 0; W.audio = 1; run(10); CHECK_EQ_I(C.reg[30], 0x41); CHECK_EQ_I(R.bits, OBIRING_CAN);
    run(50); CHECK_EQ_I(C.reg[30], 0x41); run(10); CHECK_EQ_I(C.reg[30], 0x22); CHECK_EQ_I(C.reg[80], 0x3E);
    W.audio = 0; run(10); CHECK_EQ_I(C.reg[30], 0x11); CHECK_EQ_I(bursts, 1); CHECK_EQ_I(tells(), 0);
    /* the longest burst */
    W.ring = 1; run(SLIC_RING_MAX_MS); CHECK_EQ_I(C.reg[30], 0x44); run(10); CHECK_EQ_I(C.reg[30], 0x41);
    CHECK_EQ_I(tells(), OBIRING_OVER); run(3000); CHECK_EQ_I(bursts, 2);
    /* the answer: told until the hook is believed */
    W.ring = 1; run(500); event(19, 1); run(10); CHECK_EQ_I(R.bits, OBIRING_CAN | OBIRING_ANSWERED); CHECK_EQ_I(C.reg[30], 0x41);
    run(30); hook = 1; run(10); CHECK_EQ_I(R.bits, OBIRING_CAN); W.ring = 1; run(1000); CHECK_EQ_I(bursts, 3); W.ring = 0; hook = 0;
    /* another frequency counts from the next burst */
    run(10); W.ring = 1; run(100); W.may = 25; run(100); CHECK_EQ_I((long)C.ram[844], 0x07EFD9D5); W.ring = 0; run(200);
    W.ring = 1; run(100); CHECK_EQ_I((long)C.ram[844], 0x07E6C925); W.ring = 0; run(200); W.may = 20;
    /* a trip that nobody follows ends after 300 ms */
    run(10); W.ring = 1; run(500); event(19, 1); run(300); CHECK(R.bits & OBIRING_ANSWERED); run(10); CHECK_EQ_I(R.bits, OBIRING_CAN);
    CHECK_EQ_I(tells(), OBIRING_OVER); CHECK_EQ_I(C.bad, 0);
}

static void test_faults(void)
{
    int k;
    /* an alarm opens the line, told by the part's event or by its state; 5 s
     * later it is in service again, and rings once the fault is forgotten */
    for (k = 0; k < 2; k++) {
        fresh(); W.ring = 1; run(500);
        if (k) { is = 0; C.reg[30] = 0; C.ram[1499] = 0; } else event(20, 1);
        run(10); CHECK_EQ_I(C.reg[30] & 7, 0); CHECK_EQ_I(R.bits, OBIRING_CAN | OBIRING_FAULT);
        CHECK_EQ_I(tells(), OBIRING_OVER | OBIRING_ALARM);
        W.audio = 1; W.standby = 40; run(4980); CHECK_EQ_I(C.reg[30] & 7, 0); W.audio = 0; W.standby = 48; run(20); CHECK_EQ_I(C.reg[30], 0x11);
        W.ring = 1; run(1000); CHECK_EQ_I(bursts, 1); W.ring = 0;
        W.forget = 1; run(10); CHECK_EQ_I(R.bits, OBIRING_CAN); W.ring = 1; run(100); CHECK_EQ_I(bursts, 2);
    }
    /* refused: the converter's limit is not that of the start */
    fresh(); C.ram[1547] = 0x01300000; W.ring = 1; run(10); CHECK_EQ_I(tells(), OBIRING_OVER | OBIRING_REFUSED); CHECK_EQ_I(bursts, 0);
    CHECK_EQ_I(C.reg[30], 0x11); CHECK_EQ_I(R.bits, OBIRING_CAN | OBIRING_FAULT);
    /* a burst that does not end: no on-hook audio, then a fault, and a new
     * start when the line has been free for 5 s */
    fresh(); end_ms = -1; W.ring = 1; run(1000); W.ring = 0; W.audio = 1; run(320); CHECK_EQ_I(tells(), OBIRING_LATE); CHECK_EQ_I(C.reg[30], 0x41);
    run(1000); CHECK_EQ_I(tells(), OBIRING_OVER | OBIRING_BAD); CHECK_EQ_I(R.bits, OBIRING_CAN | OBIRING_FAULT); W.audio = 0;
    hook = 1; run(20000); CHECK_EQ_I(tells(), 0); hook = 0; run(4000); CHECK_EQ_I(tells(), 0); run(1010); CHECK_EQ_I(tells(), OBIRING_RESTART);
    run(10); CHECK_EQ_I(R.bits, OBIRING_CAN); CHECK_EQ_I(C.reg[30], 0x11);
    /* again: ringing is off until the fault is forgotten */
    W.ring = 1; run(1000); W.ring = 0; run(20000); CHECK_EQ_I(tells(), OBIRING_LATE | OBIRING_OVER | OBIRING_AGAIN); CHECK_EQ_I(R.bits, OBIRING_CAN | OBIRING_FAULT);
    end_ms = 60; is = 1; ends = 0; C.reg[30] = 0x11; C.ram[1499] = 0; W.forget = 1; run(10); W.ring = 1; run(100); CHECK_EQ_I(C.reg[30], 0x44);
    CHECK_EQ_I(C.bad, 0);
}

static void test_standby(void)
{
    fresh(); run(100); CHECK_EQ_I((long)C.ram[640], 0);     /* 48 V is the part's from its start */
    W.standby = 40; hook = 1; run(100); CHECK_EQ_I((long)C.ram[640], 0);
    hook = 0; run(10); CHECK_EQ_I((long)C.ram[640], 0x05A38633 - 8 * 1970892); CHECK_EQ_I(C.reg[30], 0x11);
    C.ram[640] = 0; run(1000); CHECK_EQ_I((long)C.ram[640], 0);     /* once */
    part_starts(); run(10); CHECK_EQ_I((long)C.ram[640], 0x05A38633 - 8 * 1970892);   /* again after a start */
    /* not while it rings */
    W.ring = 1; run(100); W.standby = 45; run(100); CHECK_EQ_I((long)C.ram[640], 0x05A38633 - 8 * 1970892);
    W.ring = 0; run(200); CHECK_EQ_I((long)C.ram[640], 0x05A38633 - 3 * 1970892); CHECK_EQ_I(tells(), 0);
}

int main(void)
{
    test_values(); test_orders(); test_faults(); test_standby();
    T_REPORT("test_obiring");
}
