/* Where the daemon gets its telephone line from.
 *
 * A line delivers, every 10 ms, 80 received G.711 codewords and the hook
 * state, and takes 80 codewords to send. The exchange is the daemon's only
 * clock: line_exchange() blocks until the next block is due.
 *
 * Back ends:
 *   fd:N     an open stream descriptor (a socket pair from a test program,
 *            a pipe to a helper). Wire format, strictly alternating:
 *            to us:    1 octet hook (0 on hook, 1 off hook) + 80 codewords
 *            from us:  80 codewords, the answer to that block
 *   unix:PATH  the same over a UNIX stream socket we connect to
 *   seq:PATH   the dev: protocol below over a UNIX packet socket
 *            (SOCK_SEQPACKET) we connect to: one message per block or
 *            command, as one read or write of the device would carry. The
 *            line helper of boxes whose telephony driver is not ours
 *            serves it (fw/obi/obiline, the OBi200). With -L seq the
 *            daemon also sends '1' or '0' when the phone light changes.
 *            'M' and an octet with 20 or 25 let the port ring at that many
 *            Hz and forget a fault; 'V' and an octet with the volts are the
 *            voltage on hook. (dev: has attributes for these two.) A helper
 *            that does not ring ignores them.
 *
 *   dev:PATH   the same over a character device: the SLIC driver of the box
 *            (fw/drv). One read gives the 81 octets of the next block and
 *            blocks until it is due; one write takes 80 codewords. A write
 *            of one octet sets the law (line_set_law) or the receive format
 *            (line_set_linear). With linear receive the codec hands over
 *            16-bit samples that never passed a G.711 encoder: one read
 *            then gives 161 octets, the hook and 80 little-endian 16-bit
 *            values on the scale of the G.711 tables, and the length of what
 *            a read returns tells the two formats apart (line_read2). What
 *            we send stays 80 codewords: the driver puts their exact G.711
 *            levels on the line (fw/drv/pump.h).
 *
 * What the driver must guarantee beyond the contract: every codeword we hand
 * over is transmitted, in order, exactly once (V.90 does not survive a
 * slipped or repeated sample), and the delay from our output to its echo in
 * our input is constant during a call. */
#ifndef V90D_SRV_LINE_H
#define V90D_SRV_LINE_H
#include <stdint.h>

#define LINE_BLOCK 80

/* What a dev line tells in the hook octet. Drivers without a ringing port
 * give 0 and 1 only, and are sent none of line_ring's commands. */
enum { LINE_OFFHOOK = 0x01, LINE_CAN_RING = 0x10, LINE_RINGS = 0x20, LINE_ANSWERED = 0x40, LINE_FAULT = 0x80 };
/* line_ring: ring now ('R', 'r'), the audio path open on hook ('T', 't') */
enum { LINE_RING = 1, LINE_ONHOOK = 2 };
#define LINE_TAIL 5     /* blocks that what was sent may take to reach the wires */

typedef struct {
    int fd;
    int dev;
    uint8_t state;              /* the hook octet of the last block */
    uint8_t on;                 /* what line_ring has turned on */
    int tail;
    int sleeps;                 /* knows line_sleep */
    int helper;                 /* seq: takes 'M' and 'V' */
} line_t;

/* 0, or -1 with errno; spec as above */
int  line_open(line_t *l, const char *spec);
/* Send tx (the answer to the previous block), then wait for the next block.
 * 1 = got one; 0 = the other side closed the line; -1 = error (errno). The
 * first call sends nothing. */
int  line_exchange(line_t *l, const uint8_t tx[LINE_BLOCK], int have_tx, uint8_t rx[LINE_BLOCK], int *offhook);
/* The two halves, for an owner of several lines who waits for them with
 * poll() on l->fd: take the block that is due (same returns), then hand
 * over the answer to it (0, or -1 with errno; a closed line is 0 too, the
 * next line_read tells). */
int  line_read(line_t *l, uint8_t rx[LINE_BLOCK], int *offhook);
int  line_write(line_t *l, const uint8_t tx[LINE_BLOCK]);
/* line_read for a line that may give linear samples: *linear = 0 and rx
 * filled, or *linear = 1 and lin filled. (line_read on such a block fails
 * with EPROTO.) */
int  line_read2(line_t *l, uint8_t rx[LINE_BLOCK], int16_t lin[LINE_BLOCK], int *linear, int *offhook);
/* Ask the box's driver for linear (1) or companded (0) receive; it changes
 * over within some 10 ms, and blocks of the new format follow. 0, or -1 with
 * errno (ENOTSUP: not a line that can). */
int  line_set_linear(line_t *l, int on);
/* the line chip's receive band filter: wide != 0 for the 3800 Hz edge. Only
 * a dev line (the OBi helper) acts; the local codec path tunes its own. */
int  line_set_wideband(line_t *l, int wide);
/* A linear sample as the codec gives it, put on the modem's scale (the
 * 16-bit scale of the G.711 tables, 0 dBm0 = 15770 RMS). Measured on the
 * unit (HARDWARE.md, "Linear PCM and the gain knobs"): the Si3217x hands
 * out the same signal 10.9 dB lower in linear format than its compander
 * would encode it, a factor of 2/7 in amplitude. Times 7/2, rounded away
 * from zero, limited to +/-32767. line_read2 applies it. */
int16_t line_lin_sample(int16_t codec);
/* Told to the line driver of the box for port (0, 1): that the port may ring
 * at hz, 20 or 25 (attribute ring or ring2), which also forgets a fault, and
 * the voltage on hook (standby or standby2). Returns at once: the driver's
 * thread does the work. Without such a driver a line helper is told over l.
 * 0, or errno: of the first EOPNOTSUPP for a line chip that this driver does
 * not ring with at hz, and EINPROGRESS when a helper was told, which answers
 * with LINE_CAN_RING in its blocks; ENOENT without either. */
int  line_set_ring(line_t *l, int port, int hz);
int  line_set_standby_v(line_t *l, int port, int volts);
extern const char *line_driver_dir;     /* for tests: the directory of the driver in /sys */
/* Which G.711 law the codewords are in (0 mu-law, 1 A-law). The box's driver
 * has to know to set its codec; it is told in one octet, 'u' or 'a', a write
 * the driver tells from a block by its length. Other back ends carry
 * codewords as they are and are not told. 0, or -1 with errno. */
int  line_set_law(line_t *l, int alaw);
/* A line on hook with nothing to do: no more blocks from a dev line until
 * the hook, the law or the format changes, or line_wake. 0; or -1, and the
 * blocks go on: a line that cannot (line_t.sleeps is 0 then), or one where
 * something has just changed. A block that comes says that the line is awake. */
int  line_sleep(line_t *l);
/* Blocks again, the first of them at once. 0, or -1 with errno. */
int  line_wake(line_t *l);
/* Once per block: what the port has to do (LINE_RING ...), told to the
 * driver where it changes. The audio path stays open LINE_TAIL blocks
 * longer, for the audio before it. Off hook both end at once. 0, or -1 with
 * errno. */
int  line_ring(line_t *l, int want, int offhook);
void line_close(line_t *l);

#endif
