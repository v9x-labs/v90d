/* Caller ID as an exchange sends it to a telephone on hook: the message,
 * and the signal on the line.
 *
 * Messages: Bellcore's single data message (04h: date, number) and multiple
 * data message (80h: parameters), the latter the same as ETSI's Call Set-up
 * (EN 300 659-3); and the frame of NTT's Number Display (7 bits with even
 * parity, control characters, CRC). Signals: 1200 bit/s frequency shift
 * keying with the tones of Bell 202 or of V.23, sent as EN 300 659-1 5.2 has
 * it (300 bits of channel seizure, 180 of mark, the octets, the checksum, 4
 * bits of mark; the mark is shorter for BT, and NTT has no seizure), DTMF
 * (EN 300 659-1 annex B and the national forms), and the dual tone that alerts
 * a telephone before data (6.3.1). 8000 samples a second, integer only, no
 * allocation. */
#ifndef V90D_CID_H
#define V90D_CID_H
#include <stddef.h>
#include <stdint.h>

#define CID_NUMBER_MAX  20      /* EN 300 659-3 5.4.2 */
#define CID_NAME_MAX    50      /* 5.4.5 */
#define CID_BELL_NAME   15      /* a Bellcore display's */
#define CID_BT_NAME     20      /* SIN 242 A1.8 */
#define CID_MSG_MAX     112     /* the longest message, its checksum included: every
                                 * parameter, number and name in full */

enum {
    CID_OFF = 0,
    CID_SDMF,                   /* Bell 202, single data message, after the first ring */
    CID_MDMF,                   /* Bell 202, multiple data message, after the first ring */
    CID_ETSI,                   /* V.23, after the first ring */
    CID_ETSI_PULSE,             /* V.23, before the first ring, after a short ring pulse */
    CID_ETSI_TONE,              /* V.23, before the first ring, after the alert tone */
    CID_ETSI_REVERSAL,          /* V.23, before the first ring, after a line reversal and the alert tone */
    CID_DTMF,                   /* DTMF, before the first ring, after a line reversal */
    CID_BT,                     /* V.23, as CID_ETSI_REVERSAL with a shorter mark (BT SIN 227, SIN 242) */
    CID_NTT,                    /* V.23, before the first ring, to a telephone that has closed the loop */
    CID_DTMF_RING,              /* DTMF, after the first ring */
    CID_DTMF_TONE,              /* DTMF at the times of CID_ETSI_TONE */
    CID_DTMF_REVERSAL_TONE,     /* DTMF at the times of CID_ETSI_REVERSAL */
    CID_DTMF_PULSE,             /* DTMF at the times of CID_ETSI_PULSE */
    CID_DENMARK,                /* DTMF, before the first ring, nothing before it (TDK-TS 900 301-1) */
    CID_DENMARK_REVERSAL,       /* the same after a line reversal */
    CID_SWEDEN,                 /* DTMF, after a line reversal (Sweden and Finland) */
    CID_BRAZIL,                 /* DTMF, nothing before it (Anatel resolution 473/2007) */
    CID_FORMATS
};
enum { CID_SHOWN = 0, CID_PRIVATE, CID_UNAVAILABLE };
#define CID_FROM_DATA 0x0c      /* a data call: EN 300 659-3 5.4.16, type of calling user */

typedef struct {
    int     identity;                   /* CID_SHOWN, or why there is no number */
    char    number[CID_NUMBER_MAX + 1]; /* digits, * #; "" counts as unavailable */
    char    name[CID_NAME_MAX + 1];     /* printable ASCII; "" is left out */
    char    called[CID_NUMBER_MAX + 1]; /* the number called; "" is left out */
    uint8_t from;                       /* CID_FROM_DATA, or 0: left out */
    uint8_t month, day, hour, minute;   /* month 0: the time is not known */
    char    start, stop;                /* DTMF: the digit before the number and the last one; 0: the format's own */
} cid_info;

/* The message of info in a format sent as data, its checksum last. The
 * number called goes into the ETSI and BT formats, the kind of caller into
 * the ETSI formats. The length; 0 for a format without a message or when cap
 * is too small. */
size_t cid_message(uint8_t *buf, size_t cap, int format, const cid_info *info);
/* The digits of info in a DTMF format: D, the number, C; or B, 00
 * (unavailable) or 01 (private), C; or as the country has it. The length: 0
 * where nothing is sent for a number not shown (Brazil). */
size_t cid_digits(char *buf, size_t cap, int format, const cid_info *info);
/* What a modem shows its computer with RING. raw 0 (AT+VCID=1): lines DATE,
 * TIME, NMBR and NAME, "NMBR = 5550100"; the number is P when private and O
 * when unavailable; the number called has no name of its own in V.253 table
 * 13 and comes as MESG with its type, length, digits and checksum in
 * hexadecimal. raw 1 (AT+VCID=2): one line MESG with the multiple data message
 * in hexadecimal. Each line ends in CR LF. The length, 0 when it does not
 * fit. */
size_t cid_text(char *buf, size_t cap, const cid_info *info, int raw);
/* The two tones of a DTMF key, Hz: 1, or 0 when c is none. */
int    cid_dtmf(char c, int *low, int *high);

typedef struct {
    int      kind;
    uint32_t ph[2], inc[2];     /* tones; data: the phase, and the steps of mark and space a third of a sample */
    int      amp, amp2;         /* peak of a tone, and of the second one, 16-bit units */
    /* data */
    uint8_t  msg[CID_MSG_MAX];
    int      seizure, start;    /* bits of seizure, and of seizure and mark */
    int      bits, bit;         /* all of the signal, and the one being sent */
    int      thirds;            /* thirds of a sample left of it (a bit is 20) */
    /* DTMF, tone */
    char     dig[CID_NUMBER_MAX + 4];
    int      at, n;
} cid_tx;

/* amp: the peak of the signal, or of each of two tones; for digits that of
 * the low group, the high group is 2 dB above it (ES 201 235-2 4.2.2) */
void cid_tx_data(cid_tx *t, int format, const uint8_t *msg, size_t n, int amp);
void cid_tx_digits(cid_tx *t, const char *digits, int amp);
/* what info is in the format, as data or as digits */
void cid_tx_info(cid_tx *t, int format, const cid_info *info, int data_amp, int digit_amp);
void cid_tx_alert(cid_tx *t, int amp);
/* One sample: 1 and it in *out, or 0 and silence when the signal is over. */
int  cid_tx_tick(cid_tx *t, int16_t *out);

#endif
