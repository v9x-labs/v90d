# v90d/cfg: configuration, status and settings over HTTP

Four small pieces for the telephony daemon, each working on caller-owned
structs with no allocation, no globals and no floating point:

| File | What |
|---|---|
| `config.h`, `config.c` | configuration file format, strict loader, canonical writer, atomic save |
| `status.h`, `status.c` | the status struct the daemon fills in, HTML and JSON renderers |
| `settings.h`, `settings.c` | the settings form: HTML page and decoder of the posted form |
| `httpd.h`, `httpd.c` | non-blocking HTTP/1.0 server for the status views and the settings form |
| `sbuf.h`, `sbuf.c` | bounded string builder used by all four (internal) |
| `page.h`, `pagetop.c` | what the pages share: style sheet, script, and the frame at the top of each (internal) |
| `v90d.conf.example` | the example file below, loaded by the tests |

Portable C99 and POSIX sockets, written from the RFCs (1945 for HTTP, 7617
for Basic authentication, 8259 for JSON). `make test` runs the host tests, `make test-arm` the same tests
cross-built for the ARM926 target under qemu, `make clean` removes `build/`.

## Configuration file

Plain ASCII, line oriented:

- `# comment` or `; comment`: a whole line. There are no trailing comments,
  everything after the `=` is the value.
- `[section]` opens one of `network`, `ppp`, `modem`, `line`, `status`,
  `log`, and the others config.h lists (`dialout` and `radius` among them).
- `key = value` sets a key of the open section. Blanks around names and
  values are ignored.
- Every key may appear once, except `user` (up to 16 times).
- Lines are at most 640 characters, the file at most 18432 bytes, line ends
  are LF or CR LF.

The loader is strict: an unknown section or key, a repeated key, a malformed
or out-of-range value, a byte outside printable ASCII, all stop the load with
a message of the form `file:line: [section] key: what is wrong`, for example

    /etc/v90d.conf:12: [modem] max_downstream: 99999 is out of range 300..56000
    /etc/v90d.conf:7: [ppp] auth: chap needs at least one user
    /etc/v90d.conf:9: [ppp] user: name 'alice' already defined on line 8
    /etc/v90d.conf:3: unknown key 'adress' in [network]

After a failed load the struct holds the defaults, never half a file. A file
that does not exist is not an error: `cfg_load` returns `CFG_DEFAULTS` and
the defaults apply. Whether to run on defaults after a real error is the
daemon's decision.

### Keys

| Section | Key | Values | Default |
|---|---|---|---|
| network | `lan` | `dhcp`, `static` | `dhcp` |
| network | `address` | LAN address of the box (static mode) | `192.168.1.2` |
| network | `netmask` | contiguous, /1 to /30 (static mode) | `255.255.255.0` |
| network | `ppp_local` | our end of the PPP link | `10.64.64.1` |
| network | `ppp_peer` | address handed to the dial-in peer | `10.64.64.2` |
| network | `dns1`, `dns2` | DNS servers offered in IPCP, or `none` | `9.9.9.9`, `1.1.1.1` |
| network | `wins1`, `wins2` | WINS servers offered in IPCP, or `none` | `none` |
| network | `nat` | `on`, `off` | `on` |
| ppp | `auth` | `none`, `login`. `pap` and `chap` of older files mean `login`; `pap` also adds `pap` to `logins`, unless the file has that key | `none` |
| ppp | `logins` | the login methods, out of `mschapv2`, `mschapv1`, `chap`, `pap`: asked for in this order until the client takes one | `mschapv2, mschapv1, chap` |
| ppp | `mru` | 68..1500 | `1500` |
| ppp | `echo_interval` | seconds, 0..3600, 0 = off | `30` |
| ppp | `mppe` | MPPE encryption (RFC 3078): `request`, for a client that asks for it; `off`; `required`: a client that does not encrypt is disconnected. `required` needs `mschapv2` or `mschapv1` in `logins`, and `mschap1_lm_ok = off` | `request` |
| ppp | `mppe_bits` | the key lengths allowed, out of `128`, `56`, `40` | `128, 56, 40` |
| ppp | `deflate`, `mppc` | `on`, `off`: PPP compression (CCP) with Deflate (RFC 1979, Linux pppd) and with MPPC (RFC 2118, Windows); independent of `v42bis` and useful together with it | `on`, `on` |
| ppp | `give_dns` | `on`, `off`: the client gets the DNS and WINS servers | `on` |
| ppp | `vj` | `on`, `off`: TCP/IP header compression (RFC 1144) | `on` |
| ppp | `field_compression` | `on`, `off`: the shorter protocol, address and control fields (PFC and ACFC, RFC 1661) | `on` |
| ppp | `mschap1_lm_ok` | `on`, `off`: accept the MS-CHAP v1 login of Windows 95, which has the LM response only. Weak, and makes no encryption keys | `off` |
| ppp | `callback` | `on`, `off`: users may be called back after their login | `off` |
| ppp | `callback_wait` | seconds from the end of the first call to the callback, 3..255; the client may ask for longer | `3` |
| ppp | `callback_number` | `show`: a number from the client or from RADIUS is only shown and logged; `match`: it has to be the one of the line, `port1_number` or `port2_number` in `[calling]` | `show` |
| ppp | `multilink` | `on`, `off`: a user may join both lines into one connection (RFC 1990). Needs `auth = login`, and `links=2` for the user or a RADIUS server's Port-Limit | `off` |
| ppp | `encryption`, `encryption2`, `compression` | keys of older files. `compression = off` turns `deflate` and `mppc` off, unless the file has these keys; the other two are read and set aside | |
| ppp | `user` | `NAME SECRET`, then `callback=optional` or `callback=required` and `links=2` if wanted; up to 16 lines | none |
| modem | `exact_mode` | `auto`, `v90`, `v92`, `x2`, `k56`, `v34`, `vfc`, `terbo`, `v32bis`, `v32`, `v22bis`, `v22`, `bell212a`, `v23`, `v21`, `bell103` or `hst`. See Answer mode below. | `auto` |
| modem | `v34_precoding` | `on`, `off`, `28800`: what V.34 does, answering, for a caller whose modem asks us to precode what we send. `on` is what V.34 asks. `off` ignores the request, which V.34 does not allow; for a caller that fails with precoding. `28800` precodes, but sends such a caller at 3429 baud at most 28800 bit/s; for the Trust Communicator 28K8, which decodes nothing at a faster start. Needs a libv90modem with `v90m_set_v34_precoding` | `on` |
| modem | `modulations` | comma list out of `v90`, `v34`, `v32bis`, `v22bis`, `v22`, `v21` | all six |
| modem | `max_downstream` | bit/s, 300..56000 | `56000` |
| modem | `max_upstream` | bit/s, 300..48000; above 33600 is reached only with V.92 (`v92 = on`) | `33600` |
| modem | `tx_level` | dBm0, -30..-6; the V.90 and V.92 downstream has `v90_level` instead | `-12` |
| modem | `v90_level` | dBm0, -16..-6: the most power a V.90 or V.92 caller may choose for what we send it (V.90's INFO0d, bits 33 to 37). More power lets the caller space the levels wider, for a higher rate; too much overloads its receiver or the line circuit | `-12` |
| modem | `v42` | `on`, `off` | `on` |
| modem | `v42bis` | `on`, `off` (on needs `v42 = on`): modem compression as a whole, V.42bis, V.44 and, with `mnp = on`, MNP class 5 | `on` |
| modem | `v92` | `on`, `off`: offer V.92 PCM upstream to callers whose modem asks for it (has an effect only with `v90` in `modulations` and `v42 = on`; the upstream goes above 33333 bit/s only with `max_upstream` raised, up to 48000; a caller that does not ask gets V.90) | `on` |
| modem | `x2` | `on`, `off`: offer x2 (U.S. Robotics' 56k of 1997) to a caller whose modem does it; answering, needs `v34` in `modulations` | `off` |
| modem | `k56` | `on`, `off`: offer K56flex (the 1996 56k) to a caller whose modem does it; answering, needs `v34` in `modulations`. Experimental | `off` |
| modem | `bell103` | `on`, `off`: answer a Bell 103 caller (300 bit/s, no V.8) | `on` |
| modem | `bell212a` | `on`, `off`: answer a Bell 212A caller (1200 bit/s); only with `v22` or `v22bis` in `modulations` | `on` |
| modem | `v23` | `on`, `off`: V.23 (1200 bit/s one way, 75 the other; Minitel, Prestel). Untested against real modems | `off` |
| modem | `mnp` | `on`, `off`: MNP error control for a caller that asks for it, with class 5 compression if the caller offers it and `v42bis = on`; needs `v42 = on` | `off` |
| modem | `hst` | `on`, `off`: U.S. Robotics HST (9600 and up one way, 450 or 300 back, MNP); answering, and calling when the port calls with `v22` on; needs `v42 = on`, turns MNP on for the call | `off` |
| modem | `v8` | `on`, `off`: answer with V.8; off is a plain answer tone, and needs a modulation that answers without V.8 (`v32bis`, `v22bis`, `v22`, `v21`, `bell103`, `v23` or `hst`) | `on` |
| modem | `vfc` | `on`, `off`: V.FC (Rockwell's V.Fast Class, 14400 to 28800 bit/s), both roles. Experimental | `off` |
| modem | `terbo` | `on`, `off`: V.32terbo (16800 and 19200 bit/s) on top of V.32bis, both roles; needs `v32bis` in `modulations`. Experimental | `off` |
| modem | `echo_search` | `on`, `off`: V.34's echo search | `on` |
| modem | `v32_slip` | `on`, `off`: V.32bis's slip watch | `off` |
| modem | `up_slip` | `on`, `off`: the upstream's slip watch (V.34 either role; V.90's and V.92's upstream, answering) | `off` |
| modem | `v90_slip` | `on`, `off`: V.90's and V.92's downstream slip watch (calling only) | `off` |
| modem | `retrain_clean` | `on`, `off`: a V.34 start-up trained in noise, trained again once the line is clean | `off` |
| modem | `v92_rate_up` | `on`, `off`: V.92's PCM upstream raised again after a drop | `off` |
| modem | `click_reneg` | `on`, `off`: V.90's and V.92's downstream back from a click by a short renegotiation (calling only) | `off` |
| modem | `quick_connect` | `on`, `off`: V.92 Quick Connect for a caller that asks for it | `on` |
| modem | `v34_3429` | `on`, `off`: V.34 at 3429 baud (33600 bit/s), V.90's and V.92's V.34 upstream too | `on` |
| modem | `x2_retrain` | `on`, `off`: with `x2`, our retrain when the upstream is lost, in place of ending the call | `off` |
| modem | `x2_alaw` | `on`, `off`: with `x2`, offer it on an A-law line too. Experimental | `off` |
| modem | `x2_up31200` | `on`, `off`: with `x2`, the client's upstream up to 31200 (not 28800) | `off` |
| modem | `k56_v1` | `on`, `off`: with `k56`, accept a K56flex version 1 client (the WebTV Plus). Experimental; not with `k56_v2_only = on` | `off` |
| modem | `k56_v2_only` | `on`, `off`: with `k56`, offer version 2 alone, as 0.7.1 did | `off` |
| modem | `k56_real` | `on`, `off`: with `k56`, its training as real servers send it. Experimental | `off` |
| modem | `k56_alaw` | `on`, `off`: with `k56`, offer it on an A-law line too. Experimental | `off` |
| modem | `v23_half` | `on`, `off`: with `v23`, half duplex (1200 both ways, one end at a time) | `off` |
| modem | `v23_caller_fwd` | `on`, `off`: with `v23`, the caller sends the 1200 and we the 75; both ends must agree | `off` |
| modem | `hst_adapt` | `on`, `off`: with `hst`, our forward ceiling and level from how the far end takes our frames | `off` |
| modem | `hst_full_level` | `on`, `off`: with `hst`, our HST signals at `tx_level`, not 6 dB under it | `off` |
| modem | `hst_fwd_full` | `on`, `off`: with `hst`, our forward channel up to 14400, not 9600. Experimental | `off` |
| modem | `vfc_webtv` | `on`, `off`: with `vfc`, answering, the WebTV adaptations: our answer to every caller's 800 Hz timed to its phase reversal, to the sample, as a Courier answers; for a caller whose frames carry a WebTV's mark, our training 1 switch at 7936 where a WebTV's own is; for any caller that trains after us (a WebTV, D-Modem), longer waits for its late training 1 and its late E, and a failed lock on its training dropped and listened for again (the late-caller handling); a Courier keeps a Courier's waits. Off: a Courier's start-up (8191) for every caller, and the old, later answer timing | `on` |
| modem | `v92_up_lc` | `on`, `off`: with `v92`, answering, V.92's upload design at most LC (42666), as up to libv90modem 0.8.11; off, up to 2 LC for a caller whose modem allows only faster upload rates. Either way a design that fits none gives V.92's upload up and retrains to V.90 (decision `v92_no_rate`) | `off` |
| modem | `v23_early` | `on`, `off`: with `v23`, answering a caller without V.8, V.23 tried 8 s into V.22bis's wait (13 s after our answer tone began; a V.23 terminal connects at about 14 s, not 34 s). With `v21` in `modulations`, a 3 s V.23 trial there, then V.21 as before, 3 s later, and V.23 still last; a V.21 caller that answers our 1300 Hz with its 980 Hz ends the trial at once. With `v23_half`, `v23_caller_fwd`, or `bell103` on and `v21` off, V.23 stays last (libv90modem's `V90M_OPT_V23_EARLY`, 0.8.14) | `off` |
| modem | `wide_band` | `on`, `off`: the line chip's band filter for what the box receives ends at 3800 Hz, not at 3400 Hz. Changed only while every line is on hook (srv/wideband.h) | `on` |
| modem | `startup_recording` | `on`, `off`: record each call's start-up on this port for diagnosis (srv/diagcap.h): from our answer, both ways (the linear samples handed to libv90modem and the codewords it gave back), until error control comes up (V.42's detection after the connect kept), or to the connect itself for a call without error control, or 40 s at most; also captures the latest detected retrain for up to 15 s. Only the latest recording is available in RAM. Send failed calls manually or opt in to automatic failure reports. Calls ending normally after two or more retrains in data mode are manual only | `on` |
| modem | `rings` | rings of ringback before we answer, 1..10 | `1` |
| modem | `law` | `ulaw`, `alaw` | `ulaw` |
| line | `number` | the number callers must dial: 1..20 characters from `0-9 * #`, or `any` | `any` |
| line | `tones` | `us`, `eu`: the region, North America or Europe: dial tone, ringback and busy tone, and the defaults of `cadence` and `caller_id` | `us` |
| line | `standby_voltage` | 30..48 V between the wires on hook. European lines have at least 38 V (ES 202 971 6.2.2). This key to `send_type`: written only when it is not the default | `48` |
| line | `cadence` | `region`, `us`: 2 s of ringing, 4 s of pause, `eu`: 1 s and 4 s. This key to `send_type`: only on a box that can ring its lines | `region` |
| line | `ring_frequency` | `20`, `25`: Hz, the frequency of the ringing. The voltage is the same at both. It does not follow the region | `20` |
| line | `caller_id` | `region`: `mdmf` in North America, `etsi` in Europe; `off`; or a format: `sdmf`, `mdmf`, `etsi`, `etsi_pulse`, `etsi_tone`, `etsi_reversal`, `bt`, `ntt`, `dtmf`, `dtmf_ring`, `dtmf_pulse`, `dtmf_tone`, `dtmf_reversal_tone`, `denmark`, `denmark_reversal`, `sweden`, `brazil` (tel/cid.h) | `region` |
| line | `dtmf_start`, `dtmf_stop` | `default`, `A`, `B`, `C`, `D`, `hash`: the digit before the number and the one after it, in the formats that send digits; `default`: the format's own | `default` |
| line | `send_date` | `on`, `off`: the date and time, where the format has a field for them, once the clock is set. `sdmf` always has a date: 1 January, 00:00 until the clock is set | `on` |
| line | `send_called` | `on`, `off`: the number called, in the ETSI and BT formats | `off` |
| line | `send_type` | `on`, `off`: calls of the server itself are marked as data calls, in the ETSI formats and Brazil's | `off` |
| line | `busy_chance` | 0..100, percent of calls that get a busy signal instead of an answer | `0` |
| line | `drop_mean` | 0..10080, mean minutes of connect time before the line drops at random, 0 = never | `0` |
| line | `session_limit` | 0..10080 minutes, hard limit of one call, 0 = none | `0` |
| line | `idle_timeout` | 0..10080 minutes without IP traffic before we hang up, 0 = none | `0` |
| line | `service` | `internet`, `archive`, `dreamcast`, `saturn`: what a caller on this port gets (below) | `internet` |
| line | `dreamcast_server` | `live` for Dreamcast Live, `dcnet` for DC-Net or `other` for a custom raw PPP server | `live` |
| line | `dreamcast_host` | Hostname or IPv4 address for `other` | empty |
| line | `dreamcast_port` | TCP port for `other`, 1 to 65535 | `7654` |
| line | `dreamcast_prefixes` | Enable `*69` for DC-Net and `*68` for Dreamcast Live | `off` |
| line | `dreamcast_now` | `on`, `off`: with `service = dreamcast`, report the game being played to the Dreamcast Now site; while on, the Dreamcast page has an Edit profile button for this box's profile there (`http://dreamcast.online/now/configure/<sha256 of the MAC>/`): a pop-up (or, without script, the page `/dreamcast/now`) where the box reads the current name and saves a new name and Gravatar email for you (only the MD5 of the trimmed, lowercased email is sent; the email is not kept), each read or save a `wget` child held to 10 s | `off` |
| line | `dreamcast_lan` | `on`, `off`: with `service = dreamcast`, the console is a host on the network with an address of its own (DHCP) | `off` |
| line | `dreamcast_upnp` | `on`, `off`: with `service = dreamcast`, ask the network's router to pass the games' ports on (UPnP) | `off` |
| line | `saturn_matchmaking` | `on`, `off`: with `service = saturn`, pair players through saturn.dreampipe.net (off = direct only) | `off` |
| line | `serial_port` | 0..65535: TCP port on the LAN where a computer finds this phone port as a modem (telnet with RFC 2217, srv/sersvc.h); while one is connected, calls to the port's number ring there; 0 = off, and then not written; not the port of another service of the box | `0` |
| line | `serial_allow` | allowed IPs: up to 16 IPv4 addresses and subnets (`192.168.1.20, 192.168.2.0/24`; /1 to /32, host bits are dropped; commas or blanks between them) that may connect to `serial_port`, and no others; `none`: the box's own network, the subnet of its LAN address at that moment; other IPs get no answer and are not logged; not written when it is `none` | `none` |
| line | `serial_numbers` | the numbers, as the caller dials them, that the serial port answers: up to 16 with commas between them, each 3 to 15 digits or a pattern as in `service` (`5551234, _555[2-5]XXX, _77.`). `none`: calls to the port's number while a computer is connected. With a list, only its numbers are the serial port's, and always: a call to one rings until the caller gives up when no computer is connected or it does not answer, and every other number, the port's own too, is answered as without a serial port. Faxes, boards, services, the time service and the other port's number go before a pattern; such a number listed itself is refused. No effect while `serial_port` is 0, but kept; not written when it is `none` | `none` |
| status | `listen` | `lan`, `off` | `lan` |
| status | `port` | 1..65535 | `80` |
| status | `admin_password` | 0..64 octets, written like a user secret; empty = settings page open | empty |
| log | `level` | `error`, `warn`, `info`, `debug` | `info` |
| dialout | `raw_port` | 0..65535: TCP port of the dial-out modem's raw service (HT813 FXO); 0 = off | `0` |
| dialout | `rfc2217_port` | 0..65535: TCP port of its telnet / RFC 2217 service; 0 = off; neither may be the other's or the status port | `0` |
| radius | `enabled` | `on`, `off`: each PPP login goes to the RADIUS server first (below); `on` needs `server` and `secret`, and lets `auth = login` stand with no `user` | `off` |
| radius | `server` | the RADIUS server's IPv4 address, or `none` | `none` |
| radius | `port` | 1..65535 | `1812` |
| radius | `secret` | the shared secret, 0..64 octets written like a user secret; redacted in a dump | empty |
| radius | `timeout` | seconds to wait for an answer, 1..10 | `3` |
| radius | `tries` | times a request is sent, 1..5 | `2` |
| radius | `require_message_authenticator` | `on`, `off`: drop an answer without a Message-Authenticator (RFC 3579), the defence against BlastRADIUS (CVE-2024-3596); off only for an old server that cannot send one | `on` |
| radius | `accounting` | `on`, `off`: each client's call is reported to the RADIUS server (RFC 2866), while `enabled` is `on` | `off` |
| radius | `accounting_port` | 1..65535 | `1813` |
| radius | `accounting_interval` | minutes between two reports of a call in progress, 0..1440; 0: as the RADIUS server says for the user (Acct-Interim-Interval), none if it says nothing | `0` |
| fax | `number` | the number that receives faxes, 3 to 15 digits, on either line; empty: no faxes; needs an `admin_password` other than the default | empty |
| fax | `id` | what the sending machine is told: up to 20 digits, `+` and blanks; empty: the fax number | `+1 800 555 0199`, which nobody has |
| fax | `max_speed` | `14400`, `9600`, `4800`, `2400`: the fastest rate offered, bit/s | `14400` |
| fax | `post_url` | where each fax is sent: `https://`, `http://` or `ftp://HOST[:PORT][/PATH]` (with ftp the folder); empty: nowhere. http and ftp are not encrypted | empty |
| fax | `post_user` | the login there; empty: anonymous with ftp, none with http and https | empty |
| fax | `post_secret` | its password; http and https without `post_user`: a bearer token. Shown as `<redacted>` | empty |
| fax | `post_delete` | `on`, `off`: a fax is deleted once that server has taken it | `off` |
| fax | `keep_hours` | 0..8760: hours after its call a fax is deleted, downloaded or not; 0 = never for its age | `0` |
| fax | `max_pages` | 1..100: the most pages of one fax; the page after them is not confirmed and ends the call | `100` |
| calling | `enabled` | `on`, `off`: the server can ring its own lines, where the line driver can (srv/callsvc.h). The section is written only when one of its keys is not the default | `off` |
| calling | `port1_number`, `port2_number` | 2..15 digits, what the other line dials to reach this one, and the caller ID of its calls; empty: it cannot be dialed. Not a number the box answers, nor the beginning of one | empty |
| calling | `rings` | 1..10 rings, then the call is not answered | `6` |
| calling | `identity` | `shown`, `private`, `unavailable`: whether the number and name go out, or the reason why not | `shown` |
| calling | `number`, `name` | up to 20 digits and up to 50 printable ASCII characters: the caller ID of the server's own calls | empty |
| diag | `full_call` | Record continuous audio from answer through disconnect on lines with `startup_recording` enabled. Requires a non-default administrator password and `automatic` off. | `off` |
| diag | `automatic` | Send future recorded failures to Netstalgia when all lines are idle. Applies to all ports. | `off` |
| diag | `upload_url` | Manual report destination: `https://HOST[:PORT][/PATH]` (a DNS name; https only, the certificate checked against ISRG Root X1 and X2), at most 160 octets of printable ASCII without blanks, quotes, backslashes or `#`, or `""` for the built-in Netstalgia destination | empty |
| diag | `token_header` | the request header the token goes in: 1..40 characters of a header name (RFC 9110 token), not one the request has of its own (Host, Content-Type, Content-Length, ...) | `X-Capture-Token` |
| diag | `upload_token` | the box's token for that server, sent in the `token_header` header; 0..64 octets of printable ASCII without blanks, quotes or backslashes, or `""` for the built-in token at Netstalgia only; redacted in a dump | empty |

Numbers are plain decimal without leading zeros; addresses are dotted quads
without leading zeros. Addresses must be usable unicast host addresses; in
static mode the LAN address may not be the network or broadcast address of
its netmask, and the three addresses must differ where that matters.

User names (1 to 63 octets) and secrets (0 to 64 octets) are bare words
(printable ASCII without blanks, `"` or `\`) or double-quoted strings. Inside
quotes the escapes are `\"`, `\\` and `\xHH` (two hex digits, not `00`), so
any octet except NUL can be written. Names must be unique. `auth = login`
needs at least one user, unless `[radius]` is on.

The modem switches from `vfc` to `hst_fwd_full` are libv90modem's own
options (`v90m_cfg.options`, and `V90M_MOD_VFC` and `V90M_MOD_V32TERBO`
for the first two), one each; `srv/srv.c` hands each to the call as it is
set. Their defaults are the library's. What they do:

- `vfc` and `terbo` are modulations, and the Modulations row of the Modem
  page has a box for each. With `vfc` on, every caller hears V.FC's signal
  11 dB under our answer tone, and a V.FC caller (a USR Courier, for one)
  starts V.FC; calling, we wait 1.44 s for an answerer's V.FC signal
  before V.8. With `terbo` on V.32bis offers 16800 and 19200 as well; the
  call shows as V.32terbo. The library's V.FC is verified against a
  Courier on its makers' bench; its V.32terbo so far only in simulation
  and against itself. Neither is tried through v90d yet.
- `echo_search`: through a VoIP adapter a jitter buffer that grows or
  shrinks moves our echo; with it V.34 finds where it went and keeps the
  rate, in place of a renegotiation and a lower rate. Only V.34 chosen by
  V.8. On unless turned off.
- `v32_slip`, `up_slip`, `v90_slip`: a packet bearer whose clock runs apart
  from ours drops or repeats a sample now and then (a slip). Each watch
  mends such a step where it happens, in place of a lower rate or a
  retrain: V.32bis's and V.32terbo's receiver, the upstream's (V.34 either
  role, V.90's and V.92's upstream answering) and V.90's and V.92's
  downstream (calling: a port that answers ignores it). From libv90modem
  0.9.4 `up_slip` mends holes of 1 to 160 samples in V.92's upload.
- `retrain_clean`: a V.34 start-up that trained in a burst of noise leaves
  the echo canceller with a model of that noise; with it, once the line is
  clean for 10 s, the modem retrains, three times a call at most.
- `v92_rate_up`: V.92's PCM upstream, dropped a step after the line got
  worse, goes back up once the line is as good as at the start.
- `click_reneg`: calling, V.90's and V.92's downstream lost to a click on
  the line comes back by a short renegotiation at the same rate in place
  of a retrain (some 1 to 5 s in place of 7 to 11 s).
- `quick_connect`, `v34_3429`: on by default; off for a caller or a line
  that misbehaves with them (the call then goes as 0.7.x's did).
- `x2_*`, `k56_*`: act only with `x2 = on` or `k56 = on`, answering.
- `v23_*`: act only with `v23 = on`, either role. V.23 has nothing to agree
  the direction or duplex with: both ends must be set the same.
  `v23_early` acts only answering a caller without V.8: a V.23 terminal
  (a Minitel) otherwise waits through every other start-up, some 33 s, for
  its connection.
- `hst_*`: act only with `hst = on`. From libv90modem 0.8.9 HST is sent 6
  dB under `tx_level` and forward at 9600 at most, as a Courier on the
  bench lost fewer of our frames that way; these turn either back up, or
  (`hst_adapt`) let the line decide.

Three rules hold between them: `terbo = on` needs `v32bis` in
`modulations`, `k56_v1 = on` is refused with `k56_v2_only = on` (it would do
nothing), and `max_upstream` may not be under 2400 with `x2` or `k56` on.
Each thing the modem decides about the line (a slip mended, a rate
raised, a retrain) is a `decision` line in the System Log. "rx to" or "tx
to" in it is the rate asked for, to receive or to send; "B1 48% wrong" is
how much of the caller's first data after a start or rate change came wrong
(V.34 and V.90's upload).

`[radius]`: with `enabled = on` every PPP login (PAP, CHAP-MD5, MS-CHAP v1
and v2) is put to the RADIUS server first, as an Access-Request over UDP
(`srv/radius.h`). When the server accepts, the caller is in, with MS-CHAP's
answer and MPPE keys from the server. When it rejects, or does not answer
within `timeout` x `tries` seconds, the `user` list decides, so a user listed
there can always log in. An accept with a Service-Type other than Framed (2),
or Callback Framed (4) while `[ppp] callback` is on, counts as a reject
(RFC 2865 5.6); one without a Service-Type is taken.
An accept with MS-MPPE-Encryption-Policy 2 (RFC 2548 2.4.4) requires
encryption for that user: the call gets MPPE, at the key lengths of
MS-MPPE-Encryption-Types, or it ends.
An accept's Session-Timeout and Idle-Timeout end the call beside
`session_limit` and `idle_timeout`, whichever comes first. Port-Limit is the
number of calls the user may have on this server at a time, this one
included. Framed-IP-Address must be the port's `ppp_peer` (or 255.255.255.254
or .255, which leave the choice to this server or the client: the client gets
`ppp_peer`); another address has no route here and counts as a reject. So
does an accept with one of these attributes in a wrong length.
A WebTV port's built-in login is never sent. The
`secret` is written like a user secret and redacted in a dump like the
admin password (`<redacted>`, which does not load; an empty one is `""`).
Every answer must carry a right Message-Authenticator, checked first, unless
`require_message_authenticator = off` (for an old server only).
`accounting = on` reports each call whose client logged in, by RADIUS or by
the local list: a start when its IP is up, interim records and a stop. A
report without an answer is sent again after `timeout` seconds, then after
twice as long each time up to a minute, ten times in all (393 s with a
timeout of 3); the log says when a start or stop is given up. Calls never
wait for it.
The web pages have it on its own page, RADIUS (`/radius`), under Services,
where the secret field left empty keeps the secret and the secret is never
shown. Each call's log says who decided its login ("Login: RADIUS rejected,
local list accepted").

For Netstalgia builds, `srv/mkdiagtoken.py` reads `V90D_UPLOAD_TOKEN` or
`DIAG_TOKEN_FILE` (default `~/.config/v90d/diag-token`). The credential is
extractable from firmware. Use a revocable upload-only token. The built-in
credential works only at `https://netstalgia.online/debug/capture` with
`X-Capture-Token`. Custom destinations require their own token.

If the modem reports a retrain with data stopped, the recorder appends
the latest such window, up to 15 seconds, starting at detection without
pre-roll. No samples are kept in the intervening gap. In `diag.json`,
`recording.samples` is the startup length. `recording.retrain`, if present,
gives the absolute call sample `start_sample`, the block-aligned offset
`file_sample` in samples after the file header, the real `samples` count,
and modem state at detection. The retrain starts at byte
`8 + 240 * (file_sample / 80)`. A replay must initialize retraining from the
snapshot. Feeding the two segments as one continuous call loses the gap.
Run `python3 srv/inspect_capture.py diag.json startup.cap --split segments`
to print the timeline and extract both parts into a new directory.

`startup_recording` and `[diag]`: the start-up recorder, for diagnosing a
modem whose start-up fails against ours, on by default. An explicit off setting survives upgrades. A port with
it on records each call it answers from the answer on (nothing dialed
before it), both directions sample for sample at 8 kHz in the bench's
linear `.cap` layout (libv90modem's tools/README.md: "V90DLIN1", then per
10 ms block 80 heard samples as int16 little-endian and the 80 codewords
sent). Data mode (the modem connected) is the line it does not keep the
call past: the start-up segment stops at the first sample in which error control is
up (V.42's detection found LAPM or MNP; the short detection exchange after
the connect, the caller's ODP, is kept with it), and when the call goes to
data mode without error control (start-stop, the detection given up after
its T400, 750 ms) everything from data mode on is erased: the recording
ends at the connect. So does a call that ends, or reaches the 40 s cap, in
the detection. Erased samples are overwritten in memory, not only left out.
A start-up that fails before data mode is kept whole up to the 40 s. The
recording is in memory only (one buffer of 1320008 octets, taken while some
port has the switch on and given back when none has) and holds the newest
call's. A new recording replaces it. In Administration → Diagnostics
(`/diagnostics`), check automatic reporting and save to send future failed
calls to Netstalgia. Consent must stay enabled from answer through upload.
Disabling it cancels queued automatic attempts. The shared recorder can
miss overlapping calls, and a newer recording supersedes a pending upload.
Normal hangups never qualify for automatic submission. If a call reached data mode,
retrained at least twice and ended by caller hangup or PPP close, its recording
is available for manual submission too. Open the recorded call
and choose **Send once**. The manual destination can be customized.

Authorized capture reviewers and ISP administrators can access start-up reports
at Netstalgia for 30 days. The JSON includes `submission_mode` (automatic
or manual), the redacted `call`, `system_log` and `system_log_truncated`.
The last ten modem events for this call come from selected message sites.
The daemon excludes the general log ring, peer names, credentials, dialed
numbers, addresses and other calls. Retries reuse the same snapshot.

### Full call recording

In Administration → Diagnostics, enable **Full Call Recording** and save.
Obtain permission from everyone on the call first. The setting persists
until disabled. The audio includes both directions and may reveal passwords
and session contents. Automatic reporting is disabled in this mode.

One shared RAM buffer holds the newest recorded call. It can miss an
overlapping call. Status shows the limit in seconds. At allocation the
recorder leaves at least half the available memory and at least 8 MiB
for other work, using at most 32 MiB at 24,000 bytes per second plus
an 8-byte header. With a fax number set, faxes and the recording share half
the available memory, a quarter each. If memory is insufficient it waits and tries again.
The beginning is retained when the limit is reached. In Call Log, open
the call and choose **Download**. A truncated capture is labeled as such.
The authenticated download uses plain HTTP on the LAN. Use a trusted
network and protect the downloaded V90DLIN1 file. Disabling full recording,
a new recording or a restart makes the old download unavailable.

Full-call sending is unavailable until separately provisioned. After ISP
rollout, a build with a dedicated upload-only token in
`~/.config/v90d/full-call-token` or `V90D_FULL_CALL_TOKEN` offers
**Send once** after explicit confirmation for each upload. The only
destination is `https://netstalgia.online/debug/full-call`. It requires
a valid clock, certificate verification and a separate consent header.
No automatic retries, redirects or fallback to the start-up receiver.
The ISP design restricts decryption to designated operators and expires
uploads after 24 hours. Cleanup runs every minute and on receiver startup.

### Start-up report transport

With every line free (including FXO), the box sends one TLS 1.2
multipart/form-data request: the text fields `serial` (the LAN interface's
hardware address), `fw`, `call` ("port-number") and `ended` (UTC, ISO
8601; a time in 1970 without a clock, sent as it is), each printable ASCII of
64 characters at most, and the files `diag`
(diag.json) and `cap` (startup.cap, the recording as it is), with
`upload_token` in the header `token_header` names. The server's
certificate must chain to ISRG Root X1 or X2 (Let's Encrypt's roots,
compiled into the box) and be for the URL's host; nothing is sent
otherwise, and there is no plain-HTTP fallback. The dates need the time of
day: until NTP has set the clock (to the firmware's build time or later)
the recording waits, and waiting is not a try. If the clock is still not
set 2 minutes after a recording first waited for it, it is sent with the build time standing
for the date: a certificate that expired before the build is refused, one
issued after it is taken, and the chain to X1 or X2 and the host are
checked as ever. The result says "certificate dates not checked: clock
not set". The remove-token box takes "on" as well as 1.
Three tries at most (5 s after queuing, then 60
s and 120 s apart), any line taken in use stopping a try (not counted),
then dropped. A 2xx answer is success, and the status page shows the name
the server gives in `{"stored":"..."}`; 401 ("bad token"), 400, 413 and
any other 4xx but 408 and 429 are final; 429 waits its `Retry-After` (an
hour at most) within the three tries; 408, 5xx and a failed connection
try again. `diag` holds the call's export (as the Call Log's, without the
number dialed), the modem's set-up, where data mode began, and every
libv90modem 0.8.21 getter's figures read by the size the library filled,
and no user names, passwords or phone numbers. The TLS client is mbed TLS
2.28 inside the daemon's own file (srv/capup.c, run as `v90capup`); the
token goes to it in the request, never on a command line. The token is a
secret: redacted in a dump, never shown on the Diagnostics page, where a field
left empty keeps it. The status page shows which lines record, whether reports are automatic and the last upload result.

`admin_password` is one such word. It is the only key that may have nothing
after the `=`, which is the empty password, the same as `""`. While it is
empty, anyone who reaches the server can change the settings; otherwise the
settings page asks for the user name `admin` and this password.

`service` is what a caller on the port gets, and each port has its own:

- `internet`: the Internet as it is, through the box's NAT.
- `archive`: the caller's web (HTTP), FTP and name questions go to the
  gateway on the box (`arch/`), which fetches them from Protoweb, the web as
  it was. Mail, chat and secure sites do not work for that port.
- **Dreamcast**. Set the line service to `dreamcast`. Under **Consoles → Dreamcast**,
  choose the line and save its **Dreamcast server**. Each line has its own choice.
  Dial the usual ISP number to use it. Existing service numbers still work.

  Turn on **Dialing prefixes** to choose a network for one call. For example,
  if the line number is `5551234`, dial `*695551234` for DC-Net or `*685551234`
  for Dreamcast Live. On an any-number line, use digits after the prefix
  and finish with a pause or `#`. The next unprefixed call uses the saved choice.

  **DC-Net** requires a DC-Net patched game and the literal ISP password
  `password` on the console. Allow outbound TCP to `dcnet.flyca.st` port
  `7654`. The box uses the main server directly and skips access point discovery.
  There is no local PPP account, VPN profile or inbound port mapping to set up for DC-Net.

  **Other** takes a host and TCP port for a server that accepts raw PPP.
  Use its operator's login instructions. Both remote choices forward login
  and game traffic over unencrypted TCP. Only use a trusted server and never
  reuse a personal password. A failed connection ends the call.
  Leave dialing prefixes off on remote-only lines to keep optional Live
  services such as UPnP and IWANGO inactive.

  **Dreamcast Live** is the default. The console logs in as one of the local `user`s. PPP compression and
  V.92 are not offered, whatever `compression` and `v92` say; the console
  is given the name servers of the game revival projects (46.101.91.123 and
  209.50.50.129) instead of `dns1` and `dns2`; and its packets leave with a
  hop count of 64, an opening of a connection from the ports 3200 to 3205
  that is repeated within a second being passed on once (`srv/console.h`).
  Connections of the games to servers that are gone are turned to the ones
  that stand in for them today (a list fetched when the service starts),
  the ports the games need are let in from the network to the console, and
  an opening of a connection that carries the push flag is mended. Three
  switches, each off unless asked for:
  - `dreamcast_now`: every 15 seconds while the console is connected, the
    site dcnow-2016.appspot.com is told a hash of the box's hardware address
    and a hash of the last name the console looked up, which is how its
    "who is playing" page works. Nothing is sent with the switch off.
  - `dreamcast_lan`: the box asks the network's DHCP server for a second
    address and gives it to the console, answering for it on the network
    (proxy ARP); the console is then not behind the box's NAT. The address
    is renewed at half its lease and given up when the lease runs out.
  - `dreamcast_upnp`: the network's router is asked to pass the games'
    ports on (to the console with `dreamcast_lan`, else to the box), again
    every half hour, and to stop when the daemon ends. Only the router's own
    answer to the search is believed.
  The facts behind it are in `refs/dreampi-facts.md`. It has not been tried
  with a real console.
- `saturn`: for two consoles that would telephone each other (the Sega
  Saturn with its NetLink modem). Each player dials into a box of their
  own, and the boxes carry the octets of the two modems to each other over
  the network, in the words of the tunnel the DreamPi project uses, so the
  other player may have one of those. What is dialled is an instruction:
  `0` or `00` waits for the other player (two minutes), `#a*b*c*d#` or `#`
  and twelve digits and `#` calls the player at that IPv4 address. The
  port's `number`, the users and the PPP settings play no part; error
  control is not offered. The waiting side must be reachable on TCP port
  65432 and UDP port 20001, the calling side on UDP port 20002. The numbers
  that ask a matchmaking service for an opponent are not understood. Not
  tried with a real console (`srv/saturn.h`).

Settings written before the ports had a service each may hold `archive = on`
in `[network]`. That still reads, and means `service = archive` for every
port whose section does not name a service; it is not written back.

In the struct the number `any` is the empty string: `line_number[0] == 0`
means every number connects. What the daemon does with a wrong number, a
busy draw or a drop is its business; this code stores and checks the values.

### Number routing and modem profiles

The **Dialplan** page maps up to 16 numbers or patterns to a service and
modem profile. Choose **Edit** to change a mapping. **Done** closes the
editor. **Save Settings** applies all changes, and **Cancel** reloads the
saved table. Existing TCP and Telnet rows keep their targets and use the
answering line's default modem settings.

**Modem Profiles** has seven named slots in addition to Default. A profile
can override modulation, ring count, or both. Selecting a fixed mode or a
ceiling uses the selected standard modes and disables additional protocols
such as x2 and V.92 for that call. The line supplies the other settings.
An exact V.22 profile answers at 1200 bit/s without V.22bis negotiation.
The V.22 or lower profile and the line settings keep normal negotiation.
Renaming a slot keeps its assignments. Reassign all numbers before clearing
its name. Settings saved during a call take effect after hangup.

An example configuration uses a documentation address for the remote LNS.

```ini
[services]
profile = 1 60 1 Legacy 14.4
profile = 2 2 0 V.34 only
lns = 192.0.2.40
service = 5550101 - ppp Local Internet
service = 5550102 bbs.example.net:23 telnet@1 Retro BBS
service = _55590XX - l2tp Remote ISP
service = 5550104 - webtv@2 TV
```

Each profile line gives the slot, modulation mask, rings and name. A zero
mask or ring count inherits that setting. The mask adds V.90 (1), V.34 (2),
V.32bis (4), V.22bis (8), V.22 (16) and V.21 (32). Profiles can specify
1 to 10 rings. Append `@slot` to a service mode to select its profile.

- Exact numbers have 3 to 15 digits. Patterns have up to 15 characters
  including the initial `_`. Use `X` for 0–9, `Z` for 1–9, `N` for 2–9,
  `[1-5]` for an inclusive range and a final `.` for one or more digits.
  Exact matches win. Patterns with more literal digits take priority,
  then longer matches, then table order. Variable length numbers wait
  for a dialing pause.
- The line's own number and built-in BBS numbers take priority. A dedicated
  WebTV line still handles every call. Saturn keeps its special dialing
  rules. The signed Netstalgia directory only supplies exact TCP and
  Telnet destinations.
- `raw` and `telnet` use a host and port. For `ppp`, `archive`, `webtv`,
  `l2tp` and `radius`, use a dash in the target column. **Internet / PPP**
  controls the login methods, encryption, compression and callback. **Users** manages PPP
  accounts. **WebTV** selects the shared server.

#### L2TP and RADIUS

**L2TP** configures one IPv4 LNS on UDP 1701. An `l2tp` number forwards PPP
to that server after modem negotiation. Each call has its own L2TPv2 tunnel
and session. The LAC host name is `v90d`. The optional `tunnel_secret`
authenticates tunnel setup. L2TP does not encrypt caller data. Use a trusted
or independently protected network. See [RFC 2661](https://www.rfc-editor.org/rfc/rfc2661.html).

An optional `realm = example.net` forwards PPP logins ending in
`@example.net` to the static LNS. Domain matching ignores case and requires
a complete domain. This needs PPP authentication. The LNS must restart LCP
and authenticate the caller again. The box does not replay the local
authentication exchange. Clients that cannot restart LCP should use a
dedicated L2TP number.

A `radius` row requests a call check before answering. Enable RADIUS and
require Message-Authenticator. The request uses Service-Type Call-Check,
the dialed digits as User-Name and Called-Station-Id, and an empty password.
A rejection, timeout or invalid tunnel selection returns busy, and so does an
accept with a Service-Type other than Framed (2) or Call Check (10). An accept
without tunnel attributes continues with local PPP. On these rows a
subsequent login accept can also select a tunnel.

The receiver supports one [RFC 2868](https://www.rfc-editor.org/rfc/rfc2868.html)
attribute group with a common tag. Supply Tunnel-Type L2TP (3),
Tunnel-Medium-Type IPv4 (1), and Tunnel-Server-Endpoint as a dotted IPv4
address. Tunnel-Password optionally overrides the configured secret for
that call only. Multiple endpoints, hidden L2TP AVPs and proxy LCP
authentication are unsupported.

### Example

This is `v90d.conf.example`:

```
# v90d example configuration. Every key is shown; a key left out keeps the
# default, which is the value shown here except where noted.

[network]
# dhcp (default) or static. address and netmask are used in static mode.
lan = static
address = 192.168.1.2
netmask = 255.255.255.0
gateway = none
# our end of the PPP link, and the address handed to the caller
ppp_local = 10.64.64.1
ppp_peer = 10.64.64.2
# DNS servers offered to the caller; `none` to leave one out
dns1 = 9.9.9.9
dns2 = 1.1.1.1
# masquerade the caller behind the LAN address
nat = on

[ppp]
# none (default) or login. login needs at least one user.
auth = login
# the login methods, asked for in this order until the client takes one:
# mschapv2, mschapv1, chap (default) and pap, which sends the password as it is
logins = mschapv2, mschapv1, chap
mru = 1500
# seconds between LCP echo requests, 0 = off
echo_interval = 30
# encryption (MPPE, RFC 3078): request (default), for a client that asks for
# it; off; or required: a client that does not encrypt is disconnected. It
# needs mschapv2 or mschapv1 above.
mppe = request
# the key lengths allowed
mppe_bits = 128, 56, 40
# PPP compression (CCP): Deflate (Linux pppd) and MPPC (Windows). Works on
# top of v42bis.
deflate = on
mppc = on
# the client gets the name servers above
give_dns = on
# TCP/IP header compression (RFC 1144)
vj = on
# shorter protocol, address and control fields (RFC 1661)
field_compression = on
# up to 16 users: name, then secret. Quote anything with blanks; inside
# quotes use \" \\ and \xHH.
user = alice wonderland
user = "bob smith" "correct horse \"battery\" staple"

[modem]
modulations = v90, v34, v32bis, v22bis, v22, v21
max_downstream = 56000
max_upstream = 33600
# transmit level in dBm0
tx_level = -12
v42 = on
v42bis = on
# on: offer V.92 PCM upstream to V.92 callers (then max_upstream may go up
# to 48000). off (default): V.90, upstream is V.34.
v92 = on
# rings before answer
rings = 1
# ulaw (default) or alaw
law = ulaw

[line]
# the number callers must dial: 1 to 20 characters out of 0-9 * #, or `any`
# (default): every number connects.
number = 6387825442
# the region, us (default) or eu: dial tone, ringback and busy tone, ringing and caller ID
tones = us
# percent of calls that get a busy signal instead of an answer
busy_chance = 0
# mean minutes of connect time before the line drops at random, 0 = never
drop_mean = 0
# hard limit of one call in minutes, 0 = none
session_limit = 0
# minutes without IP traffic before we hang up, 0 = none
idle_timeout = 0
# what a caller on this port gets: internet (as it is), archive (web and
# FTP from Protoweb, the web as it was), dreamcast (for the game console:
# no PPP compression, no V.92, the game revival name servers) or saturn
# (two consoles that telephone each other, joined over the network: dial 0
# to wait, #a*b*c*d# to call the player at that address). The last two have
# not been tried with a real console.
service = internet
# Each Dreamcast line can use live, dcnet or other (raw PPP over TCP).
# DC-Net uses dcnet.flyca.st TCP 7654. Use a patched game and ISP password
# "password". Remote PPP traffic is unencrypted. Never reuse a password.
#dreamcast_server = live
#dreamcast_host = games.example
#dreamcast_port = 7654
# Optional one-call overrides before the line number (*69 DC-Net, *68 Live).
#dreamcast_prefixes = off
# for Dreamcast Live, all off unless asked for: tell the "Dreamcast
# Now" site which game is being played; make the console a host of its own
# on the network (an address by DHCP) instead of hiding it behind the box;
# ask the network's router to pass the games' ports on (UPnP); keep an
# OpenVPN tunnel up to the network the IWANGO games' servers are in (needs
# a profile, given on the Dreamcast page)
#dreamcast_now = off
#dreamcast_lan = off
#dreamcast_upnp = off
#dreamcast_iwango = off

[status]
# lan (default) or off
listen = lan
port = 80
# password of the settings page (user name `admin`), quoted like a user
# secret. Empty: anyone on the LAN can change the settings.
admin_password = ""

[log]
# error, warn, info (default) or debug
level = info
```

### Writing the config back

`cfg_write(c, with_secrets, buf, cap)` prints every key in a fixed order.
With secrets the text loads back to an identical struct (the tests check the
round trip and that writing is a fixed point). Without, every secret is
printed as the bare word `<redacted>`, which the loader refuses, so a
redacted dump cannot be mistaken for a config file. The admin password is
redacted the same way when one is set; an empty one is printed as `""`, so
the dump tells whether the settings page is protected. `GET /config` serves
the redacted form.

`cfg_save(c, path, err, errsz)` stores a config so that a crash or power cut
leaves either the old file or the new one: the text with secrets is written
to `path.tmp` (mode 0600), synced with `fsync`, and renamed over `path`. A
config that does not pass `cfg_validate` is not written. On any failure the
temporary is removed, `path` is untouched and `err` says what went wrong.
The new file is mode 0600 whatever the old one was. The directory itself is
not synced: after a power cut right after the call the file is the old one
or the new one, never a torn one.

### Answer mode

Under **Modem Settings → Advanced**, choose an initial modulation for each
line. Automatic uses the saved Basic choices. A specific selection overrides
the modulation choices for incoming calls, keeping rate limits and transmit
level. Select Automatic again to restore the saved choices. A number profile
with its own modulation list takes precedence. Fixed console and link calls,
ACTS, WebTV toll-free calls and outgoing calls retain their own rules.

Some answer sequences need companion modes. For example, x2 needs V.34,
and Courier HST can start on V.22bis. A different initial result ends the
call before any user data passes. Later rate changes and retrains remain
possible. V.92 and HST need error control. Only one line can use x2 or
K56flex at once. An exact request for either fails if the slot is busy.

## API

```c
/* config.h */
void cfg_default(cfg_t *c);
int  cfg_validate(const cfg_t *c, char *err, size_t errsz);
int  cfg_parse(cfg_t *c, const char *name, const char *text, size_t len,
               char *err, size_t errsz);
int  cfg_load(cfg_t *c, const char *path, char *err, size_t errsz);
int  cfg_write(const cfg_t *c, int with_secrets, char *buf, size_t cap);
int  cfg_save(const cfg_t *c, const char *path, char *err, size_t errsz);

/* status.h */
void status_init(status_t *s);
void status_add_call(status_t *s, const st_call_t *call);
const st_call_t *status_call(const status_t *s, unsigned i);
int  status_render_html(const status_t *s, char *buf, size_t cap);
int  status_render_json(const status_t *s, char *buf, size_t cap);
int  status_render_call_log(const status_t *const ports[2], int port, uint32_t number, int json, char *buf, size_t cap);

/* settings.h */
int  settings_render_html(const cfg_t *c, int saved, const char *error,
                          char *buf, size_t cap);
int  settings_apply(const cfg_t *cur, const char *body, size_t len, cfg_t *out,
                    char *err, size_t errsz);

/* httpd.h */
void httpd_init(httpd_t *h, cfg_t *cfg, const status_t *status);
void httpd_on_save(httpd_t *h, int (*save)(void *ctx, const cfg_t *newcfg),
                   void *ctx);
int  httpd_listen(httpd_t *h, uint32_t bind_addr, uint16_t port, const char *ifname);
int  httpd_adopt(httpd_t *h, int fd, uint32_t now_ms);
void httpd_poll(httpd_t *h, uint32_t now_ms);
int  httpd_active(const httpd_t *h);
void httpd_close(httpd_t *h);
```

`cfg_parse`, `cfg_load`, `cfg_validate` and `cfg_save` return `CFG_OK` (0)
or `CFG_ERR` (-1); `cfg_load` also `CFG_DEFAULTS` (1). The writers and
renderers return the text length, or -1 if the buffer is too small; they
never write past `cap` and always NUL terminate. `CFG_TEXT_MAX`,
`CFG_TEXT_REDACTED_MAX`, `STATUS_HTML_MAX`, `STATUS_JSON_MAX` and
`SETTINGS_HTML_MAX` are sufficient buffer sizes for any content.
`settings_apply` returns `SETTINGS_OK` (0), `SETTINGS_INVALID` (1) or
`SETTINGS_BAD` (-1). IPv4 addresses in the structs are in host byte order.

Use in the daemon:

```c
static cfg_t cfg; static status_t st; static httpd_t web;
char err[CFG_ERR_MAX];

/* the settings form was posted: newcfg is valid, cfg is still the old one */
static int save(void *ctx, const cfg_t *newcfg)
{
    char err[CFG_ERR_MAX];
    if (cfg_save(newcfg, "/etc/v90d.conf", err, sizeof err) != CFG_OK) {
        log_error(err);
        return -1;                         /* the browser gets a 500 */
    }
    /* ... apply what differs between cfg and *newcfg ... */
    return 0;                              /* httpd now copies *newcfg into cfg */
}

if (cfg_load(&cfg, "/etc/v90d.conf", err, sizeof err) == CFG_ERR)
    die(err);                              /* or log it and run on defaults */
status_init(&st);
httpd_init(&web, &cfg, &st);
httpd_on_save(&web, save, NULL);
if (cfg.status_listen == CFG_LISTEN_LAN)
    httpd_listen(&web, lan_address, (uint16_t)cfg.status_port, "eth0");

for (;;) {
    /* ... modem ticks, PPP, keep st up to date ... */
    if (ten_ms_passed) httpd_poll(&web, now_ms);
}
```

`cfg_load` blocks on the file and belongs before the sample clock starts.
`httpd_poll` never blocks by itself; with nothing to do it is one `poll()`
system call with a zero timeout, so call it every 10 to 20 ms, not per
sample. The save callback runs inside `httpd_poll`, and `cfg_save` in it
blocks for a write, an `fsync` and a rename. A daemon that cannot afford
that while a call is up can copy `*newcfg` in the callback, return 0 and
store it when the line is idle.

`httpd_init` takes the config as `cfg_t *`, not `const`: after the callback
has returned 0 the server copies the new config into that struct, so the
form, `/config` and the daemon all see the new values. That copy is the only
write the server ever makes to it. Without a callback the form is shown but
cannot be posted (403).

## Two ports

The box has two telephone ports. Port 1 is configured by `[line]` and
`[modem]`, port 2 by `[line2]` and `[modem2]`, with the same keys, value
ranges and defaults (so each port has its own `number`, tones, rings, limits,
modulations, rate ceilings and `v92` switch). `[network] ppp_peer2` (default `10.64.64.3`)
is the address handed to the caller on port 2. Network, `[ppp]` with the user
list, status and log settings are shared. `modulations` takes, fastest
first: `v90, v34, v32bis, v22bis, v22, v21`.

In C, `cfg_t` holds port 1 in its old fields and port 2 in `port2`;
`cfg_for_port(c, 2, &view)` gives a `cfg_t` whose line and modem fields are
port 2's (applying it twice gives the original back).

Pages: `/line` and `/modem` for port 1, `/line2` and `/modem2` for port 2
(the forms carry a hidden `port=2`), with a Port 1 / Port 2 switch above the
form. The dashboard `/` shows both ports' state side by side and the tables
of port 1; `/port2` shows the tables of port 2. `/status.json` is port 1,
`/status2.json` port 2 (404 when the daemon serves one line only).

`/calls` (the Calls tab) is the call history of the box: the newest 20
finished calls of both ports in one table, newest first, each row saying
the port the call came in on, then when it began, how long it lasted, what
was dialed, the result, the modulation, the two rates, how it ended and a
link to the call's log (below).
Every port keeps its last 20 calls (`STATUS_MAX_CALLS`); the history is in
memory only, so a restart of the box empties it.

## The log of a call

Every answered call that a modem ran for keeps how its start-up went, in
memory with its line of history. `/calls` links to it ("Log");
`/calls/log?port=N&call=M` is the text and `/calls/log.json?port=N&call=M`
the same as JSON (404 when the history no longer has the call, or it has no
log). `M` is the call's `number` in the port's `status.json`, counted from 1
since start-up, so it begins again after a restart.

### The line report

Between the header and the timeline, the log of a call that moved data has
the values of its line in two blocks. Pairs of figures are towards the
caller / from the caller. A value that the modulation or the call does not
have gets no line.

    Link at connect
      Speed: 28800/33600 bit/s
      Symbol rate 3429/3429, carrier 1959/1959 Hz
      Sent signal: trellis 16 states, nonlinear on, shaping minimum
      Level: received -10.3 dBm0, sent -9 dBm0 (setting)
      SNR 39.7 dB, round trip 33 ms
      Error control: LAPM, 128-byte blocks, window 15
      Echo loss: near 14.0 dB, far 53.3 dB
      Response (dB): 150-2850 Hz flat, 3000 -0.6, 3150 -1.0, 3300 -1.7,
        3450 -3.0, 3600 -6.0, 3750 -11.3

    Link at the end
      Speed: 28800/33600, lowest 26400/33600, highest 31200/33600 bit/s
      Level: min -10.4, average -10.3, max -10.2 dBm0
      SNR: min 39.7, average 41.4, max 42.1 dB
      Timing offset -3.0 ppm, carrier offset 0.1 Hz
      Retrains: 0 requested, 0 granted
      Speed shifts: 0 requested; 1 granted (0 up, 0 down, 1 same speed)
      Blocks: 132 sent, 0 again; 268 received, 3 dropped
      Block errors: REJ 1 sent, 0 received; 0 timeouts
      Compression: sent 26884 -> 11646, received 27524 -> 26772 bytes

- *At connect* is the first second of undisturbed data after error control
  and PPP have begun, or the last seen when the call ended before that.
- *Sent* is the port's `tx_level`. In V.90 and V.92 the modem chooses the
  power itself within `v90_level`, and the line then says "sent up to -9
  dBm0". The speeds "lowest" and "highest" include those that held for less
  than a second.
- *Response* is the received level of the tones that a V.34 or V.90 start-up
  sends to probe the line, against the strongest of them. Neighbouring tones
  within 0.5 dB of it are one range, "flat". There are no tones at 900, 1200,
  1800 and 2400 Hz. It covers the line and the codec from the caller to us.
- *Remote ID* is the manufacturer ID that the caller's modem put into its
  V.42 XID frame, if any. It is whatever that modem sent: printable ASCII is
  shown as it is, any other octet as `<0xNN>`, and at most 64 octets are kept.
  When the ID is a known one, who made the modem stands behind it in
  brackets, as in `Remote ID: Flash (ZyXEL V.34)`; any other ID stands alone.
  The table (`known_id` in `report.c`) comes from one third-party manual, the
  documentation of the ID_SDL 4.03 Courier firmware, appendix 1, and "HST"
  from U.S. Robotics' own firmware. It therefore names the maker and at most
  the family, not the model. An ID must be equal to the listed one; only
  after `USR:ID_SDL ` and `HTS:` may other text follow. Open: the manual also
  lists `00` and `00'MIC'00`, whose octets it does not make clear, so they
  are left out; nor does it say whether the quotation marks it prints around
  parts of the longer USR and HTS forms are sent, and an ID with them has no
  name here.
- *Level* and *SNR* at the end are taken once a second while data moves. The
  first second after a start, a retrain or a change of speed is left out, and
  so are the second before a stop and the last three seconds of the call,
  which can hold the end of the caller's signal. A call with less than four
  such seconds has no such line.
- *Requested* is what we began, *granted* what the caller began and we
  followed. A *speed shift* is a stop of the data for a change of rate
  without a retrain. It counts once, by the sum of the two rates before and
  after it: higher is up, lower is down, equal is the same speed. A shift
  that turns into a retrain is not a shift, nor is one that the call ends in;
  of our own requests, those are counted as "not completed".
- *Blocks* are LAPM I frames or MNP LT frames; *again* are those we sent a
  second time, *dropped* those received that could not be used. *Timeouts*
  are expiries of the acknowledgement timer (T401).
- When a retrain changed the symbol rate, the coding, the round trip or the
  response (by 0.5 dB or more), the end block has the new values too.

The system log has one line at connect and one at the end:

    port 1: connected: V.34 28800/33600 bit/s, sym 3429/3429, level -10.3 dBm0, SNR 39.7 dB, round trip 33 ms
    port 1: line: level -10.4/-10.3/-10.2 dBm0, SNR 39.7/41.4/42.1 dB (min/avg/max), shifts 0 requested 1 granted, retrains 0/0

The status page shows the values of a call in progress in its Connection
table, with the lowest and highest level and SNR since connect, and a graph:
the spectrum of the received signal now, and over it the response of the
line. The two are different things: the first moves with what the modem
sends, the second is the line as last measured. Enlarge opens the graph with
the sent signal, the lowest and highest of the received one since the window
was opened (kept by the browser), and the figures of each tone. "Connect report" opens the first block while the call is up (`/live.txt?port=N`).

The page's script asks for `/live.json?port=N` once a second while the page
is visible, and changes the cells in place. The reply has `call` and `line`
(the page is loaded again when either has changed), the texts of the cells
(`v`, `m`), the response as `resp` (0.1 dB), and the levels of the received
signal as `rx`: 64 bands of 62.5 Hz, two hexadecimal digits each, 2 (dBm0 +
100). With `&tx=1` it has those of the sent signal (`tx`) and the SNR of
each tone (`snr`, 0.1 dB). Both signals are measured once a second in the
data mode of every call, whether or not a page is open.

`status.json` has the report of the call in progress as `report` (`null`
without one), and `/calls/log.json` that of the logged call: `connect` and
`last` (the two moments), the ranges `level_dbm0` and `snr_db`, the counts,
and `remote_id`, with `remote_id_name` for a known one. The start-up
recording's JSON has it without both.

`/calls/log.json` also has `spectrum`, for a call with at least four seconds
of undisturbed data: `bands` (64), and as `rx` in the live reply `rx` and
`tx`, the received and the sent signal in the last second that counted, and
`rx_min`, `rx_max` and `rx_avg`, the lowest, the highest and the average of
the received one in the call. The seconds that count are those of *Level* above. The start-up
recording's JSON does not have it.

### The ratings

On the status page a coloured dot stands after each value that is rated:
green for good, amber for fair, red for poor. It is a button; a click, a tap
or the keyboard opens a popup with the rating in words, what the value means,
and the three limits with the one in force marked. The dot beside the state
is the line's own rating. `status.json` has the ratings as `rating`: each
rated value by its key, `line`, and `limit`, the value that holds the line
down; a value that is not rated is absent. The live reply has them as `r`,
and the limits of the SNR as `l`. The call log has no ratings.

| Value | Key | Good | Fair | Poor | Source of the limits |
|---|---|---|---|---|---|
| Downstream, V.90, V.92, x2, K56flex | `down` | 40000 bit/s and up | less | - | simulation: 40000 is reached with noise at -65 dBm0, 37333 at -59, 34666 at -56 |
| Round trip | `rtd` | up to 50 ms | to 300 | over | provisional |
| Receive level | `level` | -9 to -25 dBm0 | to -35, or louder than -9 | under -35 | simulation with noise at -65 dBm0: V.34 has 28800 at -26, 21600 at -35 and does not start at -44. "Louder than -9" is provisional |
| SNR, V.34 and the upstream of V.90, x2, K56flex | `snr` | 34 dB and up | from 25 | under 25 | simulation: 28800 needs 35 dB, 26400 33, 19200 26, 16800 23 |
| SNR, V.22bis, V.22, Bell 212A | `snr` | 6 dB over the need | 3 to 6 | under 3 | need at 2400: 20 dB, simulation (no errors at 20.0, first at 19.1); at 1200: 13 dB, from theory (4 points instead of 16 need 7 dB less). The margins are provisional |
| Echo loss | `echo` | near 12, far 30 dB and up | near 6, far 20 | below | near: simulation with a caller at -29 dBm0: no loss of speed at 15, up to two steps in V.90 at 12 and 9, no start at 3. Far: provisional |
| Line response at 3000 Hz | `resp` | up to 5 dB down | to 8 | over 8 | simulation: at 5 dB 28800 or more upstream, at 8 dB 21600 to 26400, at 9 dB 16800 to 21600, at 12 dB 9600 to 12000 |
| Blocks sent again or dropped in the last minute | `blocks` | up to 1 % | to 5 % | over 5 % | provisional |
| Retrains | `retr` | none | 1 in 10 minutes | more | provisional |
| Speed shifts down | `shift` | none | 1 or 2 in 10 minutes | more | provisional |

"Provisional" is a rule of thumb that no simulation or bad line has confirmed
yet. The simulation is this library's modem answering its own caller; every
recorded call so far is on a very good line, so those calls can show a limit
to be too strict but not that it is right.

- The line's rating is the worst of SNR, response, blocks, retrains, speed
  shifts and downstream speed. Echo, level and round trip do not lower it:
  the modem corrects for them.
- Level, SNR and echo loss are averages over the last ten seconds of
  undisturbed data, rated from five on; retrains and shifts are rated ten
  seconds after data began, blocks from 100 blocks in the last minute on. In a call shorter than
  ten minutes the counts are held against the limit of ten minutes.
- A rating changes once the new one has held for five seconds.
- V.34 and the V.34 upstream of the PCM modulations take their speed from the
  SNR, so its margin over the speed is always small and the SNR itself is
  rated. V.22bis has a fixed speed, so there the margin counts.
- The SNR is not rated in V.32 and V.32bis (the receiver gives none), HST
  (the receiver's own error hides the margin at 14400), V.FC and V.92 (in
  simulation the V.92 upstream has 48 dB or more, or does not start).
- The downstream speed is not rated when the port's own setting allows less
  than 40000 bit/s.
- Above 3400 Hz every phone port filters, so that part of the response is
  shown and never rated.
- A shift to the same speed does not count, nor does a retrain before data
  first moved, as when a V.92 start-up falls back to V.34. The Retrains row
  and the log show the call's total, with those of the start-up.

An answered V.FC call's text ends with its start-up as our receiver saw
it (libv90modem's `v90m_get_vfc_start`): the start-up's error ("none" for
a call that reached data mode, however it ended), the caller's switch, R,
C0 (and whether it is a WebTV's) and mark, its S (when it was heard after
our training 1 began, how loud, against our echo's residue) and how many
symbols after its switch its E came, the records of its message (its
sequence 2, six at most, each its tag << 20 | value as sent, in hex: what
libv90modem needs from a WebTV to support its message, so copy that line
for it; read with `vfc_webtv` on), whether its S came late (in our silence, after our zeros) and
how many locks on its training were dropped (with the last one's known
symbols missed), our training 1's switch, R and line estimate, the known
symbols missed and the last 64 bits decoded. The JSON has it as
`vfc_start` (null on any other call; a value not measured is null; the
records as `rec`, a list of hex strings, with `n_rec`, `s_late`, `s_drops`
and `drop_bad`; all null from a library before 0.8.13).

From libv90modem 0.8.16 the block also has the caller's clock, as our
receiver held it when our sequence 2 began: "Caller clock: +12 ppm
(Courier family)", positive when the caller's symbols are longer than
ours. A Courier's is within some 100 ppm of ours. A Rockwell V.FC modem
(D-Modem among them) runs at 3422.22 baud, about 1855 ppm longer; the
library takes a clock 1000 to 2700 ppm longer for a Rockwell's and sends
our sequence 2 and data at it: "(Rockwell family: our sequence 2 and data
at its clock)". With `vfc_webtv` off it never does, and such a clock reads
"(a Rockwell's, but ours sent at our clock: the WebTV adaptations off)".
A clock 1000 ppm or more off that is not a Rockwell's reads "(neither
family's: ours sent at our clock)"; before our sequence 2 began, "not
measured". The JSON has `clock_ppm` (null when not measured) and
`rockwell` (true or false). A library before 0.8.16 fills neither: no
line, and both null.

With libv90modem 0.8.20 or later, a V.FC call with six caller records
also shows how many consecutive one bits followed the sixth record
(up to 4096) and whether the answerer repeated the rate delimiter R.
The call log JSON includes the count in `post_ones` and a boolean
`r_repeated`. Both fields are null if the library lacks these measurements.
Repeating R during start-up does not count as a data-mode retrain.

When V.92's answerer gives its PCM upload up because no upload rate the
caller's modem allows fits its design (libv90modem's decision
`v92_no_rate`, a retrain to V.90), the timeline has a line for it at its
time, and the JSON lists it in `decisions` (`at_ms`, `rule`, `action`,
`count`; an empty list otherwise). The system log has every decision as
before. From libv90modem 0.8.14 the line ends with the first record's own
figures, "record: 8412 ms, V.92, down 48000, up 0 bit/s, SNR 38.5 dB",
and the JSON entry has them as `ms`, `modulation`, `tx_bps`, `rx_bps` and
`snr_db10` (null when not measured). A record made in the call's first
start-up has the call's time from its first sample, V.92, the downstream
rate the caller chose (0 before it chose one), no upstream rate and the
PCM upstream training's SNR; one made later, data mode's. A library
before 0.8.14 gave a start-up's record 0 ms, no modulation, 0/0 and no
SNR.

From libv90modem 0.9.4 V.92's answerer checks the caller's B1u before data
mode: of its first 144 symbols, how many sat on their points. Under the
library's threshold (100) the start-up fails there and the call retrains,
as V.90 or, from libv90modem 0.9.8, once more as V.92 after a call that had
V.92 data (a caller whose clock runs apart from ours). The system log has a
line for each V.92 start-up, "V.92 start-up at 7.412 s: B1u fit 131 of 144,
gate 100: passed" (or "failed, retraining"), and the call's diagnostics
JSON has `b1u_fit` and `build_b1u_min` in `phase2` (-1: not measured).
V.92's upload also has a bits watch that is always on: 4 s of garbled data
after HDLC fill was seen retrains, decision `v92_garbled` in the system log.

An answered call's text says, after "Last on", the start-up step our
modem began last for a caller without V.8 (libv90modem's `v90m_get_step`,
0.8.14): HST, V.22bis (its wait, and V.22 and Bell 212A on the caller's
signal), Bell 212A, V.21, Bell 103, V.23, V.32bis or V.FC, and when, ms
after our answer tone began (65535 at most) and when the tone began in
the call: "Last step without V.8: V.21, 18000 ms after our answer tone
(which began 612 ms into the call)", "none" after V.8. That is the step
a call that failed in its start-up failed in. The JSON has it as `step`
(`name`, `step_ms`, `ans_ms`; null with no step). The status page shows
the step live while such a caller trains ("Start-up Step").

The modulation is named as libv90modem 0.8.14 names it (`v90m_get_conn`):
a V.32 modem's call (its rate signal without V.32bis's bits) is V.32, one
at 16800 or 19200 bit/s V.32terbo, on the status page, in `status.json`,
the calls and their log ("Modulation chosen", the timeline and "Last on",
once data mode said which), the system log and the terminal menu. The
library's own modulation, and the dial-out modem's CONNECT line ("V32"),
name the whole family as before.

A call's text says, after "Modem error", how many retrains it began
(libv90modem's `v90m_stats.retrains`, either end's: "Retrains: 3"). From
libv90modem 0.8.15 V.FC's answerer answers a retrain the caller asks for
in data mode (a USR Courier's after its escape and `ATO1`), where before
the call was lost, so a V.FC call counts them too. The timeline then goes
on past data mode with each stop of the data, in time order, worded as the
system log's "data stopped" line: "31.2  data stopped 0.12 s, 8.4 s after
PPP came up: a retrain begun by the caller, 28800/28800 -> 28800/28800
bit/s" (a rate renegotiation says so; who began it as libv90modem tells,
nothing when it does not; V.32terbo and V.32 named on a V.32 family stop
as the system log names them). The header then reads "... up to data
mode, then the data's stops". A retrain the call ended in (or any stop of
a call that ended "retrain failed") has the line with no length and its
rates before it alone, and ends "data never moved again: the call ended
30.01 s later". Each call keeps the newest 4 stops; "... N earlier stops
of the data not kept" says how many went before. A call that ended in a
retrain that failed says "retrain failed" as its end in the text, the
JSON (`retrain_failed`) and its row; the modem error says why:
`ANS_ERR_RETRAINS` for one more retrain than the limit (V.FC's fourth in a
row, one forgotten a minute of data), `VFCA_ERR_RETRAIN` for a V.FC
caller's that did not complete in 30 s (both by libv90modem's own
`v90m_err_name`; v90d holds no table of its own).

The JSON has them as `retrains`, `stops_total` (every stop of the call,
the kept ones and those before them) and `stops`, oldest first, each with
`at_ms` and `dur_ms` (the timeline's clock), `since_ip_ms` (null: PPP's
IP was not up), `kind` (`retrain` or `renegotiation`), `cause`
(libv90modem's `v90m_cause_name`: `far` the caller, `ours`, `rx_errors`,
`rx_lost`, `host`, `rx_frames`, `ec_silent` the caller answered none of
error control's polls; null not known; a stop with more than one retrain
names the last), `mod_before` and
`mod_after` (`v32terbo`, `v32bis` or `v32` where the line names one, else
null), `tx_before`, `rx_before`, `open` (`true`: the call ended in it)
and `tx_after`, `rx_after` (null when open), bit/s.

On `/calls` the script (/ui.js) opens the text in a window on the page, with
Copy and Close (Esc or a click outside close it too). Tab goes round inside
it, and only the reply to the link followed last is shown. Copy uses the old
`execCommand`, as the clipboard's newer interface needs https; where it does
not work the text is left selected. Without the script, or when the text
cannot be had (the login has ended), the link is followed as any other. The
page of calls is read again every 15 s: by the script, which waits while a
log is open, or without script by a `meta refresh`.

The newest four pictures per port appear as thumbnails. Clicking one
opens the enlarged Start-up picture tab. The Log link opens the text
tab with Copy log. Use the arrow keys to switch tabs.

The third tab, Line response, is there for a call whose report has the
response or whose log has a spectrum. It draws both in one graph, as the
status page does for a call in progress: the modem's signal as the average
of the call, its lowest to highest in the call, the last of the sent signal,
and the response with a mark at each measured frequency. The figures of the
response stand in a table below the graph.

Every call a modem ran for keeps a spectrogram of its first seconds, both ways: what
we heard and what we sent, in 64 bands of 62.5 Hz (0 to 4000 Hz) 50 times a
second, from the answer (or, on the dial-out modem, the end of the
dialling) up to data mode, the end of the call or 20 s. The capture is
libv90modem's (`v90m_spec_*`, 0.8.11); it stops at data mode, so nothing
of what the call carried is kept. At the end of the call the daemon writes
it to `/tmp/v90d.spec/<port>-<call>.bin` (port 3 for the dial-out modem):
two `V9SP` blocks as `v90m_spec_write()` makes them, received then sent,
128 KB at most. The newest 4 calls of a port are kept, older ones deleted,
and the folder is emptied when the daemon starts, as the call numbers begin
again. `GET /calls/spec?port=N&call=M` serves the file as
`application/octet-stream` behind the login of the logs (401 without it,
as for the JSON); 404 when there is none, 400 when the address names no
call. The script asks for it and for `/calls/log.json` with the link's
query, and draws on a canvas "Caller, heard" above "Us, sent" (on calls we
made "Answerer, heard" and "Us, calling: sent"), seconds along, 0 to
4000 Hz up, -70 to -5 dBm0 from dark blue through red and yellow to white,
and a line at each event of the timeline labelled with its stage and
modulation. Without a picture (404, or one with nothing in it) it says "No
start-up picture kept for this call" in its tab; the text and Copy are the
same either way.

It says what we offered, whether the caller used V.8, the caller's V.8 menu
(CM) and our joint menu (JM), the furthest stage reached, the modulation
chosen, the one the modem was last on and why, whether data mode was reached
and why the modem ended the call, then a timeline of the changes up to data
mode (`STATUS_NEG_EVENTS`, 16; when there are more, the last place holds the
newest and the log says how many are missing). The names of stages,
modulations and errors are libv90modem's (`v90m_phase_name`,
`v90m_conn_name`, `v90m_err_name`: see its docs/api.md, "Start-up
diagnostics" and "The negotiation").

- A modulation is "chosen" only once the library takes it as such. "Last on"
  and a timeline line's `on ...` say more: `fallback`, ours for a caller
  without V.8, nothing of the caller heard on it; `heard`, the caller's
  signal for it came (x2 and K56flex too); `V.8`, the JM chose it; `QC`, a
  V.92 Quick Connect.
- The menus list what V.8 itself names (V.23 and V.17 too, which the modem
  does not have). "Not received": no CM came, or none we understood. "None
  (V.92 Quick Connect)": a Quick Connect took V.8's place, which has no
  menus. One that fell back to V.8 shows that V.8's menus.
- "PCM (Analog)" and "PCM (Digital)" are the ends of a V.90 or V.92
  connection: the caller's is the analogue one, ours the digital one. "V.8
  yes" also stands from the moment V.8 chose a modulation.
- Stage `v8` is also passed by a caller that sends no V.8.
- The error is "none" when the call ended while the modem was still running,
  for instance because the caller hung up.
- "Login" (after "Ended") says how the PPP login went and who decided it:
  "none", "local list accepted" or "rejected", "RADIUS accepted", "RADIUS
  rejected, local list accepted" (or "rejected"), "RADIUS did not answer,
  local list accepted" (or "rejected"). JSON `login`: `none`,
  `local_accept`, `local_reject`, `radius_accept`,
  `radius_reject_local_accept`, `radius_reject_local_reject`,
  `radius_silent_local_accept`, `radius_silent_local_reject`.

In the JSON, `quick_connect` is `true` or `false`; `v8_menu` is `null` or
`{"cm":{"modes":[...],"pcm":[...]},"jm":{...}}`; `trying` and `basis`
(`none`, `trying`, `heard`, `v8`, `qc`) stand in the object and in each
event.

## Status views

- `GET /` shows telephone lines, recent calls, system status and the
  selected line's connection, PPP and counters. The page refreshes every
  five seconds unless a call popup is open.
- A call to a line's own number is named by its number and its source, on both
  lines' State, in the Call column of the tables and in the system log: "202
  from line 1" (a telephone or modem on line 1 dialed it), "202 from serial
  port, line 1" (`ATD` of a computer), "202 from server" (the Calling page) and
  "202 from server, callback". The number of the source is the caller ID. In
  `status.json` such a call has `source` (`line`, `serial`, `server`,
  `callback`) and `source_line` (1, 2, or 0 for the server's own number).
- A callback is named the same way on the Lines page, the PPP page, in the Call
  Log, the system log and `status.json` (`status_back_words`): "Waiting to call
  back alice at 5551234 on line 2, try 2 of 3 in 30 s". While it waits, the line
  has a **Cancel** button, a `POST /hangup` with the number of the call to come.
  In `status.json` `callback` is `null` or has `state` (`agreed`, `waiting`,
  `calling`, `login`, `connected`), `text`, `source` of the number (`line`,
  `radius`, `client`), `required`, `tries` and `in_s`, the seconds to the next
  try. A call that ended because of a callback has `callback_end`, the text.
- A line in a call has a **Hang up** button in its State cell, from dial
  tone and ringing through training, the terminal menu, PPP, a board, a
  raw or telnet service, a game or an L2TP call, until the call is
  already ending
  (`can_hang_up` in `status.json`). The page's script asks first in a
  small dialog ("Are you sure you want to hang up?", Yes or No; No, Escape
  or a click outside it does nothing); without the script the button posts
  at once. The post (`POST /hangup`) ends that call on that port only,
  as hanging up from our side does: the modem releases V.42 and PPP in
  order (the caller's PPP is told), a call still training stops at once,
  and one not yet answered is never answered. The caller then hears
  silence and busy tone until they hang up, as after any call the box
  ends; the box cannot put a telephone on hook. The call is in the
  history with `end` `operator_hangup` ("hung up from the web page"), and
  `tel_result` `operator` when it was never answered. Settings saved
  during the call are written once every line is on hook, as always. The
  dial-out modem's line (Services, FXO) has no button. While a computer on a
  line's serial port calls the other line, both lines have the button, for that
  one call.
- The left menu groups modem controls under Basic, Line repair and Advanced.
  V.FC remains a modulation. Services → WebTV (`/webtv`) selects the shared
  server, and each line chooses its own service. Administration → Firmware controls
  the daily GitHub check. Installation always requires a separate action.
- `GET /ntp.txt` is what the row "Time" opens with Details: the state of the
  network time and the figures of its servers, as ntpd and the kernel gave
  them (`srv/ntpsvc.h`). It is worked out when it is asked for.
- `GET /status.json` is one object: `uptime_s`, `service`, `v92`,
  `ppp_compression` and `ppp_encryption` (the settings `service` of the port,
  `v92`, `[ppp] deflate` or `mppc`, and whether a call may be encrypted,
  `true` or `false`), `line`, `can_hang_up` (`true` while the line's
  call can be ended from the page: the Hang up button), `modulation` (`none`,
  `v90`, `v34`, `v32bis`, `v22bis`, `v22`, `v21`, `v92`, `bell103`,
  `bell212a`, `x2`, `k56flex`, `v23`, `hst`, `vfc`, `v32terbo` or `v32`:
  from libv90modem 0.8.14 a V.32 modem's call is `v32` and one at 16800 or
  19200 `v32terbo`, where both were `v32bis` before),
  `down_bps`, `up_bps`, `rtd_ms`, `rx_level_dbm0`, `snr_db`, `step` and
  `step_ms` (while a caller without V.8 trains: the start-up step the modem
  is on, as `modulation` names it, and when it began, ms after our answer
  tone; both `null` otherwise), `retraining` (`true` while the modem
  retrains, data stopped: from libv90modem 0.8.15 a V.FC caller's retrain
  answered too, which lasts some 0.12 s, so a page read once a second
  catches few of them) and `retrains` (begun in this call, 0 with no
  call), `v42` (`off`, `detect`, `async`, `lapm` or `mnp`),
  `error_control` (agreed protocol), `modem_compression` (`none`, `v42bis`,
  `v44` or `mnp5`), `dictionary_tx` and `dictionary_rx` (codewords), `max_string`
  (V.42bis bytes), `retransmits` (resent LAPM I or MNP LT frames), `rate_changes`
  (changes of connected rates). Detailed call logs keep these link fields
  after hangup. A zero dictionary or string size means unavailable.
  The existing fields include
  `compression` (the modem's: V.42bis, V.44 or MNP 5 in use), `ppp` (`phase`,
  `peer_name`, `peer_ip`, `local_ip`, and for PPP compression in this call
  `comp_tx` and `comp_rx`: `none`, `deflate`, `mppc`, `mppe` (encryption) or
  `mppc_mppe` (compressed, then encrypted) towards and from the
  caller, `comp_tx_in` / `comp_tx_out`: octets of IP given to the compressor
  and octets sent for them, `comp_rx_in` / `comp_rx_out`: octets received
  compressed and the IP in them, `mppe_weak`: `true` when the MPPE in use
  was keyed from MS-CHAP v1, the same key both ways, which is weak),
  `multilink` (`null`, or for a connection that has or had both lines
  `lines`, those it has now, and `down_bps` and `up_bps`, their speed together),
  `counters` (`rx_octets`, `tx_octets`, `rx_packets`, `tx_packets`,
  `rx_errors`, `tx_errors`), `calls_total` and `calls`, newest first, each
  with `number`, `log` (`true` when the call has a log, above), `start`
  (ISO 8601 UTC or `null` when the clock was not set), `start_unix`, `duration_s`, `dialed`, `tel_result`, `modulation`,
  `down_bps`, `up_bps`, `end`, `retrains` (libv90modem 0.8.15: the
  retrains the call began, as its log says; `null` when no modem ran) and,
  for a call that shared its connection with the other line, `multilink_line`.
  The status page's Line section has the same as "Retraining" and
  "Retrains", and a line's box a "Retraining" row while it retrains.
- `GET /ppp/status` and `/ppp/status2` show the PPP of line 1 and 2: the
  session, a table of what each side asked for and what came of it, and the
  counters. After the call it shows the last call. `GET
  /ppp/log?port=P&call=N` has that table for a listed call and its control
  packets (`&group=G` one protocol's), and `/ppp/log.txt?port=P&call=N` is the
  same as a file. The log is held in memory, without passwords, challenges or
  keys; it has the name of a user whose login was accepted.
- `GET /config` is the redacted canonical config as plain text.

A call record (`st_call_t`) carries, next to what the modem and PPP made of
the call, how it went at the telephone level: `dialed`, the digits the
caller dialed (up to 20, empty if not known), and `tel_result`:

| `tel_result` | JSON | HTML | Meaning |
|---|---|---|---|
| `ST_TEL_ANSWERED` (0) | `answered` | answered | we answered; `end` tells the rest |
| `ST_TEL_BUSY` | `busy` | busy | got the busy signal (`busy_chance`) |
| `ST_TEL_WRONG_NUMBER` | `wrong_number` | wrong number | dialed something else than `number` |
| `ST_TEL_ABANDONED` | `abandoned` | hung up, aborted | caller hung up before we answered, or before dialling a number |
| `ST_TEL_DROPPED` | `dropped` | line dropped | simulated line drop (`drop_mean`) |
| `ST_TEL_SESSION_LIMIT` | `session_limit` | session limit | `session_limit` reached |
| `ST_TEL_IDLE` | `idle` | idle timeout | `idle_timeout` reached |
| `ST_TEL_DIALED` | `dialed` | dialed | the dial-out modem dialed (outgoing) |
| `ST_TEL_OPERATOR` | `operator` | hung up from the web page | the Hang up button ended it before we answered |

A call ended with the Hang up button has `end` `operator_hangup` ("hung up
from the web page"), whatever happened on the line after it; the other
values of `end` are `none`, `caller_hangup`, `carrier_lost`,
`train_failed`, `auth_failed`, `ppp_closed`, `echo_timeout`, `local`,
`error`, `retrain_failed`, `encryption_required` ("encryption required,
not agreed": the RADIUS server required it for this user, or the caller asked
for it, and it did not come up) and `line_fault` (the line's driver reported
a fault during the call) (`far_end_hangup` for a dial-out call the
other end hung up), and new ones are only ever added.

The daemon fills both in and also adds calls that were never answered; the
counter on the page ("Calls") counts every `status_add_call`.

Both renderers emit pure ASCII whatever the struct holds. The peer name and
the dialed digits come from the caller: in HTML `& < > " '` become entities
and anything outside printable ASCII is shown as `\xHH`; in JSON it becomes
`\"`, `\\` or `\u00HH` (also for `< > &`). Enum fields outside their range
print as `unknown`, a corrupt call ring is clamped.

The line settings (number, busy chance, drop mean) are not repeated in the
status views: the renderers see only `status_t`. They are in `/config` and
on the settings page.

## Settings form

`GET /settings` is one plain HTML form in the look of the status page:
tables of text inputs, a few selects, checkboxes and a Save button. No
script, no external resource, no automatic refresh; it works in a browser
of the dial-up era as well as in a current one. It covers

- the telephone line: phone number, tones, rings before answer, busy
  chance, line drop mean, session limit, idle timeout;
- the modem: modulations (one checkbox each), max downstream and upstream,
  and the V.92 switch (off, or on: PCM upstream for callers whose modem
  asks for it, for example `AT+PIG=0` on Conexant modems; a max upstream
  above 33600 lets it go faster);
- PPP: login methods, encryption, compression, name servers, callback and
  the user table, 16 rows of name and password;
- the admin password of the page itself, and a checkbox to remove it.

Everything else in the config (the PPP addresses, the status port ...)
is not on the form and is carried over unchanged.

Passwords are never sent to the browser, not the users' and not the admin
password; the password inputs are always empty. Therefore:

- an empty password next to the name of a current user keeps that user's
  password (wherever the row has moved), a typed one replaces it;
- a name that is not a current user needs a password. An empty secret for
  a new user can only be set in the config file. This is deliberate: a
  rename with the field left empty would otherwise make an account with no
  password;
- a row with an empty name is dropped and the rows below close up; a
  password in a row without a name is an error;
- an empty admin password field keeps the admin password.

User names are octet strings. A name that is valid UTF-8 without control
characters is put into its input as it is, and the browser returns the
same octets. Any other name (Latin-1, control octets) would come back
changed, so its row shows the name as text with `\xHH` and has no name
input: such a user can get a new password here but is renamed or removed
in the config file only.

`POST /settings` takes the form back as
`application/x-www-form-urlencoded`. A field that is absent keeps its
current value, so `curl -H 'Origin: http://box' -d busy_chance=50 http://box/settings`
works (a post must say where it comes from, see below). The
field names are the config keys (`number`, `tones`, `rings`, `busy_chance`,
`drop_mean`, `session_limit`, `idle_timeout`, `auth`, `max_downstream`,
`max_upstream`, `v92`, `mppe`, `callback`, `callback_wait`, `callback_number`, `echo_interval`, `mru`, `admin_password`), plus the
checkboxes `login_mschapv2`, `login_mschapv1`, `login_chap`, `login_pap`, `mppe_128`, `mppe_56`, `mppe_40`, `deflate`,
`mppc`, `give_dns`, `vj`, `field_compression` and `mschap1_lm_ok` (1 or 0; with `ppp_form` = 1 those absent are off), `multilink`, `user0`..`user15`, `pass0`..`pass15`, `link0`..`link15` (1 or 2), `back0`..`back15` (callback: 0 off, 1 optional, 2 required),
`mod_v90`, `mod_v34`, `mod_v32bis`, `mod_v22bis`, `mod_v22`, `mod_v21` (1 or 0), `mods` (1: the
`mod_` fields present are the whole set, as with the browser's checkboxes)
and `admin_clear` (1: remove the admin password). The server decodes the
body into a candidate built from the current config and runs
`cfg_validate` on it:

| Outcome | Answer |
|---|---|
| saved: the callback returned 0 | 303 to `/settings?saved=1`, which shows "Settings saved." |
| a value is wrong (`rings=0`, a new user without password, `chap` without users ...) | 400 with the form again, the message of the config loader, and the values as posted |
| the body is malformed: bad percent escape, NUL octet, a field twice, an unknown field, a pair without `=` | 400, plain text |
| the callback returned nonzero | 500, plain text |

Nothing is changed unless the answer is 303. Only the first problem is
reported. A number field that is not a number shows its old value again.

All values are HTML-escaped where they are rendered, the error message
included.

## HTTP server behaviour

| Request | Answer |
|---|---|
| `GET` or `HEAD` on `/`, `/calls`, `/status.json`, `/config` (query string ignored) | 200 |
| `GET` or `HEAD` on `/calls/log`, `/calls/log.json` with `port=N&call=M` | 200, or 404 when there is no such log |
| `GET` or `HEAD` on `/ppp/log`, `/ppp/log.txt` with `port=P&call=N` | 200, or 404 when there is no such log |
| `GET` or `HEAD` on `/live.json`, `/live.txt` with `port=N` | 200, or 404 when there is no such line; `/live.txt` also 404 while no call has its values |
| `GET` or `HEAD` on `/calls/spec` with `port=N&call=M` | 200 with the call's start-up picture, 404 when none is kept, 400 when the address names no call |
| `GET` or `HEAD` on `/settings` | 200, or 401 (below) |
| `POST` on `/settings` | 303, or one of the refusals below |
| any view, an admin password is set, no session cookie and no `Authorization` header | 303 to `/login` for the pages, 401 for `/status.json`, `/live.json`, `/calls/log.json`, `/calls/spec` and for posts |
| `POST /login` with the user name `admin` and the admin password | 303 to `/` with the session cookie; wrong: 401 with the page again, then 429 (with `Retry-After`) for that client address, a second at first and twice as long after each further wrong login, up to a minute |
| `GET /logout` from a page of the box (an `Origin` or `Referer` naming the host in `Host`, as the Logout link sends) | 303 to `/`, the session of that cookie is over |
| `GET /logout` otherwise (another site's link, or no `Referer`) | 200, a page with a Log Out button that posts to `/logout`; the session goes on |
| `POST /logout` | as the GET from a page of the box; refused (403) like any other post that comes from another site or does not say |
| `POST /restart` (authorised, same origin) | 200, and `restart_asked` is set for the owner of the server |
| `POST /hangup`, a form `port=N&call=M` (authorised, same origin): a line's Hang up button | 303 to the line's status page, and `hangup_call[N-1]` is set to `M` for the owner of the server, who ends the call if it is still call `M` of port `N`; 409 when the line has no call that can be ended or `M` is not its call now, 400 for a port the box lacks |
| any method but `POST` on `/hangup` | 405 with `Allow: POST`; the question is a dialog of the page's script, never a page |
| `POST /calling/dial`, a form `number=DIGITS&from=N` (authorised, same origin): the Dial form of the Calling page; `from` is the line whose number is shown, 0 the server's own | 303 to `/calling`, 400 when the number or the line is none, 409 with the reason when the line is not rung |
| any method but `POST` on `/calling/dial` | 405 with `Allow: POST` |
| `GET` or `HEAD` on `/cgi-bin/login` | 302 to `/` (the stock firmware of the HT802 sent browsers there for good, and browsers remember) |
| `GET` or `HEAD` on any other path | 404 |
| any other method, and `POST` anywhere else | 405 with `Allow: GET, HEAD` (`GET, HEAD, POST` on `/settings`) |
| malformed request line, control or NUL byte in the head, target not starting with `/` | 400 |
| head larger than 2048 bytes | 431 |
| request (head and body) not complete 5 s after the connection was taken | 408 |
| fifth simultaneous connection | 503, closed at once |

Refusals of a `POST /settings`, in the order they are checked:

| Condition | Answer |
|---|---|
| an admin password is set and the request lacks the right credentials | 401 with `WWW-Authenticate: Basic realm="v90d settings"` |
| no save callback registered | 403 |
| an `Origin` header that does not name the host in `Host`; without `Origin`, a `Referer` whose host is not the one in `Host`, or no `Referer` either | 403 |
| `Transfer-Encoding` present; `Content-Type` or `Content-Length` twice | 400 |
| `Content-Type` is not `application/x-www-form-urlencoded` (parameters allowed) | 415 |
| no `Content-Length` | 411 |
| `Content-Length` not a plain number | 400 |
| `Content-Length` above 9216 | 413, at once, the body is not read |
| malformed body, unacceptable value, failed save | 400, 400, 500 as in the table above |

- HTTP/1.0 answers with `Content-Length` and `Connection: close`; one
  request per connection, anything after the first request is discarded.
- The path is compared byte for byte with the paths served. It is
  never decoded and never reaches the file system, so there is nothing for
  `..`, `%2e` or NUL tricks to traverse.
- Fixed table of 4 connections, each with a 2048 byte request buffer and a
  response buffer (28 KiB) that holds the whole response, so a slow reader
  costs nothing but its slot, and only until the 10 s send deadline. The
  whole `httpd_t` is about 125 KB.
- The body of a post is collected in the connection's response buffer,
  which is idle until the answer is built; it is decoded into a config on
  the stack before the answer overwrites it. The largest form a browser
  can send (16 names of 63 and passwords of 64 octets, every octet
  percent-encoded) is about 6.8 KB.
- The 5 s receive deadline covers the whole request, head and body; it is
  not an idle timer: sending a byte now and then does not extend it.
- After the response the server shuts down its side and discards input
  until the client closes or 1 s has passed, so the close does not reset
  the connection under an unread response.
- Responses carry `Cache-Control: no-store`,
  `X-Content-Type-Options: nosniff` and a `Content-Security-Policy` that
  allows nothing but the page's inline style, the box's own script and what
  that script reads from the box, forms that post to the server itself, and
  no framing by other pages.
- Request headers are matched by name in any case. A header the server
  acts on (`Authorization`, `Origin`, `Host`, `Content-Type`,
  `Content-Length`) must not appear twice.

### Who may change the settings

- With `admin_password` empty, anyone who can reach the server. That is
  the default, as on a box fresh from the factory; set a password on the
  form.
- With a password set, `/settings` needs HTTP Basic authentication (RFC
  7617), user name `admin`. Credentials are compared in constant time. The
  status page, the JSON and `/config` stay open. Wrong logins are held
  per client address: after a wrong login (or the third wrong Basic
  password in a row) that address is not heard for a second, then for
  twice as long after each further wrong one, up to a minute, so guessing
  slows to about one try a minute. A right login, or a minute without a
  wrong one after the hold, starts it over. The server remembers 8
  addresses; a ninth takes the place of the one whose last wrong login is
  the oldest. An address with no wrong login is never held, so one host
  cannot lock the admin out for everyone. Basic credentials, like the form
  itself, cross the LAN unencrypted.
- After the admin password was changed through the form, the browser asks
  for the new one on the next page.
- Cross-site requests: a page on another site can make a browser post a
  form here, and the browser carries the session cookie or cached Basic
  credentials with it (or needs none without a password). Current browsers
  send an `Origin` header with every post, and a post whose `Origin` does
  not name the host it was sent to is refused. Without `Origin` (an old
  browser, a proxy that strips it) a `Referer` whose host is the one in
  `Host` stands in for it; with neither header the post is refused (403),
  since it cannot be told from a forged one. This holds for every post that
  changes something: the settings pages, `/login`, `/restart`, `/hangup`, `/calling/dial`,
  `/dreamcast/vpn`, `/dreamcast/now`, the firmware posts and sending a recording. A script
  sends `Origin: http://<box>` itself.

### Keeping it on the LAN

Binding to the LAN address is not enough to keep the dial-in peer out:
Linux accepts a packet for any local address on any interface, so the peer
can reach `lan_address:port` through the PPP link. `httpd_listen` therefore
takes an interface name and sets `SO_BINDTODEVICE` where the platform has
it. A firewall rule on the PPP interface does the same job.

DNS rebinding (a page on another site whose name has been pointed at the
box's address) makes `Origin` and `Host` agree on that foreign name, so the
`Origin` check alone would let such a page read and post the settings. The
rule against it: while no admin password is set, `/settings` and `/config`
answer only when `Host` is a dotted address with an optional port, or when
there is no `Host` at all; anything else gets 403 and the hint to open the
page by address. With an admin password a name is accepted, since the
browser has no credentials for a rebound name. The status page and
`/status.json` stay readable either way; no secret is ever served.

## Tests

`make test` and `make test-arm` run:

- `test_config`: defaults, the full grammar, about 120 malformed files each
  checked for the right line number and message, limits (line length, file
  size, table size, name, secret and number length), write and reload round
  trips, redaction, the writer at every buffer size from 0 up, and
  `cfg_save` in a temporary directory (content, mode, stale temporary,
  invalid config, unwritable targets, nothing left behind).
- `test_status`: content of both views, a JSON syntax checker run over all
  output, hostile peer names and dialed digits (markup, quote breaking,
  every octet value, a missing NUL), out-of-range enums, the call ring with
  every telephone result, dates up to 2106, and both renderers at every
  buffer size from 0 up.
- `test_settings`: the page (every field, no secret and no password value
  in it, escaping, UTF-8 and non-UTF-8 names, out-of-range structs, every
  buffer size from 0 up), the decoder (every field, partial posts, the
  password rules, about 30 unacceptable values with their messages, about
  45 malformed bodies), a form-submitting stand-in for a browser that
  posts the rendered page back and must get the identical config, the
  largest possible post, and 5000 random bodies.
- `test_httpd`: the server driven through `socketpair()` ends with a clock
  that the test advances and that wraps during the run: the views,
  traversal and NUL paths, malformed request lines, other methods, every
  truncation and every split of a request, silent and slow senders,
  oversized heads, pipelined requests and garbage, table exhaustion,
  a reader that stalls (deterministic: the send buffer is filled before the
  server gets the socket), worst-case bodies, two instances, 3000 random
  and mutated requests; for the settings form: save and redirect, the
  callback's view of old and new config, refused values and bodies, a
  failing callback, the header checks, the size limit, a post split at
  every octet or cut short or stalled, four posts interleaved, same-site
  and cross-site `Origin`, right, wrong and malformed credentials, a
  password change through the form, and 4000 mutated posts; and a count of
  open descriptors at the end.

Not covered by the tests:

- `httpd_listen` and the `accept` branch of `httpd_poll`, because the test
  environment cannot listen on a socket. They are compiled for both targets
  but have not been run.
- A real browser. The form was checked by a stand-in that reads the
  rendered HTML and posts it as a browser would, and with a request head
  shaped like a current browser's; no actual browser, old or new, has
  loaded the page.
- That the comparison of credentials is constant-time: this is by
  construction (fixed-size buffers, no early exit), not by measurement.
- `fsync` durability in `cfg_save` across a real power cut, and a failing
  `write` (full disk).
