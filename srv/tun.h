/* The kernel end of the PPP link: a TUN device carrying bare IP packets,
 * or the kernel's own PPP where there is no TUN driver. Linux only. */
#ifndef V90D_SRV_TUN_H
#define V90D_SRV_TUN_H
#include <stddef.h>
#include <stdint.h>

/* Create the device `name` (for example "ppp0"), give it our address with
 * the peer's as point-to-point destination (host byte order), the MTU, and
 * bring it up. The kernel then routes the peer's address into it. Returns a
 * non-blocking descriptor: read() yields one IP packet for the caller,
 * write() takes one from the caller. -1 with errno on failure. */
int tun_open(const char *name, uint32_t local, uint32_t peer, int mtu);
/* The device tun_open made, given new addresses and MTU in place: the
 * descriptor stays, so nothing can find the device "busy" as a new one
 * would (a child between fork and exec still holds the old descriptor).
 * 0, or -1 with errno. */
int tun_readdress(const char *name, uint32_t local, uint32_t peer, int mtu);
/* Another MTU for it, in place. 0, or -1 with errno. */
int tun_set_mtu(const char *name, int mtu);
/* Without a TUN driver (/dev/net/tun missing: the OBi200's Linux 2.6.30)
 * tun_open makes the device the PPP way: the kernel's PPP unit pppN over an
 * asynchronous PPP channel on a pseudo-terminal, `name` then being "ppp"
 * and the unit number. The descriptor is then a terminal carrying HDLC
 * frames: read, write and close it with these, which do the framing (and
 * pass a TUN descriptor straight through). */
#include <sys/types.h>
ssize_t tun_read(int fd, uint8_t *buf, size_t cap);
ssize_t tun_write(int fd, const uint8_t *pkt, size_t len);
void    tun_close(int fd);
/* On a terminal a frame the kernel's side cannot take whole is never
 * waited for: its rest is kept and written by the next tun_read, tun_write
 * or tun_flush, and a packet that comes while a rest still waits is
 * dropped (-1, EAGAIN), so that no frame is ever cut short. tun_flush, once
 * a block, writes that rest; nothing on a TUN descriptor. */
void    tun_flush(int fd);

/* The rest of a frame, as each such terminal keeps it (here for the
 * tests). tun_tail_write: the frame f[0..n) on fd, after the rest of the
 * one before; n when it went whole or its rest is kept, -1 with errno
 * (EAGAIN: not one octet of it went, or a rest still waits; nothing of it
 * is kept). tun_tail_flush: the rest written as far as fd takes it; 0 when
 * none is left, 1 while some waits, -1 with errno (the rest dropped). */
#define TUN_TAIL_MAX (2 * 1516 + 8)     /* a whole frame, every octet escaped (ppp_hdlc.h) */
typedef struct { uint8_t buf[TUN_TAIL_MAX]; size_t n, off; } tun_tail_t;
ssize_t tun_tail_write(tun_tail_t *t, int fd, const uint8_t *f, size_t n);
int     tun_tail_flush(tun_tail_t *t, int fd);

/* An IPv6 TUN device (#7, srv/clat.c): `name`, up with that MTU, and the
 * route prefix/plen into it, so that what the kernel has for that prefix
 * (the callers' IPv6 /96, its masquerade undone) comes out of read(). IP
 * packets both ways, as tun_open's. Needs the TUN driver and IPv6. */
int tun_open6(const char *name, int mtu, const uint8_t prefix[16], int plen);

/* IPv4 address of an interface in host byte order, 0 if it has none. */
uint32_t if_address(const char *ifname);
/* the interface's hardware address into mac; 0, or -1 when it has none */
int if_mac(const char *ifname, uint8_t mac[6]);
/* The link of a network jack: 1 = up, 0 = no cable, -1 = not known; with a
 * link its speed in Mbit/s (0 = not known) and full duplex or not. `jack` is
 * "lan" or "wan" on a box with a driver for the jacks of its switch
 * (v90jacks.c). Without that driver "lan" is the interface itself, when the
 * kernel has a PHY for it, and not a fixed link to a switch. `sys` is where
 * sysfs is mounted. */
int if_jack(const char *sys, const char *ifname, const char *jack, int *mbps, int *full);

#endif
