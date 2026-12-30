/* Caller ID as an exchange sends it to a telephone on hook: the message,
 * and the signal on the line.
 *
 * Messages: Bellcore's single data message (04h: date, number) and multiple
 * data message (80h: parameters), the latter the same as ETSI's Call Set-up
 * (EN 300 659-3). Signals: 1200 bit/s frequency shift keying with the tones of
 * Bell 202 or of V.23, sent as EN 300 659-1 5.2 has it (300 bits of channel
 * seizure, 180 of mark, the octets, the checksum, 4 bits of mark). 8000
 * samples a second, integer only, no allocation. */
#ifndef V90D_CID_H
#define V90D_CID_H
#include <stddef.h>
#include <stdint.h>

#define CID_NUMBER_MAX  20      /* EN 300 659-3 5.4.2 */
#define CID_NAME_MAX    50      /* 5.4.5 */
#define CID_BELL_NAME   15      /* a Bellcore display's */
#define CID_MSG_MAX     96      /* the longest message, its checksum included */

enum {
    CID_OFF = 0,
    CID_SDMF,                   /* Bell 202, single data message, after the first ring */
    CID_MDMF,                   /* Bell 202, multiple data message, after the first ring */
    CID_ETSI,                   /* V.23, after the first ring */
    CID_FORMATS
};
enum { CID_SHOWN = 0, CID_PRIVATE, CID_UNAVAILABLE };

typedef struct {
    int     identity;                   /* CID_SHOWN, or why there is no number */
    char    number[CID_NUMBER_MAX + 1]; /* digits, * #; "" counts as unavailable */
    char    name[CID_NAME_MAX + 1];     /* printable ASCII; "" is left out */
    uint8_t month, day, hour, minute;   /* month 0: the time is not known */
} cid_info;

/* The message of info in a format, its checksum last. The length; 0 for
 * CID_OFF or when cap is too small. */
size_t cid_message(uint8_t *buf, size_t cap, int format, const cid_info *info);
/* What a modem shows its computer with RING. raw 0 (AT+VCID=1): lines DATE,
 * TIME, NMBR and NAME, "NMBR = 5550100"; the number is P when private and O
 * when unavailable. raw 1 (AT+VCID=2): one line MESG with the multiple data
 * message in hexadecimal. Each line ends in CR LF. The length, 0 when it does
 * not fit. */
size_t cid_text(char *buf, size_t cap, const cid_info *info, int raw);

typedef struct {
    uint32_t ph, inc[2];        /* the phase, and the steps of space and mark in a third of a sample */
    int      amp;               /* peak, 16-bit units */
    uint8_t  msg[CID_MSG_MAX];
    int      bits, bit;         /* all of the signal, and the one being sent */
    int      thirds;            /* thirds of a sample left of it (a bit is 20) */
} cid_tx;

/* The signal of a message in a format, amp its peak. */
void cid_tx_data(cid_tx *t, int format, const uint8_t *msg, size_t n, int amp);
/* One sample: 1 and it in *out, or 0 and silence when the signal is over. */
int  cid_tx_tick(cid_tx *t, int16_t *out);

#endif
