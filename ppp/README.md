# ppp/: the PPP server

HDLC framing (`ppp_hdlc.c`), the option negotiation automaton (`ppp_fsm.c`),
the session (`ppp.c`: phases, the transmit path, the public calls), LCP
(`ppp_lcp.c`), PAP, CHAP-MD5, MS-CHAP v1 and v2 (`ppp_auth.c`), IPCP
(`ppp_ipcp.c`), CCP (`ppp_ccp.c`), multilink (`ppp_mp.c`) and the IP data path (`ppp_data.c`),
which share `ppp_int.h`; Van Jacobson header compression (`ppp_vj.c`); the
three compression algorithms CCP can agree on, Deflate (`ppp_deflate.c`),
MPPC (`ppp_mppc.c`) and BSD Compress (`ppp_bsd.c`); and encryption: MS-CHAP v1 or v2 with the MPPE cipher
(`ppp_crypto.c`, `ppp_mppe.c`). Portable C99, integer only, no allocation,
no OS calls.

The session has two halves. The link (`ppp_t`) is what belongs to one line:
framing, LCP, the login, the transmit buffer. The bundle (`ppp_bundle_t`) is
what belongs to the client whatever line it is on: IPCP and the addresses,
Van Jacobson's slots, CCP, the compressors and MPPE. Each `ppp_t` holds the
storage of one bundle and uses that one; with multilink a second link uses
the first one's.

This file is about the compression and encryption part: what was built, from
what, how it is bounded, and every place where the RFCs leave a choice. The
encryption readings are near the end, under "RFC 2759 / 3078 / 3079".

## Sources

Only these, kept in `refs/rfc/`: RFC 1962 (CCP), RFC 1979 (PPP Deflate),
RFC 1951 (the deflate format), RFC 2118 (MPPC), RFC 1977 (BSD Compress), RFC 1570 and RFC 1662 (the FCS), RFC 1994 (CHAP), RFC 2433
(MS-CHAP v1), RFC 2759 (MS-CHAPv2), RFC 3078 (MPPE) and RFC 3079 (deriving the MPPE keys), together
with RFC 1661 for the automaton. Other implementations were read for how they
behave; nothing was copied from them. Python's `zlib` module is
used as a black box in `test/zlib_check.py`; a real pppd 2.5.1 is used as a
black box in `srv/test/ns_pppd.c`, and its packet log is the source of the
"observed" remarks below.

## What is negotiated

`ppp_config_t.comp` is a mask of `PPP_COMP_DEFLATE`, `PPP_COMP_MPPC` and
`PPP_COMP_BSD`; 0
means CCP is not spoken at all and the protocol is rejected as before
(`[ppp] deflate = off`, `mppc = off`, `bsd = off`). CCP starts when IPCP may start (after
authentication) and never holds IP up: IP flows uncompressed until CCP
opens, and again whenever it closes.

The two directions are separate (RFC 1962 section 4, "Configuration
Options"): the option we Ack governs what the caller sends us, the option
the caller Acks governs what we send.

- Our request names one algorithm: Deflate (option 26) with our largest
  window first. A Nak with a smaller window is taken. A Reject of 26 moves us
  to the draft number 24, a Reject of that to MPPC (option 18, bits
  0x00000001), a Reject of that to BSD Compress (option 21, 10 bits; a Nak
  with 9 is taken), a Reject of that to an empty request: CCP then opens with
  nothing sent compressed towards the caller, which RFC 1962 allows.
- In the caller's request we Ack the first option we can use in the order
  Deflate 26, Deflate 24, MPPC, BSD Compress, and Reject the others in the
  same answer (pppd sends 26, 24 and BSD together and expects exactly that).
  BSD Compress is Acked with codes of 9 to 14 bits; more is answered with a
  Nak for 14 (pppd asks for 15).
- Encryption changes option 18. With `cfg.encrypt` 0 (the default, and
  what the daemon uses since 0.14) encryption is given on request: a caller
  whose option 18 carries MPPE key bits (0x20 / 0x40 / 0x80), and whose
  login was MS-CHAP (v1 or v2, so the keys are in hand), gets MPPE. With
  MPPC's bit asked as well it gets both, MPPC inside MPPE (item 30b), if
  `comp` has MPPC, else MPPE alone: Windows XP with
  "Require data encryption" and software compression on asks 0xe1,
  Windows 98 0x71 (0x31 with the 40-bit driver), and XP hangs up (error 742)
  on a Nak toward MPPC alone. Our own request carries MPPC's bit only after
  the client's has shown it, and drops it when the client Naks or Rejects it.
  Windows' unticked "Require data encryption" asks MPPC only (0x01), with
  or without "Require encrypted password", and keeps compression. That
  request ranks above any compression in it. With the keys in hand CCP waits (a
  Restart period at most) for the caller's first request before sending
  ours, so ours is MPPE, in the mode and key length asked, when the caller
  wants it: pppd with require-mppe ends the link on a server whose first
  request is anything else. A caller that asks later still gets it: our
  request becomes MPPE (sent at once if CCP is still negotiating, or by
  negotiating CCP again if our compression had been Acked); and from then
  on nothing goes in the clear
  either way, as with encryption required. A caller that asks for no MPPE
  gets compression and the clear, as before; one that asks without the
  keys (another login) is Nak'd down to MPPC's 0x00000001. With
  `cfg.encrypt` 1 (required) no compression is agreed alone (no Deflate, and
  MPPC only inside MPPE, as above), and we request and require
  128-bit MPPE (option 18, bit 0x00000040), or for a caller that has only
  shorter keys the strongest of 56-bit (0x80) and 40-bit (0x20) it has
  (Windows 9x/ME without the 128-bit upgrade), stateless (| 0x01000000) unless
  the caller wants stateful, as Windows does on a modem; and if MPPE is not
  agreed in both directions the link is closed rather than run in the clear. That path is detailed under "RFC 2759 / 3078 / 3079" below.

## Bounds

- RAM per port, `ppp_t` complete: 177256 octets on ARM (32-bit, EABI)
  and 177528 on a 64-bit host, with the window limit at 15
  (`PPP_DEFLATE_MAX_WBITS`); `dce_t`, which holds it, is 350736 and
  351808. The compressors of the two algorithms share a union, and so do
  the decompressors: of `ppp_t` the Deflate compressor is 146296 (the MPPC
  one, 32772, fits in it), the decompressors 8196 on ARM (MPPC's 8194;
  Deflate's is smaller, see below), and the Van Jacobson slots 4196. Multilink's
  fragments and their list are 16896 more, from `cfg.mp_get`, only while a
  second link is joined or a lone one sends packets in parts. The window
  limit is a compile-time constant:

  | `PPP_DEFLATE_MAX_WBITS` | compressor | `ppp_t` ARM | `ppp_t` host | HTML ratio | text ratio |
  |---|---|---|---|---|---|
  | 15 | 146296 | 177256 | 177528 | 3.30 | 3.04 |
  | 14 | 97144 | 128104 | 128376 | 3.18 | 2.96 |
  | 13 | 72568 | 103528 | 103800 | 3.03 | 2.86 |
  | 12 | 60280 | 91240 | 91512 | 2.87 | 2.73 |

  The ARM sizes are the compiler's layout for the ARM target (clang,
  `--target=armv5te-unknown-linux-gnueabi`), not a build for the unit.

  Windows 11, 10, 9 and 8 (what a peer may force by Nak) give 2.68, 2.35,
  2.16, 1.95 on the HTML sample and 2.59, 2.30, 2.14, 1.97 on the text one;
  MPPC gives 2.42 and 2.33. Ratios are octets of the IP packets over octets
  of the PPP information fields sent, on the two 300000-octet sample files
  cut into 1460-octet segments behind 40-octet headers. The unit has about
  21 MB free, so 15 is the default.
- The decompressor's window is set apart from that, by
  `PPP_DEFLATE_RX_MAX_WBITS` (default 12, 8 to `PPP_DEFLATE_MAX_WBITS`,
  `-D` to change it): the largest window we ask the peer to compress with
  towards us, and the size of the window `ppp_t` holds for it. At 12 the
  decompressor is 4096 octets of window and its state (4952 octets in all
  on a 64-bit host, 4948 on ARM), and shares its union with the MPPC
  decompressor's 8194, so the receive side costs no more than MPPC does;
  at 15 it was 33608. On the host `sizeof(ppp_t)` went from 201848 to
  176432 and `sizeof(dce_t)` from 375968 to 350560. What we send is
  unaffected: the compressor uses whatever window the peer asks for, up to
  `PPP_DEFLATE_MAX_WBITS`.
- BSD Compress takes 7 octets per code: 114688 for the 14 bits it compresses
  with, within the Deflate compressor's space, and 7168 for the 10 bits it
  decompresses with, within MPPC's. 12 bits from the caller would take 28672.
  15 bits towards the caller (229376) do not fit, and gain little: 2.81
  instead of 2.61 on HTML, 2.72 instead of 2.59 on text (packets as in the
  table above). At 10 bits, as the caller sends: 1.46 and 1.65; at 12, 2.06
  and 2.11.
- Time. `ppp_deflate_compress` examines at most `effort.work` candidate
  strings for one packet (default 10000, at most 24 per position); when the
  allowance is used up the rest of the packet is coded with the first
  candidate only. Once 384 octets in a row have found no match, the rest
  of the packet is not searched (its strings still go into the history),
  and a packet that looks incompressible does not get a dynamic code
  built for it. Measured with qemu-arm instruction counts: about 225
  instructions per input octet on HTML, 238 on text, 262 on random octets
  (from before the 384-octet cutoff, which on the host halved the cost of
  random octets), and 374 (562000 for one 1500-octet packet) on the worst
  input found, long runs of near-repeats built to keep every hash chain
  full; the decompressor about 85 per output octet. MPPC: about 72 per
  octet each way. On top of that `ppp_data.c` gives the compressor a
  budget of `PPP_COMP_RATE` (40, or `comp_rate`) octets per millisecond
  per port, refilled by `ppp_tick` up to one full-size packet. It covers
  everything CCP can agree on for our direction, MPPE encryption included:
  while the budget is used up `ppp_send_ip` answers `PPP_ERR_FULL` and the
  packet waits with its owner, to be sent after a later tick. Nothing goes out uncompressed
  for want of budget. 40 kB/s at 225 instructions is 9 million
  instructions a second per port.

## Readings

Where an RFC is silent or can be read two ways, this is what was chosen.

RFC 1962 (CCP):

1. More than one option in a request. Section 4 lets a peer list several
   algorithms and leaves the pick to the receiver; it does not say how the
   pick is told. We Ack by rejecting all but one in a Configure-Reject, and
   Ack the request that then comes with one option. In our own request we
   list one algorithm at a time.
2. Reset-Request and Reset-Ack (section 3.6) are used for every algorithm.
   The identifier of the Reset-Ack copies the request. A Reset-Ack that
   answers nothing is ignored.
3. A Reset-Request that is not answered is repeated after the restart time,
   three times; after that CCP is taken down and negotiated again
   (the RFC only says the request "may be retransmitted").
4. Packets compressed before a reset are useless to the peer once it has
   asked for the reset. On a Reset-Request we take the compressed frames
   that are still waiting in our transmit buffer back out, and the Reset-Ack
   goes right behind the frame being sent. Likewise our own Reset-Request
   jumps the queue. Without this a V.22 line without error control spends
   half a minute sending frames that will be thrown away.
5. On lines without error control the time to wait for the Reset-Ack is set
   by the caller of the library (`comp_reset_ms`; `dce.c` adds the time one
   full-size frame takes each way), and `ppp_set_comp_queue` limits how much
   compressed data may wait in the transmit buffer, so a reset never has
   more than about a fifth of a second of stale frames in front of it.
6. Protocols compressed: IP only (0x0021). Section 2 forbids LCP and the
   control protocols; we also leave out everything else we do not carry.
7. A compressed packet (0x00FD) received while no decompressor is agreed
   is dropped silently when CCP is opened with an empty option list and
   answered with a Protocol-Reject when CCP is not spoken.
8. CCP going down (Terminate, renegotiation, a Configure-Request while
   opened) stops compression at once in both directions and leaves IPCP
   alone. The counters of the session survive it.
9. The compressed frame must fit the peer's MRU (section 2 "Padding" and
   RFC 1661): a packet whose compressed form with its header would be
   longer than its native form or than the MRU is sent in its native form.

RFC 1979 (Deflate):

10. Option length. Section 3 draws a four-octet option {type, 4, method and
    window, check}; that is what we send and the only length we accept, and
    every implementation read uses it.
    Method must be 8 and the check field 0, anything else is Nak'd with our
    values.
11. Window field. The window is `((w - 8) << 4) | 8`, w from 8 to 15. A peer
    that asks for 8 gets 8: the decompressor and the compressor here work
    with a true 256-octet window, so the well-known trouble other
    implementations have with that size does not arise on our side. If a
    peer Naks our 8 upward we follow.
12. The window a peer names in its request is the window of the compressor
    it will run towards us, and so the size our decompressor must keep; the
    window in the request the peer Acks is the one our compressor may use.
    We use a smaller one than allowed when `PPP_DEFLATE_MAX_WBITS` is
    smaller. Our own request asks for `PPP_DEFLATE_RX_MAX_WBITS` (12) and a
    Nak down from it is followed; a Nak up from it (a peer that will only
    compress with a larger window) moves us to the next option, the draft
    number 24 at the same window, then MPPC, then no compression towards
    us. The other direction and the link are not affected. A peer that
    Acks our window and then reaches further back is out of step: the
    packet is dropped and a Reset-Request goes out, as for any other
    error. (The RFC's wording "window size the sender is prepared to
    receive with" was checked against pppd: `deflate 12,10` makes it ask for
    12 and Nak our 15 down to 10, and both directions then decode.)
13. Sequence number (section 2.1): two octets, starts at 0 after the
    negotiation and after every reset, and counts every packet that went
    through the compressor, whether it was then sent compressed or in its
    native form (see 14; the receiver counts the native ones the same way).
    A packet with the wrong number means loss: it is dropped, a
    Reset-Request goes out, and compressed packets are dropped until the
    Reset-Ack.
14. What enters the history. Section 2.1 says the protocol field is
    compressed with the information; "Data Expansion" says an incompressible
    packet is sent as it is and still enters the history on both sides. We
    take this to hold for every packet of a protocol in the range 0x0000 to
    0x3FFF, except 0x00FD and 0x00FB, that is received while Deflate is on
    (we ourselves send only IP that way), and not for control protocols. The history gets the protocol in the same
    form the compressed packet would carry it.
15. Protocol field inside the compressed data: sent in one octet when the
    number allows it, whatever LCP agreed for the outside; both forms are
    accepted on receive.
16. End of a packet. The compressor ends each packet with an empty stored
    block cut after its three header bits and the padding (the four octets
    00 00 FF FF are not sent, section 2.1). The decompressor accepts any
    sequence of stored, fixed and dynamic blocks and requires the data to
    end exactly at that point; a block with BFINAL set, data left over, a
    distance beyond the window or a packet over the MRU is a decode error
    and leads to a Reset-Request.
17. The draft option number 24 is offered only after 26 was rejected, and
    accepted from a peer that offers only it. The packet format is the same.

RFC 1951:

18. Block choice. One block per packet: dynamic codes unless the fixed
    codes are shorter (short packets); stored blocks are never used because
    the native form does that job. Code lengths are limited to 15 and 7 by
    halving the counts and building the tree again.
19. A dynamic block with a single distance code or none is written with two
    one-bit distance codes, so that the code is complete and no decoder has
    to know the exception of section 3.2.7. The decompressor rejects
    over-subscribed codes, accepts incomplete ones, and treats a bit
    pattern that has no symbol as a decode error.

RFC 2118 (MPPC):

20. Bit order: most significant bit first, as the examples of section 4
    imply. The last octet is padded with zero bits.
21. Header bits (section 3.1): A (0x8000) history flushed before this
    packet, B (0x4000) packet starts at the front of the history, C
    (0x2000) compressed, D (0x1000) is MPPE and must be zero where MPPE was
    not agreed; there a packet with D set is a decode error. The low 12 bits count every packet we send
    with the header, wrapping at 4095.
22. Wrap of the history: when a packet would end at octet 8190 or later of
    the 8192, the compressor goes back to the front and sets B (Windows does
    the same, and XP refuses a packet that ends on the last octet); the old
    contents behind the new packet stay usable for copies. After a flush
    the packet is at the front too, and A and B are set together. The
    compressor never codes a copy that reaches across the front. The
    decompressor treats the history as a ring, which accepts both
    readings of what lies "before" the front.
23. Expansion (section 3.2 "Packet Expansion"): a packet that would grow is
    sent with C clear, uncompressed behind the header, and the history is
    flushed (A on the next packet). It does not enter the history. If even
    that form exceeds the MRU, the packet goes out as native IP without any
    header, which every PPP accepts while CCP is open.
24. Protocol field inside the packet: always two octets when we send (the
    RFC says the protocol field is compressed "if negotiated"; two octets
    are valid either way); one or two accepted.
25. Synchronization (section 3.1 "Coherency count"): a jump in the count
    means loss. We drop the packet, send a Reset-Request and drop packets
    until one arrives with A set. We also send a Reset-Ack when we get a
    Reset-Request, in addition to flushing and setting A, because RFC 1962
    asks for one; the RFC 2118 text makes the A bit the answer. A peer that
    never sends a Reset-Ack is therefore fine: the Reset-Request is repeated
    only when a packet without A arrives after the waiting time, never
    while the peer is silent, and never leads to a renegotiation.
26. The option is four octets of supported bits, 0x00000001 for MPPC. The
    other bits are encryption (MPPE); the MPPC module itself never Acks them,
    and they are handled one layer up in `ppp_ccp.c` (see below).

RFC 1977 (BSD Compress):

- The packet in the dictionary is the Protocol field, in one octet where
  that is possible, and the information (section 2.1). Codes go most
  significant bit first and the last octet is padded with ones.
- Every packet that is not compressed but could have been (protocols 0x0001
  to 0x3FFF, without 0x00FB and 0x00FD) counts in the sequence number and
  goes into the dictionary of both ends. We only send IP this way.
- The RFC's text does not say when a full dictionary is cleared; its
  appendix does, and since both ends have to come to the same answer when a
  packet goes out in its native form, that is what is followed: a look at the
  ratio every 10000 octets, clear when it is worse than at the look before or
  below 1. In a compressed packet the code CLEAR (256) says it, and only as
  the last code; a packet that has it anywhere else is a decode error.
- A code that the dictionary does not have yet, or a packet that comes out
  longer than the MRU, is a decode error: Reset-Request, as for Deflate.
- The number of codes in one list of the dictionary is at most 256 whatever
  the data, which bounds the time for a packet made to be slow.

RFC 1570 (LCP extensions) and RFC 1172 (the older IPCP option):

- Self-Describing-Padding (LCP option 10) is Acked with a Maximum of 1 to
  255 and never asked for. The caller then takes pads off compressed packets
  (0x00FD) and multilink fragments (0x003D), the protocols whose documents
  speak of padding. Such a frame whose last octet is 1 to the Maximum gets
  one more octet, a 1. The MRU counts it, so on such a link we send packets
  one octet shorter than the caller's MRU. No other frame is padded.
- Compound-Frames (15) is Acked only together with option 10. It allows
  several packets in a frame; we send one in each. Where FCS-Alternatives (9)
  is agreed as well, every frame gets the pad octet 1 (RFC 1570 2.4) and none
  goes without an FCS.
- Time-Remaining (code 13) is taken and not answered, as Identification is.
- IP-Addresses (IPCP option 1) holds the caller's address and then ours. A
  request with the wrong ones, or 0, gets a Nak with both. It is Rejected
  when IP-Address (3) is in the same request, and where there is no address
  to give. We never send it (RFC 1332 3.1).

RFC 2759 / 3078 / 3079 (MS-CHAPv2 and MPPE):

27. MS-CHAPv2 (`ppp_crypto.c`) is offered through LCP as CHAP with algorithm
    0x81. On the caller's 49-octet response we form the NT-Response from the
    MD4 of the password in UTF-16LE (the configured secret is UTF-8 and is
    decoded, surrogate pairs included, which is what a Windows client
    hashes), check it, and answer "S=" and the 40-hex authenticator. A
    Failure is "E=691 R=0 C=<32 hex> V=3 M=..." (RFC 2759 section 6; no
    retry is offered, the C= challenge is sent because the format has it).
    An unknown user is hashed with an empty secret, so the answer takes as
    long either way. The vectors of RFC 2759 section 9.2 are in
    `test/test_crypto.c`.
28. Authentication fallback. A peer that Naks our method gets its own
    suggestion if we allow it, otherwise the strongest method left:
    the MS-CHAP not yet tried, then CHAP-MD5, then PAP; never straight to
    PAP and a password in clear. With encryption required there is no
    fallback past MS-CHAP: MPPE is keyed from it, so a refusal ends the
    link before any password is sent.
28a. Which MS-CHAP goes first (since 0.14.1). MS-CHAPv2, except for Windows
    98: its Dial-Up Networking Acks MS-CHAPv2 and logs in, then cannot make
    MPPE keys from it and hangs up after the Success (error 742; its own PPP
    log says "Login was successful" then "Remote access driver is shutting
    down"), so a Nak-driven fallback never reaches v1 for it. It is known
    by its first LCP request, which is exactly ACCM, magic, PFC, ACFC and
    callback by CBCP (13, operation 6), in that order and nothing else;
    set to use two modems it also has an MRRU of 1500 and an endpoint
    discriminator of class 1 with 16 octets. Windows XP's MRRU is 1614,
    pppd asks for no callback. With both MS-CHAP versions allowed, our first LCP request
    waits for the caller's (a second at most; callers send theirs at once)
    and offers v1 first for that shape, v2 for anything else
    (`ppp_counters_t.win98` says which). Linux pppd must get v2: 2.5.0 to
    2.5.4 receive with an all-zero key after v1 (`mppe_set_chapv1` hands
    one buffer to `mppe_set_keys` as both keys, which zeroes it between the
    copies; fixed in 2.5.5) and no pppd does 40-bit MPPE after v1.
28b. MS-CHAP v1 (RFC 2433, algorithm 0x80): an 8-octet challenge; of the
    49-octet response only the NT one (flag 1) is taken, as the LAN Manager
    one alone proves only the password upper-cased and cut to 14 octets; a
    plain Success, "E=691 R=0" on a failure. Its MPPE keys (RFC 3079
    section 2) are the same both ways: 128-bit from SHA1 of the NT hash's
    hash twice and the challenge, 40/56-bit from the first 8 octets of the
    LAN Manager hash (no challenge in them: Microsoft's design, and all
    Windows 98 does). The RFC's printed 128-bit InitialSessionKey has a
    typo ("ac ca" for "ac c1"; its own next line has c1). Vectors of RFC
    2433 Appendix B and RFC 3079 2.5 are in `test/test_crypto.c`.
28c. A login checked elsewhere first (`check_cb`, since issue #36: the
    daemon's RADIUS client). Each PAP request or CHAP Response is shown to
    `check_cb` once, as the peer sent it (with our challenge for CHAP), and
    may be left pending. The verdict comes through `ppp_auth_done`: an
    accept (MS-CHAPv2 needs the server's authenticator response, else it
    counts as a reject: the peer checks it; the MPPE keys come with it,
    v1's as the LAN Manager key and the NT hash's hash, from which the
    128-bit start key is made here with our challenge), or a reject or no
    answer, after which the user table checks the same login, so a user of
    ours always gets in. Meanwhile a repeated CHAP Response is dropped, a
    repeated PAP request only moves the identifier of the answer to come,
    no challenge is resent and no login timer runs (the owner answers
    within its own tries). Verdicts carry a serial, numbered from a random
    start each session; one for a login that is gone is ignored. What
    cannot be sent whole stays here: a name over 63 octets, a PAP password
    over 128, a CHAP Value of the wrong length, an MS-CHAP v1 answer
    without the NT response. `ppp_counters_t.auth_via` and `auth_result`
    say who decided.
29. The MPPE keys (RFC 3079) come from the NT-Response and the hash of the
    NT-hash: the master key, then a send and a receive start key (the
    server's assignment). Each direction's first session key is
    GetNewKeyFromSHA(start, start), truncated, no RC4 (RFC 3079 3.3; the
    "session key" of its 3.5 samples, whose 128- and 40-bit RC4 lines
    reproduce; the one 56-bit line is inconsistent in the RFC itself). A key
    change (RFC 3078 7.3) is GetNewKeyFromSHA(start, current), truncated,
    then RC4-encrypted under itself; then the short keys are forced (40-bit:
    D1 26 9E; 56-bit: D1).
30. MPPE on the wire (`ppp_mppe.c`), stateless (bit H, 0x01000000) with
    the Linux kernel's schedule, which is what pppd and Windows VPN clients
    do: the coherency count starts at 4095,
    and a key change comes before every packet, the first one (number 0)
    included -- so no packet is ever sent under the initial key. The header
    is A (FLUSHED, always) | D (ENCRYPT) | the 12-bit count, then RC4 of the
    protocol field and the packet. The receiver makes one key change per
    count since the last packet, stepping over lost ones, up to
    `PPP_MPPE_WINDOW` (2047, under half the counts, as the kernel does); a
    count at or behind the last one (a replay) or further ahead is dropped
    and changes nothing. The key changes for a run of lost packets are paid
    out of a credit (8 a packet, at most 64 saved): a run longer than the
    credit is caught up on over the next packets (the receiver steps as far
    as the credit goes and drops the packet), so a long burst of loss is
    always followed, while a peer that jumps ahead in every packet costs
    only the credit. After `PPP_MPPE_LATE_FOLLOW` (16) packets in a row past
    the window their count is taken as a longer loss and followed the same
    way. A count that stays the same leads nowhere: after
    `PPP_MPPE_LATE_MAX` (32) such packets in a row the link ends with
    `PPP_END_MPPE_LOST`. A frame
    without D is refused. One key length both ways: we offer 128-bit (S,
    0x40) and accept 56-bit (M, 0x80) or 40-bit (L, 0x20) only from a peer
    whose request or Nak shows it has nothing longer (its strongest); the
    short keys are the first 8 octets of the master start keys, forced as
    in 3.4 (RFC 3079 3.3; the kernel does the same). Should the two
    directions be Acked at different lengths (a peer that showed its short
    keys only after Acking our 128-bit request), CCP is negotiated again
    before anything is keyed. A Nak (one frame anyone on the line could
    inject) never takes the length below the strongest of the peer's own
    request. On request (the default) our first request follows the
    caller's, key length included; with encryption required it is 128-bit
    alone, as when Windows XP and 11 were confirmed against it, and a
    Windows 9x/ME client Naks it down. The short keys' packets are checked
    against a reference written apart (`test/test_mppe.c`,
    test_short_vectors; its 40-bit initial key is RFC 3079 3.5's), and
    `srv/test/ns_pppd.c` runs a `require-mppe-40` call against the
    kernel's `ppp_mppe`.
    56-bit alone is never named, in a request or a Nak, to a peer that has
    not named it itself (Windows 98 has no such keys). Where a login allows
    40 and 56 we ask for 40 first; where it allows only 56 our request waits
    for the peer's, and the option of a peer without them is Rejected.
30a. Stateful MPPE (H clear; RFC 3078 7.2, 8.2), per direction, which is
    the only mode a Windows client does on a modem or PPPoE link (issue #6;
    Windows does stateless on its VPN links only). We ask for stateless
    first, take stateful when the peer Naks toward it, and once the peer has
    asked for stateful we ask for it too. One RC4 stream runs from packet to
    packet; the first packet (count 0) is under the initial key with no
    FLUSHED (as the kernel sends it); the key changes on flag packets (count
    ending in 0xFF), which we send FLUSHED. FLUSHED received means "RC4 again
    from the current key", not a key change (RFC 3078 3; Windows sets it on
    its first packet and after a Reset-Request, and not on its flag
    packets). A gap in the counts puts the receiver out of step: one CCP
    Reset-Request, everything dropped until a FLUSHED or flag packet, then
    one key change per flag packet missed. A Reset-Request from the peer is
    answered with a Reset-Ack: RFC 1962 asks for one, and the Linux kernel's
    receiver drops every packet until it comes. A peer that Code-Rejects it,
    as Windows does, gets no more of them. The next packet has the next
    count and FLUSHED, and RC4 starts again from the current key (8.2). So
    after each reset the start of one key's stream encrypts two packets (RFC
    3078 section 9); stateless mode has a new key for every packet and never
    does this.
    `test/test_mppe.c` starts from RFC 3079's own "test message" sample
    (exactly a stateful packet 0); `test/test_ccp.c` has a Windows client
    modelled apart from ppp_mppe.c. The per-packet vectors in `test/test_mppe.c` and
    `test/test_crypto.c` come from a separate reference (Python's SHA-1 and
    an RC4 written apart from ours) that reproduces RFC 3079's samples, and
    `srv/test/ns_pppd.c` runs a whole call against pppd with
    `require-mppe-128` and the kernel's `ppp_mppe`.
30b. MPPC and MPPE in one packet. The Protocol field and the packet are
    compressed (RFC 2118), then encrypted (RFC 3078), behind one header of
    two octets with one count; A stands for both, history and RC4 started
    afresh. Each direction has MPPC or not by its own request. Stateless:
    every packet has A, so each is compressed on its own. Stateful: the
    history runs on, and is started afresh with A on the first packet, on
    each flag packet, after a Reset-Request and after a packet that would
    grow. That one goes encrypted with C clear, and the next one has A
    (RFC 2118 section 3). In stateful mode A starts RC4 again from a key that
    has been used, so several packets are encrypted with the same key stream
    (RFC 3078 section 9), and whoever records the call can learn something
    of their contents; stateless mode has a new key for every packet and is
    without this. A stateful receiver that has lost a
    packet waits for A: a flag packet alone brings the key, not the history.
    A packet that decrypts but does not decompress counts as lost.
    `test/test_ccp.c` runs this against a far end written apart from ours
    (`test/far_mppx.h`), at every key length, stateless and stateful, with
    loss, and with one packet worked out in Python. Windows XP asked for both
    over a simulated modem, and its packets and ours were read at both ends.
31. Fails closed. With `cfg.encrypt`: CCP offers and accepts option 18 with
    MPPE, 128-bit or the short keys above, and MPPC only inside it (30b), so
    there is no Deflate or MPPC alone to fall back to; if MPPE is not agreed in both
    directions when CCP opens, if the peer Protocol-Rejects CCP, if the login
    gave no keys, or if MPPE is still not up after CCP's whole retry span
    (restart time times one more than Max-Configure), the link is ended with
    `PPP_END_ENCRYPT_REQUIRED`. Meanwhile no cleartext IP is sent
    (`ppp_send_ip` refuses) or accepted (dropped and counted).
    A login checked elsewhere (`ppp_login_done`) can require the same for
    its user and limit the key lengths (`mppe_required`, `mppe_lens`); that
    holds until LCP goes down. An IP packet
    must fit the peer's MRU with the 4 octets MPPE adds
    (`PPP_MPPE_OVERHEAD`); the daemon sets an encrypting port's TUN MTU that
    much below the smaller MRU of the two, so that the kernel fragments a
    larger packet or tells its sender.
32. A CCP re-open does not re-key. Starting the schedule again from the
    master key would reuse the keystream, so MPPE is keyed once per
    authentication. The RFCs do not say what a new CCP negotiation means for
    MPPE that runs. When a client begins one and both options come out as
    they were, key, count and history go on where they were, as in Windows
    XP; with any other option the link ends. No IP packet goes or is taken
    in the clear in between. The usual cause is an Ack of ours that came
    late: a Windows client then asks again under a new identifier. A copy of
    the peer's last Configure-Request (same identifier, same option), sent
    before our Ack arrived, is not a re-open: it gets its Ack again. A bad or
    short MPPE frame is dropped and counted; stateless, never answered with a
    Reset-Request; stateful, only out of step (30a), and a Reset-Request
    never leads to a CCP renegotiation. The keys of a login are wiped when
    LCP goes down.
33. What the caller asked for on option 18 is kept (`mppe_peer_req`)
    whether or not we encrypt, so a call that ends because the caller
    wanted MPPE and did not get it (Windows error 742) shows its request
    in the log.
34. A trace (`cfg.trace`, optional) of every control packet each way (any
    protocol from 0x8000: LCP, PAP, CHAP, IPCP, CCP), never IP: the time
    since `ppp_init`, the protocol, up to `PPP_TRACE_MAX` (64) octets from
    the Code octet, and the whole length. No password, challenge answer or
    name reaches a log: the content is given only where it is known (the
    options of LCP, IPCP and CCP, CBCP's fields, magic numbers, the error
    number in Windows' Terminate-Request). PAP, CHAP, any protocol or code
    we do not have (SPAP, EAP), text in an LCP packet and a packet repeated
    in a Protocol-Reject or Code-Reject give their 4-octet header only.
    Received packets are traced on arrival, before they are judged.
    Configure-Nak and -Reject replies, like every other packet we send, fit
    the peer's MRU (whole options, as many as fit; the peer asks again
    without them).
35. Van Jacobson TCP/IP header compression (RFC 1144; `ppp_vj.c`), IPCP
    option 2 with protocol 0x002d (RFC 1332 3.2), each way on its own. Our
    request offers it with Max-Slot-Id 15 (16 slots) and Comp-Slot-Id 1;
    the peer's, in RFC 1332's form or RFC 1172's older 4-octet one, is
    Acked with any slot count (we use at most 16) and its Comp-Slot-Id
    honoured (0: every compressed packet names its slot). Any other
    compression protocol (RFC 2507's IPHC, 0x0061) is Rejected; a Nak
    toward one drops ours. `cfg.no_vj` turns it off both ways. A TCP
    datagram goes as 0x002d (only what changed: a few octets for an echoed
    keystroke) or 0x002f (whole, its slot in the protocol field: a new
    connection, a resend, changed options); anything else as 0x0021.
    VJ works on the datagram, before CCP: what it makes is compressed or
    encrypted like IP, and under MPPE a cleartext VJ packet is dropped
    like cleartext IP. After a frame lost on the way in (a bad FCS, an
    abort, an overlong or short frame, one the decompressor or MPPE could
    not use) compressed packets are tossed until one names its slot or an
    uncompressed one comes (RFC 1144 4.2); the sender's TCP resends what
    was lost, which goes uncompressed and puts the slot right. A packet
    that cannot be sent keeps the compressor's slots as they were. VJ that
    was not agreed is Protocol-Rejected; a Protocol-Reject of VJ from the
    peer stops it towards the peer. Counters: `vj_tx_comp`,
    `vj_tx_uncomp`, `vj_rx_comp`, `vj_rx_uncomp`, `vj_errors`, and the
    slots agreed each way. `test/test_vj.c` rebuilds long mixed streams to
    the octet and fuzzes the decompressor; `srv/test/ns_pppd.c` runs every
    call against pppd and the kernel's slhc with it on (and one with
    `novj`).

## FCS-Alternatives (RFC 1570 2.1)

The caller's option 9 names the checksums it takes at the end of a frame, so
it governs what we send. Our own request never has it: the caller always
sends the 16-bit FCS.

- Every mix of 1 (none), 2 (16-bit) and 4 (32-bit) is Acked. Other bits, or
  0, are answered with a Nak naming those of the three that were asked, or 2;
  a value that is not one octet long is Rejected.
- 16-bit where the caller takes it, 32-bit where it takes that and not the
  16-bit one. With 1 alone, frames that need a checksum have the 16-bit one.
- No checksum only on a whole IPv4 packet or its first fragment, sent as
  0x0021, with a TCP or a UDP checksum of its own. LCP, the login, IPCP, CCP,
  Van Jacobson's packets, compressed and encrypted ones, fragments of
  multilink, and with a compressor on every packet, keep theirs.
- It holds from Opened until LCP goes down, for LCP's own packets too. While
  the caller may still expect only the 32-bit one, a Configure-Request or
  Terminate-Request of ours goes twice with the same identifier, first with
  the 32-bit FCS, then with the 16-bit one (2.1.1).
- Each link of a multilink bundle has its own.
- A 32-bit FCS is computed in a pass of its own before the frame is escaped.

## Multilink (RFC 1990)

Off unless `cfg.multilink` is set; then every option of it is Rejected.

- Our request carries the MRRU, 1500, and our endpoint discriminator, never
  the short sequence number option; a Nak that asks for that one gets it. In
  the peer's request an MRRU below 68 is Naked with 1500, and either number
  format and every discriminator is taken. Fragments are sent only where
  both MRRUs were agreed, and taken where the peer has Acked ours.
- A second link joins when both have multilink and a login, the names are
  the same and the discriminators too (none, or the null class, on both is
  the same). It ends with `PPP_END_LINKS` when its user may have no more
  links, and with `PPP_END_MEMORY` when `cfg.mp_get` has no memory for the
  fragments; the first link goes on as it was. A client with another name or discriminator gets a session of its
  own. Keys, addresses and compression stay those of the first link.
- LCP, the login, IPCP and CCP go without a multilink header, IPCP and CCP
  on the first link. IP packets, after compression and encryption, get one
  once a second link has joined, and keep it when one of the two has gone.
  Before that only a packet longer than the link's MRU has one, and goes in
  fragments.
- The longest IP packet (`ppp_session_mru`) is the peer's MRRU as agreed on
  the first link, which is the MRU of the bundle (section 5.1.1). It is the
  same before a second link joins, with it and after either has gone. A
  joining link must offer the same MRRU; when it offers another one, that
  is not used.
- The first fragment has number 0. After a link has joined, a fragment is
  sent out on the old link before any goes on the new one (section 6), and
  that one waits until the client has used it, a second at most: a client may
  drop what comes before it has put the link into its bundle.
- A packet is cut so that both links are done with what they hold at the same
  time (`ppp_set_line`); less than 64 octets are not split off, and a small
  packet goes whole. Empty fragments are never sent, but taken.
- Received fragments are kept in the order of their numbers, 16384 octets and
  64 of them, in memory from `cfg.mp_get` that goes back with `cfg.mp_put`
  when the session ends. A missing one is given up when every link has gone past it
  (section 4.1), when the room is used up, or after 3 seconds; then a link
  that has sent nothing meanwhile is not waited for until it does. Duplicates
  and numbers already given up are dropped; after 64 of those in a row the
  peer's new count is followed. Of LCP only echoes, Discard-Request and
  Protocol-Reject are taken out of fragments.
- When a link goes, the other one carries the session on with the state it
  had. Windows 98 has its addresses on its first link only: when that one
  goes, the other one is ended.
- No BAP or BACP (RFC 2125).

## Windows callers: assumed, not tested

No Windows dial-up client was available. The code assumes, from RFC 2118
and the behaviour described in it:

- the client requests option 18 alone, with 0x00000001 or with encryption
  bits added; it rejects options 26 and 24 with a Configure-Reject (it does
  not Nak them), and Acks option 18 with 0x00000001 in our request;
- it accepts a Nak that reduces its encryption bits to 0x00000001 unless
  the user demanded encryption, in which case it gives up CCP or the call;
- it resynchronizes on the A bit and may or may not send a Reset-Ack;
- it accepts native IP packets while MPPC is on;
- with encryption, it authenticates with MS-CHAP (v1 on Windows 98),
  requests option 18 with stateful MPPE (H clear; 0x60 for "require",
  0x40 for "maximum strength"; with software compression on XP asks 0xe1,
  Windows 98 0x71, or 0x31 with the 40-bit driver), Naks our stateless request down to
  stateful, derives the same keys, and sends every IP packet encrypted with
  the ENCRYPT bit and a rising coherency count (30a). This was learnt the
  hard way: 0.8.0 offered stateless only and no Windows caller could
  encrypt (issue #6: errors 742, 628, and "optional" calls dropped after
  CCP's retry span). Windows 9x/ME without the 128-bit upgrade has 40-bit
  keys only; up to 0.13 they were refused (error 742), and since 0.14 they
  are taken (31). Stateful Windows behaviour is from RFC 3078 and a
  2011 linux-kernel report of Windows XP/7 PPPoE clients against pppd.

The models of these in `test/pppc.c` (`PPPC_CCP_WINDOWS`,
`PPPC_CCP_WINDOWS_MPPE`) encode exactly these assumptions and nothing more.
MS-CHAPv2 and MPPE are also checked against a peer not written here:
`srv/test/ns_pppd.c` makes a whole call to the daemon from pppd 2.5 with
`require-mppe-128`, through the Linux kernel's `ppp_mppe` (whose key
schedule was itself matched against Windows), and moves files both ways
over TCP. Since 0.14.1 real Windows 98 SE and XP clients have been run
against the daemon (on the ISP's rig, through a modem bridge): with and
without "Require data encryption", MPPE at 40 and 128 bits, pings and a
web page across.

## Tests

`make test` (host), `make test-arm` (qemu, shortened runs; `ARM_ARGS=` for
the full length), `make bench` (ratios on the sample files).

- `test/test_deflate.c`: bit-exact vectors, every block type, all window
  sizes, 100000 packet round trips of mixed traffic, the effort bound,
  garbage and truncated input.
- `test/zlib_check.py` with `test/comp_tool.c`: our compressor's output
  inflated by Python zlib with a kept history, zlib's sync-flushed output
  (all levels and strategies, windows 9 to 15) decoded by our decompressor.
- `test/test_mppc.c`: vectors for each literal and copy encoding class, the
  history wrap, the count wrap at 4095, expansion, garbage.
- `test/test_bsd.c`: hand-made code patterns, a second plain reader, the
  clearing of the dictionary, packets in their native form, garbage. The
  coder was also compared with the decoder of the ppp package (pppdump of
  ppp 2.4.9): the same state after each of 3000 packets at every code size.
- `test/test_ccp.c`: the negotiation table (pppd, old pppd, small windows,
  Windows with and without MPPE, unknown options, rejects, Naks), data both
  ways, resets, loss, renegotiation, MRU limits, the processor budget, and
  the MPPE path: a full encrypted session, the fail-closed cases (peer
  refuses MPPE, cleartext refused in and out), and a CCP re-open, which goes
  on with the same key and count or ends the link.
  Also MPPC and MPPE in one packet, against `test/far_mppx.h`.
  The same with `test/far_step.h`, a model of how Windows 98 and XP keep in
  step (one key change however many are due, a Reset-Request for every packet
  out of step), with flag packets, resets and their answers lost.
- `test/test_ppp.c`, `test/test_hdlc.c`: also every value of option 9 with a
  receiver that tells the FCS of each frame, damaged frames, the change back
  to the 16-bit FCS. pppd has no option 9, so there is no run against it.
- `test/test_mp.c`: multilink with two links and a strict scripted client:
  the options, who may join, equal and unequal speeds, fragments of any size,
  empty, twice, in disorder and lost, both number formats, a line that drops
  and comes back while MPPE, MPPC inside MPPE or Deflate runs, the longest
  packet with one link and two, no memory for the fragments, and any fragments at random.
- `test/test_crypto.c`: the RFC 2759 and 3079 vectors (NT-Response,
  authenticator, master and session keys).
- `test/test_mppe.c`: the RFC 3079 RC4 sample, round trips at 128/40/56-bit,
  loss recovery, and a plaintext frame refused.
- `test/test_e2e.c`: client and server over the HDLC framing with loss.
- `test/interop_kos.c` (`make test-kos KOS_ADDONS=<KallistiOS>/addons`,
  host only, not in `make test`): KallistiOS libppp, the Dreamcast's PPP
  stack (openMenu), built from a KallistiOS checkout's own sources against
  `test/kos_shim` and run against the server over a simulated 33600 bit/s
  line: openMenu's 5 s of silence, early frames lost or still waiting in
  the console's buffer, a lost frame. Issue #113: libppp Acks both copies
  of a retransmitted request, and once it has Acked our ACCM of 0 it sends
  everything bare, its LCP too; a copy of an answer is now discarded
  (`ppp_fsm_t.answered`) and before LCP is Opened only the octets our own
  ACCM maps are removed.
