/* A client's network device carries no IPv6, in a private network namespace
 * (run through `unshare -Urn`, see the Makefile): the kernel sends none on it
 * by itself, and answers none that comes from a client. */
#include <string.h>
#include <time.h>
#include "test.h"
#include "tun.h"

/* an echo request from fe80::99ff:0:0:0 to ff02::1 */
static void echo_request(uint8_t q[48])
{
    uint32_t c = 8 + 58;
    int i;
    memset(q, 0, 48);
    q[0] = 0x60; q[5] = 8; q[6] = 58; q[7] = 1;
    q[8] = 0xfe; q[9] = 0x80; q[16] = 0x99; q[17] = 0xff;
    q[24] = 0xff; q[25] = 2; q[39] = 1;
    q[40] = 128; q[45] = 1;
    for (i = 8; i < 48; i += 2) c += (uint32_t)q[i] << 8 | q[i + 1];
    while (c >> 16) c = (c & 0xffff) + (c >> 16);
    c = ~c; q[42] = (uint8_t)(c >> 8); q[43] = (uint8_t)c;
}

int main(void)
{
    const struct timespec step = { 0, 10000000 };
    uint8_t b[1600], q[48];
    int fd = tun_open("ppp0", 0x0a404001, 0x0a404002, 1500), k, sent = 0;
    CHECK(fd >= 0);
    if (fd < 0) return 1;
    /* the first router solicitations come within 5 s */
    for (k = 0; k < 600; k++) {
        if (k == 500) { echo_request(q); (void)tun_write(fd, q, sizeof q); }
        while (tun_read(fd, b, sizeof b) > 0) sent++;
        nanosleep(&step, NULL);
    }
    CHECK_EQ_I(sent, 0);
    tun_close(fd);
    T_REPORT("ns_tun6");
}
