/* v90d/cfg - configuration file format and loader.
 *
 * FILE FORMAT
 *
 * Plain ASCII text, one item per line, at most CFG_LINE_MAX characters per
 * line and CFG_FILE_MAX bytes per file. Line ends are LF or CR LF.
 *
 *   # comment            a line whose first non-blank character is # or ;
 *   [section]            opens a section: network, ppp, modem, modem2, line,
 *                        line2, status, log, system, services, dialout,
 *                        radius, diag, fax
 *   key = value          sets a key of the open section
 *
 * Blanks around section names, keys and values are ignored. There are no
 * trailing comments: everything after the = belongs to the value. Every key
 * may appear once, except `user`, `service` and `profile`, bounded by
 * CFG_MAX_USERS, CFG_MAX_SERVICES and CFG_PROFILES respectively. Unknown sections, unknown keys, repeated keys and malformed values
 * are errors; nothing is silently ignored. A key that is absent keeps its
 * default (shown below).
 *
 *   [network]
 *   lan = dhcp                dhcp | static. With dhcp, address and netmask
 *                             are kept but not used.
 *   address = 192.168.1.2     LAN address of the box (static mode)
 *   netmask = 255.255.255.0   LAN netmask (static mode), contiguous, /1../30
 *   gateway = none            default route (static mode): an address in the
 *                             LAN's network, or `none`
 *   ppp_local = 10.64.64.1    our end of the PPP link
 *   ppp_peer = 10.64.64.2     address handed to the dial-in peer on port 1
 *   ppp_peer2 = 10.64.64.3    the same for port 2; a different address
 *   dns1 = 9.9.9.9            DNS servers offered in IPCP; `none` to omit
 *   dns2 = 1.1.1.1
 *   wins1 = none              WINS servers offered in IPCP; `none` (the
 *   wins2 = none              default) to omit
 *   nat = on                  on | off: masquerade the peer behind the LAN
 *
 *   [ppp]
 *   auth = none               none | login. login needs a user. (pap and chap
 *                             of older files mean login; pap also adds PAP
 *                             to logins, unless the file has that key.)
 *   logins = mschapv2, mschapv1, chap
 *                             the login methods, asked for in this order
 *                             until the client takes one; pap may be added
 *   mru = 1500                68..1500
 *   echo_interval = 30        seconds between LCP echo requests, 0 = off,
 *                             at most 3600; any frame from the caller
 *                             counts as an answer; none on a WebTV port
 *   mppe = request            request | off | required: encryption for a
 *                             client that asks for it, for nobody, or for
 *                             everybody (a client that does not encrypt is
 *                             disconnected). It needs mschapv2 or mschapv1.
 *   mppe_bits = 128, 56, 40   the key lengths allowed
 *   deflate = on              on | off: PPP compression with Deflate
 *   mppc = on                 on | off: PPP compression with MPPC
 *   give_dns = on             on | off: the client gets the DNS and WINS servers
 *   vj = on                   on | off: TCP/IP header compression
 *   field_compression = on    on | off: shorter protocol, address and
 *                             control fields
 *   mschap1_lm_ok = off       on | off: accept a Windows 95 Dial-Up login
 *                             (MS-CHAP v1 with the LM response only) on the
 *                             right password. Off by default; such a login
 *                             is weak and makes no MPPE keys, so it cannot
 *                             go with mppe = required
 *   (An older file's compression = off turns deflate and mppc off, unless
 *   the file has these keys; its encryption and encryption2 lines are read
 *   and set aside.)
 *   callback = off            on | off: users may be called back (srv/callback.h)
 *   callback_wait = 3         seconds from the end of the first call to the
 *                             callback, 3..255; the client may ask for longer
 *   callback_number = show    show | match: a number from the client or from
 *                             RADIUS is only shown and logged, or has to be
 *                             the one of the line called on ([calling])
 *   multilink = off           on | off: a user may join both lines into one
 *                             connection (RFC 1990)
 *   user = NAME SECRET [callback=HOW] [links=N]
 *                             one line per user. NAME is 1..63 octets,
 *                             SECRET 0..64 octets. HOW: optional, called back
 *                             when the client asks for it; required, always.
 *                             Without it: never. N: how many lines the user may join
 *                             with multilink, 1 (as without it) or 2
 *
 *   NAME and SECRET are either bare words (printable ASCII without blanks,
 *   double quote or backslash) or double-quoted strings. Inside quotes the
 *   escapes are \" \\ and \xHH (two hex digits, not 00), so any octet
 *   except NUL can be written. The bare word <redacted> is refused as a
 *   secret: it is what the redacted dump prints.
 *
 *   [modem]
 *   modulations = v90, v34, v32bis, v22bis, v22, v21
 *                             comma separated, no repeats; v32bis
 *                             covers V.32 as well
 *   max_downstream = 56000    bit/s, 300..56000
 *   max_upstream = 33600      bit/s, 300..48000; more than 33600 is only
 *                             reached with V.92 (v92 = on)
 *   tx_level = -12            transmit level in dBm0, -30..-6; V.90 and
 *                             V.92 downstream has v90_level instead
 *   v90_level = -12           the most power in dBm0, -16..-6, that a V.90
 *                             or V.92 caller may choose for what we send it
 *   v42 = on                  on | off
 *   v42bis = on               on | off; on needs v42 = on. Modem compression
 *                             as a whole: V.42bis, V.44, and with mnp = on
 *                             MNP class 5
 *   v92 = on                  on | off: offer V.92 PCM upstream to callers
 *                             whose modem asks for it. Has an effect only
 *                             with v90 in modulations.
 *   x2 = off                  on | off (default off): offer x2 (U.S.
 *                             Robotics' 56k of 1997) to a caller whose modem
 *                             does it. Answering only, needs v34 in
 *                             modulations. May be on for both ports; the
 *                             daemon still serves only one heavy call (x2 or
 *                             k56) at a time (x2 data mode takes most of the
 *                             CPU).
 *   k56 = off                 on | off (default off): offer K56flex (the
 *                             1996 56k, experimental) to a caller whose modem
 *                             does it. Answering only, needs v34 in
 *                             modulations. Shares the one heavy call at a
 *                             time with x2.
 *   bell103 = on              on | off (default on): answer a caller that
 *                             starts as a Bell 103 modem (300 bit/s, no V.8)
 *   bell212a = on             on | off (default on): answer a Bell 212A
 *                             caller (1200 bit/s, after the Bell answer tone);
 *                             only with v22 or v22bis in modulations
 *   v23 = off                 on | off (default off): V.23 (1200 bit/s one
 *                             way, 75 the other; Minitel, Prestel), we send
 *                             the 1200. A caller without V.8 gets it only
 *                             after the V.22 and V.21 waits (some 28 s)
 *                             unless both are off. Untested against real modems.
 *   mnp = off                 on | off (default off): MNP error control
 *                             (V.42 Annex A) for a caller that asks for it
 *                             with an LR; needs v42 = on
 *   hst = off                 on | off (default off): U.S. Robotics HST
 *                             (9600 and up one way, 450 or 300 back, MNP):
 *                             answering, and calling when the port calls
 *                             with v22 on. Needs v42 = on; turns MNP on for
 *                             the call.
 *   v8 = on                   on | off (default on): answer with V.8. Off: a
 *                             plain answer tone, so a caller starts as it
 *                             would without V.8 (a USR Courier then tries
 *                             HST); V.34, V.90, V.92, x2 and K56flex need
 *                             V.8 and do not connect. Needs a modulation
 *                             that answers without V.8.
 *   The further switches, each on | off (cfg/README.md says what each does;
 *   the default in brackets):
 *   vfc [off]                 V.FC (Rockwell's V.Fast Class, 14400..28800),
 *                             both roles. Experimental.
 *   terbo [off]               V.32terbo (16800, 19200) with V.32bis, both
 *                             roles; needs v32bis in modulations. Experimental.
 *   echo_search [on]          V.34's echo search
 *   v32_slip [off]            V.32bis's slip watch
 *   up_slip [off]             the upstream's slip watch (V.34, V.90, V.92)
 *   v90_slip [off]            V.90's downstream slip watch (calling only)
 *   retrain_clean [off]       retrain once a noisy training's line is clean
 *   v92_rate_up [off]         V.92's PCM upstream back up after a drop
 *   click_reneg [off]         V.90's downstream back from a click (calling only)
 *   quick_connect [on]        V.92 Quick Connect
 *   v34_3429 [on]             V.34 at 3429 baud (33600)
 *   x2_retrain [off]          x2: our retrain when the upstream is lost
 *   x2_alaw [off]             x2 on an A-law line. Experimental.
 *   x2_up31200 [off]          x2: the upstream up to 31200
 *   k56_v1 [off]              K56flex version 1 (the WebTV Plus). Experimental;
 *                             not with k56_v2_only = on.
 *   k56_v2_only [off]         K56flex: offer version 2 alone (as 0.7.1)
 *   k56_real [off]            K56flex's training as real servers send it.
 *                             Experimental.
 *   k56_alaw [off]            K56flex on an A-law line. Experimental.
 *   v23_half [off]            V.23 half duplex
 *   v23_caller_fwd [off]      V.23 with the caller sending the 1200
 *   hst_adapt [off]           HST: the forward ceiling and level from how
 *                             the far end takes our frames
 *   hst_full_level [off]      HST at tx_level, not 6 dB under it
 *   hst_fwd_full [off]        HST: our forward channel up to 14400, not 9600.
 *                             Experimental.
 *   vfc_webtv [on]            V.FC answering, the WebTV adaptations: our
 *                             answer timed to the caller's 800 Hz phase
 *                             reversal; a caller whose frames carry a
 *                             WebTV's mark gets our training 1 switch where
 *                             a WebTV's own is (7936, not 8191); any caller
 *                             that trains after us gets a wait for its late
 *                             training 1 and late E, a failed lock dropped
 *                             and listened for again. Off: a Courier's
 *                             start-up and the old answer timing for every
 *                             caller.
 *   v92_up_lc [off]           V.92 answering: the PCM upstream's design on
 *                             LC alone (42666 bit/s at most), as up to
 *                             libv90modem 0.8.11. Off: up to 2 LC where the
 *                             caller's Ja enables no rate LC carries.
 *   v23_early [off]           V.23 answering a caller without V.8: tried 8 s
 *                             into V.22bis's wait (13 s after our answer
 *                             tone began), not last at about 33 s; with
 *                             v21 offered a 3 s trial there, then V.21 as
 *                             before, 3 s later, and V.23 still last. Not
 *                             with v23_half or v23_caller_fwd, nor with
 *                             bell103 on and v21 off: V.23 stays last.
 *   wide_band [on]            the daemon's: the line chip's band filter for
 *                             what the box receives ends at 3800 Hz, not at 3400 Hz
 *                             (srv/wideband.h)
 *   startup_recording [on]    the daemon's, not the modem's: each call's
 *                             start-up as the modem heard and sent it, kept
 *                             in memory from our answer until error control
 *                             comes up (LAPM or MNP found by V.42's
 *                             detection, which is kept), or to the connect
 *                             only when the call goes on without error
 *                             control, or 40 s, whichever is first, and
 *                             sent on request after failure or repeated retrains for
 *                             diagnosis (srv/diagcap.h)
 *   rings = 1               rings before answer, 1..10
 *   law = ulaw                ulaw | alaw
 *
 *   [line]
 *   number = any              the number callers must dial: 1..20 characters
 *                             from 0-9 * #, or `any` (every number connects)
 *   tones = us                us | eu: the region, North America or Europe:
 *                             dial tone, ringback and busy tone, and the
 *                             defaults (`region`) of cadence and caller_id
 *   busy_chance = 0           0..100, percent of calls that get a busy signal
 *                             instead of an answer
 *   drop_mean = 0             0..10080, mean minutes of connect time before
 *                             the line drops at random, 0 = never
 *   session_limit = 0         0..10080 minutes, hard limit of one call,
 *                             0 = none
 *   idle_timeout = 0          0..10080 minutes without IP traffic before we
 *                             hang up, 0 = none
 *   standby_voltage = 48      30..48 V between the wires on hook
 *   cadence = region          region | us | eu: 2 s of ringing in 6 s, or 1 s
 *                             in 5 s
 *   ring_frequency = 20       20 | 25, Hz; not by the region
 *   caller_id = region        region | off | sdmf | mdmf | etsi | etsi_pulse |
 *                             etsi_tone | etsi_reversal | bt | ntt | dtmf |
 *                             dtmf_ring | dtmf_pulse | dtmf_tone |
 *                             dtmf_reversal_tone | denmark |
 *                             denmark_reversal | sweden | brazil: the signal
 *                             (tel/cid.h); region: mdmf or etsi
 *   dtmf_start = default      default | A | B | C | D | hash: the digit
 *                             before the number, in the formats that send
 *                             digits; default: the format's own
 *   dtmf_stop = default       the same for the digit that ends them
 *   send_date = on            on | off: the date and time, in the formats that
 *                             have a field for them
 *   send_called = off         on | off: the number called, in the ETSI and BT
 *                             formats
 *   send_type = off           on | off: calls of the server itself are marked as
 *                             data calls, in the ETSI formats and Brazil's.
 *                             These nine are written only when they are not
 *                             the default
 *   serial_port = 0           0..65535, a TCP port on the LAN where a computer
 *                             finds this phone port as a modem (telnet with
 *                             RFC 2217); while it is connected, calls to the
 *                             port's number are its to answer. 0 = off;
 *                             written only when it is on
 *   serial_allow = none       the IPs that may connect to it: up to 16 IPv4
 *                             addresses and subnets (192.168.2.0/24, /1 to
 *                             /32), commas or blanks between them, or none:
 *                             any of the box's own network, the subnet of its
 *                             LAN address. The host bits of a subnet are
 *                             dropped. Written only when there are some
 *   serial_numbers = none     the numbers, as the caller dials them, that the
 *                             serial port answers: up to 16 with commas
 *                             between them, each 3 to 15 digits or a pattern
 *                             as for a service. None: calls to the port's
 *                             number, while a computer is connected.
 *                             With some, those alone and always: they ring
 *                             until the caller gives up when no computer
 *                             answers, and every other number is the box's.
 *                             No effect while serial_port is 0. Written only
 *                             when there are some
 *
 *   [modem2] and [line2]
 *   The box has two telephone ports. [modem] and [line] are port 1;
 *   [modem2] and [line2] take the same keys with the same defaults for
 *   port 2. Everything else (network, ppp with its users, status, log) is
 *   shared by both ports, except ppp_peer2, which gives
 *   port 2 its own PPP peer address.
 *
 *   [status]
 *   listen = lan              lan | off: HTTP status server on the LAN side
 *   port = 80                 1..65535
 *   admin_password = ""       0..64 octets, one bare word or quoted string
 *                             as for a user secret. Empty (also written as
 *                             nothing after the =): the settings page is
 *                             open to anyone on the LAN. Otherwise it asks
 *                             for user `admin` and this password.
 *
 *   [log]
 *   level = info              error | warn | info | debug
 *
 *   [services]
 *   Local routes. The legacy TCP rows below remain valid.
 *   profile = SLOT MODULATION_MASK RINGS NAME
 *   lns = IPv4
 *   tunnel_secret = "optional"
 *   realm = example.net
 *   service = PATTERN - ppp|archive|webtv|l2tp|radius NAME
 *   Append @SLOT to a mode to use a profile (1..7). Default follows the line.
 *   A pattern starts with _ and accepts digits, X, Z, N, ranges and final dot.
 *   netstalgia = on           on | off: also answer the numbers of
 *                             Netstalgia's signed list of services, which
 *                             the box fetches once a day (srv/svc.h)
 *   service = NUMBER HOST:PORT MODE NAME
 *                             one line per number, up to CFG_MAX_SERVICES:
 *                             NUMBER is 3..15 digits as dialled (an 11-digit
 *                             one with a 1 in front also answers without
 *                             it, and the other way round); HOST is 1..63
 *                             of letters, digits, '.' and '-', not starting
 *                             with '-'; PORT 1..65535; MODE raw (the octets
 *                             both ways as they are) or telnet (the box
 *                             says "Calling NAME ..." and speaks telnet);
 *                             NAME is the rest of the line, 1..47 printable
 *                             ASCII characters. A number may not be one of
 *                             the box's own (1 800 227 3425, the 227 board
 *                             numbers) or a port's number, and is listed
 *                             once. The owner's numbers come before
 *                             Netstalgia's. The host may be on the LAN.
 *
 *   [dialout]
 *   The dial-out modem on the HT813's LINE (FXO) jack (srv/dialsvc.h): a
 *   computer on the network reaches it over TCP and finds a Hayes modem.
 *   Both ports are off until the owner turns them on. A box without an FXO
 *   keeps the section and ignores it.
 *   raw_port = 0              TCP port of the raw service (the octets as
 *                             they are), 1..65535; 0 = off
 *   rfc2217_port = 0          TCP port of telnet with the Com Port Control
 *                             Option (RFC 2217), 1..65535; 0 = off. Neither
 *                             may be the other's or the status port.
 *   The modem's own settings (modulations and the rest) are the host's, by
 *   AT commands.
 *
 *   [radius]
 *   The PPP logins checked by a RADIUS server (RFC 2865; srv/radius.h)
 *   before the user list: PAP, CHAP-MD5, MS-CHAP v1 and v2, MPPE keys from
 *   the server. The server is asked first; when it accepts, the caller is
 *   in. When it rejects, or does not answer within timeout x tries
 *   seconds, the users of [ppp] decide, so a user listed there can always
 *   log in. An accept with a Service-Type other than Framed is a reject
 *   (RFC 2865 5.6). One with MS-MPPE-Encryption-Policy 2 requires MPPE for
 *   that user (RFC 2548 2.4.4). A WebTV port's built-in login is never
 *   asked about.
 *   enabled = off             on | off. on needs a server and a secret; it
 *                             also lets auth = login stand with no user
 *   server = none             the server's IPv4 address, or none
 *   port = 1812               1..65535
 *   secret = ""               the shared secret, 0..64 octets written as a
 *                             user secret is; redacted in a dump as the admin
 *                             password is
 *   timeout = 3               seconds for an answer, 1..10
 *   tries = 2                 times a request is sent, 1..5
 *   require_message_authenticator = on
 *                             on | off: drop a reply that has no
 *                             Message-Authenticator (RFC 3579), the defence
 *                             against BlastRADIUS (CVE-2024-3596). Keep it on;
 *                             off only for an old server that cannot send one
 *   accounting = off          on | off: each client's call reported to the
 *                             RADIUS server (RFC 2866): when it starts, how
 *                             it goes on, how it ended. In force only with
 *                             enabled = on, with the same server and secret
 *   accounting_port = 1813    1..65535
 *   accounting_interval = 0   minutes between two reports of a call in
 *                             progress, 1..1440; 0 = as the RADIUS server says
 *                             for the user (Acct-Interim-Interval), none if
 *                             it says nothing
 *   An accept may limit the call: Session-Timeout, Idle-Timeout, Port-Limit
 *   (the user's calls at a time on this server). A Framed-IP-Address other
 *   than the port's ppp_peer is a reject.
 *
 *   [diag]
 *   Where the start-up recordings of a port with startup_recording = on go
 *   (srv/diagcap.h): sent manually or with consent after a failure when every line
 *   is on hook, as one multipart POST over https with the server's
 *   certificate checked (srv/diagsvc.h), tried a few times and then
 *   dropped. A firmware token is only used for Netstalgia.
 *   full_call = off           continuous audio on enabled lines, manual only
 *   automatic = off           on: report new failures to Netstalgia
 *   upload_url = ""           https://HOST[:PORT][/PATH], at most
 *                             CFG_DIAG_URL_MAX octets: HOST a name of
 *                             letters, digits, dots and hyphens, PATH
 *                             printable ASCII without blanks, quotes,
 *                             backslashes or #. https only: the token and
 *                             the recording never go in the clear. Empty:
 *                             use the built-in Netstalgia destination if provisioned
 *   token_header = X-Capture-Token
 *                             the request header the token goes in: 1..40
 *                             of the characters a header name may have
 *                             (RFC 9110 token), not one the request has of
 *                             its own (Host, Content-Type, ...)
 *   upload_token = ""         the box's own token for that server: 0..64
 *                             octets of printable ASCII without blanks,
 *                             quotes or backslashes; redacted in a dump as
 *                             the admin password is
 *
 *   [fax]
 *   Faxes received on a number of their own, on either port, and kept in
 *   memory until the box restarts (srv/faxstore.h). The section is written
 *   only when one of its keys is not the default.
 *   number = ""               3..15 digits as dialled; empty: no faxes. Not
 *                             a port's number nor the beginning of one, nor
 *                             a number of [services]. Needs an administrator
 *                             password of the owner's own
 *   id = "+1 800 555 0199"    what the sending machine shows as our number:
 *                             up to 20 digits, + and blanks; empty: number
 *   max_speed = 14400         2400 | 4800 | 9600 | 14400: the fastest rate
 *                             offered, bit/s
 *   post_url = ""             where each fax is sent as a TIFF file (srv/
 *                             faxpost.h); empty: nowhere. https://, http://
 *                             or ftp://HOST[:PORT][/PATH], up to 160
 *                             characters. Of ftp the PATH is the folder,
 *                             from where the login lands
 *   post_user = ""            the login there, without a colon; for ftp
 *                             empty is anonymous
 *   post_secret = ""          its password; with http and https and no
 *                             post_user a bearer token. Both up to 64
 *                             printable ASCII characters. Redacted in a dump
 *   post_delete = off         on: a fax is deleted once that server has
 *                             taken it
 *   keep_hours = 0            0..8760: hours after its call a fax is deleted,
 *                             fetched or not; 0 = never for its age
 *   max_pages = 100           1..100: the most pages of one fax. The page
 *                             after them is not confirmed and ends the call.
 *                             These three are written only when they are not
 *                             the default
 *
 *   [calling]
 *   Calls the box places to its own ports (srv/callsvc.h): it rings the
 *   modem or telephone there. The section is written only when one of its
 *   keys is not the default.
 *   enabled = off             on: ports can be rung, where the box's line
 *                             driver can do that
 *   port1_number = ""         2..15 digits: what the other port dials to
 *   port2_number = ""         reach this one; empty: it cannot. Also the
 *                             number shown as the caller's. Not the number
 *                             a port answers, nor the beginning of one
 *   rings = 6                 1..10: rings before nobody answered
 *   identity = shown          shown | private | unavailable
 *   number = ""               the number shown for calls of the box itself:
 *                             up to 20 digits
 *   name = ""                 the name shown: up to 50 printable ASCII
 *                             characters
 *
 *   [system]
 *   time_zone = ""            the zone of the times on the pages and in the
 *                             caller ID, as a POSIX TZ rule (zone.h): "CET-1CEST,M3.5.0,M10.5.0/3";
 *                             "" = UTC
 *   ntp = dhcp                dhcp | servers | off: where the time comes from:
 *                             the time servers that DHCP names, else the two
 *                             below; the two below alone; nowhere
 *   ntp_server1 = pool.ntp.org   a time server's name or IPv4 address, up to
 *   ntp_server2 = ""          63 characters; "" = none
 *   ntp_serve = off           on | off: give the time to computers on the
 *                             local network (srv/ntpsvc.h)
 *
 * Numbers are plain decimal without leading zeros. Addresses are dotted
 * quads without leading zeros.
 *
 * No allocation: cfg_t is a fixed-size struct owned by the caller. Loading
 * reads the file with blocking read() and is meant for start-up, before the
 * sample clock runs. Saving blocks too (write, fsync, rename). */
#ifndef V90D_CFG_CONFIG_H
#define V90D_CFG_CONFIG_H

#include <stddef.h>
#include <stdint.h>
#include "zone.h"

#define CFG_MAX_USERS   16
#define CFG_NAME_MAX    63     /* longest user name (same as PPP_NAME_MAX) */
#define CFG_SECRET_MAX  64     /* longest secret (same as PPP_SECRET_MAX) and
                                  longest admin password */
#define CFG_NUMBER_MAX  20     /* longest phone number */
#define CFG_MAX_SERVICES 16    /* [services] service lines */
#define CFG_SVC_NUMBER_MIN 3   /* a service's number: digits only */
#define CFG_SVC_NUMBER_MAX 15
#define CFG_SVC_HOST_MAX 63
enum { CFG_NTP_DHCP, CFG_NTP_SERVERS, CFG_NTP_OFF };    /* cfg_t.ntp */
#define CFG_NTP_SERVER "pool.ntp.org"                   /* cfg_t.ntp_server[0] preset */
#define CFG_SVC_NAME_MAX 47
#define CFG_RADIUS_PORT 1812   /* [radius] port's default */
#define CFG_RADIUS_ACCT_PORT 1813   /* and accounting_port's */
#define CFG_FAX_ID_MAX 20      /* [fax] id: T.30's field has 20 characters */
#define CFG_FAX_ID_DEF "+1 800 555 0199"  /* a number kept for fiction: nobody has it */
#define CFG_CALL_FROM_MAX 20   /* [calling] number: CID_NUMBER_MAX of tel/cid.h */
#define CFG_CALL_NAME_MAX 50   /* [calling] name: CID_NAME_MAX */
#define CFG_CALL_NUMBER_MIN 2  /* the shortest port1_number and port2_number */
/* what a line has of its own is the region's (CFG_TONES_*) unless it is set */
enum { CFG_CADENCE_REGION = 0, CFG_CADENCE_US, CFG_CADENCE_EU, CFG_CADENCES };
#define CFG_STANDBY_V_MIN 30    /* V between the wires on hook: the least the line chip is set to, */
#define CFG_STANDBY_V_MAX 48    /* and the most, its value after the start */
#define CFG_CID_FORMATS 18     /* CID_FORMATS */
#define CFG_CID_REGION  CFG_CID_FORMATS     /* CFG_CID_ETSI in Europe, CFG_CID_MDMF in North America */
#define CFG_CID_MDMF    2      /* CID_MDMF, CID_ETSI */
#define CFG_CID_ETSI    3
#define CFG_CID_DIGITS  6      /* [line] dtmf_start, dtmf_stop: the format's own, A, B, C, D, # */
#define CFG_FAX_PAGES_MAX 100  /* [fax] max_pages: FAX_CALL_PAGES of srv/faxstore.h */
#define CFG_DIAG_URL_MAX 160   /* [diag] upload_url's longest */
#define CFG_DIAG_HEADER_MAX 40 /* [diag] token_header's longest */
#define CFG_DIAG_HEADER_DEFAULT "X-Capture-Token"  /* [diag] token_header's default */
#define CFG_PATH_MAX    255    /* longest path cfg_save takes */
#define CFG_NETS_MAX    16     /* entries of a list of addresses */
#define CFG_NETS_TEXT   320    /* the longest text of one, with the NUL */
#define CFG_NETS_WHY    96     /* why one is refused, with the NUL */
#define CFG_NUMS_MAX    16     /* entries of a list of numbers and patterns */
#define CFG_NUMS_TEXT   320    /* the longest text of one, with the NUL */
#define CFG_NUMS_WHY    96     /* why one is refused, with the NUL */
#define CFG_LINE_MAX    640    /* longest line, without the line end */
#define CFG_FILE_MAX    18432  /* largest file cfg_load reads */
#define CFG_ERR_MAX     200    /* an error buffer of this size never truncates
                                  for file names up to 60 characters */
/* cfg_write output never exceeds these (including the NUL) */
#define CFG_TEXT_MAX          18432  /* with secrets */
#define CFG_TEXT_REDACTED_MAX 13312  /* secrets redacted */

/* return values */
#define CFG_OK        0
#define CFG_DEFAULTS  1     /* cfg_load: file does not exist, defaults used */
#define CFG_ERR      (-1)

/* modulation bits */
/* modulation bits, fastest first; the order of the list in the file */
#define CFG_MOD_V90     1u
#define CFG_MOD_V34     2u
#define CFG_MOD_V32BIS  4u     /* V.32bis and V.32 */
#define CFG_MOD_V22BIS  8u
#define CFG_MOD_V22    16u
#define CFG_MOD_V21    32u
#define CFG_MOD_ALL    63u
#define CFG_MOD_COUNT   6

/* The modem's further switches, each an on | off key of [modem] (and
 * [modem2]) in this order, one bit each of cfg_t.opts: bit CFG_OPT_x is
 * the key cfg_opt_key(CFG_OPT_x). Each is libv90modem's own modulation
 * or option of that name (v90modem.h), for the port's calls, except the
 * last two, wide_band and startup_recording, which are the daemon's own. */
enum {
    CFG_OPT_VFC,            /* vfc: V.FC, both roles (experimental) */
    CFG_OPT_TERBO,          /* terbo: V.32terbo with V.32bis, both roles (experimental) */
    CFG_OPT_ECHO_SEARCH,    /* echo_search: V.34's echo search (default on) */
    CFG_OPT_V32_SLIP,       /* v32_slip: V.32bis's slip watch */
    CFG_OPT_UP_SLIP,        /* up_slip: V.34's, V.90's and V.92's upstream slip watch */
    CFG_OPT_V90_SLIP,       /* v90_slip: V.90's and V.92's downstream slip watch (calling) */
    CFG_OPT_RETRAIN_CLEAN,  /* retrain_clean: a retrain trained in noise, again on a clean line */
    CFG_OPT_V92_RATE_UP,    /* v92_rate_up: V.92's PCM upstream raised again after a drop */
    CFG_OPT_CLICK_RENEG,    /* click_reneg: V.90's downstream back from a click (calling) */
    CFG_OPT_QC,             /* quick_connect: V.92 Quick Connect (default on) */
    CFG_OPT_V34_3429,       /* v34_3429: V.34 at 3429 symbols a second (default on) */
    CFG_OPT_X2_RETRAIN,     /* x2_retrain: our retrain when the x2 upstream is lost */
    CFG_OPT_X2_ALAW,        /* x2_alaw: x2 on an A-law line (experimental) */
    CFG_OPT_X2_UP31200,     /* x2_up31200: the x2 client's upstream up to 31200 */
    CFG_OPT_K56_V1,         /* k56_v1: K56flex version 1 clients (experimental) */
    CFG_OPT_K56_V2_ONLY,    /* k56_v2_only: K56flex version 2 alone, as 0.7.1 offered it */
    CFG_OPT_K56_REAL,       /* k56_real: K56flex's training as real servers send it (experimental) */
    CFG_OPT_K56_ALAW,       /* k56_alaw: K56flex on an A-law line (experimental) */
    CFG_OPT_V23_HALF,       /* v23_half: V.23 half duplex */
    CFG_OPT_V23_CALLER_FWD, /* v23_caller_fwd: V.23 with the caller sending the 1200 */
    CFG_OPT_HST_ADAPT,      /* hst_adapt: HST's forward ceiling and level from the line */
    CFG_OPT_HST_FULL_LEVEL, /* hst_full_level: HST at the transmit level, not 6 dB under */
    CFG_OPT_HST_FWD_FULL,   /* hst_fwd_full: HST's forward channel up to 14400 (experimental) */
    CFG_OPT_VFC_WEBTV,      /* vfc_webtv: V.FC answering, the WebTV adaptations, the late-caller
                               handling and the answer timed to the 800 Hz reversal (default on;
                               off = V90M_OPT_NO_VFC_WEBTV_T1) */
    CFG_OPT_V92_UP_LC,      /* v92_up_lc: V.92 answering, the PCM upstream design on LC alone, as
                               up to libv90modem 0.8.11 (V90M_OPT_V92_UP_LC) */
    CFG_OPT_V23_EARLY,      /* v23_early: answering a caller without V.8, V.23 tried 8 s into
                               V.22bis's wait, not last (V90M_OPT_V23_EARLY, libv90modem 0.8.14) */
    CFG_OPT_WIDE_BAND,      /* wide_band: not the library's: the line chip's receive filter ends at
                               3800 Hz, not at 3400 Hz (srv/wideband.h) */
    CFG_OPT_STARTUP_REC,    /* startup_recording: not the library's: each call's start-up recorded
                               in memory for diagnosis, until error control comes up (or to the
                               connect without it) or 40 s, and
                               sent on request after failure or repeated retrains (srv/diagcap.h); on */
    CFG_OPT_COUNT
};
#define CFG_OPT(i)         (1u << (i))
#define CFG_OPT_ALL        (CFG_OPT(CFG_OPT_COUNT) - 1u)
#define CFG_OPT_DEFAULTS   (CFG_OPT(CFG_OPT_ECHO_SEARCH) | CFG_OPT(CFG_OPT_QC) | CFG_OPT(CFG_OPT_V34_3429) \
                            | CFG_OPT(CFG_OPT_VFC_WEBTV) | CFG_OPT(CFG_OPT_WIDE_BAND) | CFG_OPT(CFG_OPT_STARTUP_REC))
/* is switch i of a cfg_t (or cfg_port_t) on */
#define CFG_ON(c, i)       ((int)(((c)->opts >> (i)) & 1u))
/* the key of switch i ("vfc", ...); NULL outside 0..CFG_OPT_COUNT-1 */
const char *cfg_opt_key(int i);

enum { CFG_AUTH_NONE = 0, CFG_AUTH_LOGIN = 1 };
/* [ppp] logins, bits: the login methods, in the order they are asked for */
enum { CFG_LOGIN_MSCHAPV2 = 1, CFG_LOGIN_MSCHAPV1 = 2, CFG_LOGIN_CHAP = 4, CFG_LOGIN_PAP = 8 };
#define CFG_LOGINS_DEFAULT (CFG_LOGIN_MSCHAPV2 | CFG_LOGIN_MSCHAPV1 | CFG_LOGIN_CHAP)
enum { CFG_MPPE_REQUEST = 0, CFG_MPPE_OFF, CFG_MPPE_REQUIRED };     /* [ppp] mppe */
enum { CFG_MPPE_128 = 1, CFG_MPPE_56 = 2, CFG_MPPE_40 = 4 };        /* [ppp] mppe_bits, bits */
#define CFG_CALLBACK_WAIT_MIN 3     /* seconds */
#define CFG_CALLBACK_WAIT_MAX 255
enum { CFG_LAW_ULAW = 0, CFG_LAW_ALAW = 1 };
enum { CFG_TONES_US = 0, CFG_TONES_EU = 1 };
/* service: what a caller on the port gets.
 *   internet   the Internet as it is
 *   archive    web, FTP and names go to the gateway on this box (arch/): the
 *              web as it was, from Protoweb
 *   dreamcast  for a Sega Dreamcast: the port's number and the PPP login as
 *              always, but no PPP compression and no V.92, the DNS servers
 *              of the game revival projects are handed out and the packets
 *              are mended on the way (srv/console.h). Not tried with a real
 *              console.
 *   saturn     two consoles that would telephone each other (the Sega
 *              Saturn's NetLink modem), joined over the network: what is
 *              dialled says who waits and who calls whom, the port's number
 *              and the PPP settings play no part, the call carries the
 *              octets of the game (srv/saturn.h). Not tried with a real
 *              console. */
enum { CFG_SERVICE_INTERNET = 0, CFG_SERVICE_ARCHIVE = 1, CFG_SERVICE_DREAMCAST = 2, CFG_SERVICE_SATURN = 3,
       CFG_SERVICE_WEBTV = 4,       /* a WebTV / MSN TV box: every call goes to its server (webtv_server; srv.h, srv_webtv) */
       CFG_SERVICE_COUNT = 5 };
enum { CFG_LISTEN_OFF = 0, CFG_LISTEN_LAN = 1 };
enum { CFG_LOG_ERROR = 0, CFG_LOG_WARN = 1, CFG_LOG_INFO = 2, CFG_LOG_DEBUG = 3 };

/* a number that connects straight to a service ([services], srv/svc.h) */
enum { CFG_SVC_RAW, CFG_SVC_TELNET, CFG_SVC_PPP, CFG_SVC_WEBTV, CFG_SVC_L2TP,
       CFG_SVC_ARCHIVE, CFG_SVC_RADIUS, CFG_SVC_COUNT };
#define CFG_PROFILES 7
/* an address (mask 255.255.255.255) or a subnet, host order; mask 0: the list ends before it */
typedef struct { uint32_t addr, mask; } cfg_net_t;

typedef struct {
    char name[21];
    int mods, rings;  /* overrides, zero inherits the line */
} cfg_profile_t;
extern const char *const cfg_modes[CFG_SVC_COUNT];
typedef struct {
    char     number[CFG_SVC_NUMBER_MAX + 1];
    char     host[CFG_SVC_HOST_MAX + 1];
    char     name[CFG_SVC_NAME_MAX + 1];
    uint16_t port;
    uint8_t  profile;
    uint8_t  mode;              /* CFG_SVC_* */
} cfg_service_t;

typedef struct {
    char name[CFG_NAME_MAX + 1];      /* NUL terminated, never empty */
    char secret[CFG_SECRET_MAX + 1];  /* NUL terminated, may be empty */
    uint8_t back;                     /* callback: CFG_BACK_* */
    uint8_t two_links;                /* 1 = may join both lines with multilink */
} cfg_user_t;
/* a user is not called back, is when the client asks for it, or has no login
 * without it */
enum { CFG_BACK_OFF = 0, CFG_BACK_OPTIONAL, CFG_BACK_REQUIRED, CFG_BACK_COUNT };
extern const char *const cfg_n_back[CFG_BACK_COUNT];
/* callback_number */
enum { CFG_BACKNUM_SHOW = 0, CFG_BACKNUM_MATCH };
extern const char *const cfg_n_backnum[2];

enum { CFG_DC_LIVE, CFG_DC_NET, CFG_DC_OTHER, CFG_DC_COUNT };
extern const char *const cfg_dc_servers[CFG_DC_COUNT];
#define CFG_DC_HOST "dcnet.flyca.st"
#define CFG_DC_PORT 7654
typedef struct {
    int server, port, prefixes;
    char host[CFG_SVC_HOST_MAX + 1];
} cfg_dc_t;

enum {
    CFG_EXACT_AUTO,
    CFG_EXACT_V90,
    CFG_EXACT_V92,
    CFG_EXACT_X2,
    CFG_EXACT_K56,
    CFG_EXACT_V34,
    CFG_EXACT_VFC,
    CFG_EXACT_TERBO,
    CFG_EXACT_V32BIS,
    CFG_EXACT_V32,
    CFG_EXACT_V22BIS,
    CFG_EXACT_V22,
    CFG_EXACT_BELL212A,
    CFG_EXACT_V23,
    CFG_EXACT_V21,
    CFG_EXACT_BELL103,
    CFG_EXACT_HST,
    CFG_EXACT_COUNT
};
extern const char *const cfg_exact_names[CFG_EXACT_COUNT];

/* v34_precoding, in the order of v90m_v34_precoding (v90modem.h) */
enum { CFG_V34PRE_ON, CFG_V34PRE_OFF, CFG_V34PRE_28800, CFG_V34PRE_COUNT };
extern const char *const cfg_v34pre_names[CFG_V34PRE_COUNT];

/* what port 2 has of its own: [modem2], [line2] and ppp_peer2 */
typedef struct {
    uint32_t   ppp_peer;
    int        exact_mode;      /* CFG_EXACT_* on incoming calls */
    int        v34_precoding;   /* CFG_V34PRE_*: V.34's precoding for a caller that asks for it */
    unsigned   modulations;
    int        max_down, max_up, tx_level, v90_level, v42, v42bis, v92, x2, k56, rings, law;
    int        bell103, bell212a, v23, mnp, hst, v8;
    unsigned   opts;
    char       line_number[CFG_NUMBER_MAX + 1];
    int        line_tones, busy_chance, drop_mean_min, session_limit_min, idle_timeout_min;
    int        service;
    cfg_dc_t   dc;
    int        dc_iwango;       /* 0/1, for the dreamcast service: the VPN that the IWANGO games' servers are behind (srv/main.c, OpenVPN) */
    int        sat_match;       /* 0/1, for the saturn service: pair players through the match server (srv/saturn.h); off = direct only */
    int        standby_voltage; /* V on hook, CFG_STANDBY_V_MIN..MAX */
    int        ring_cadence;    /* CFG_CADENCE_*; cfg_ring_eu tells which */
    int        ring_25hz;       /* 1 = the line rings at 25 Hz, 0 at 20 */
    int        cid_format;      /* CID_* (tel/cid.h) or CFG_CID_REGION; cfg_cid tells which */
    int        cid_start, cid_stop;             /* DTMF: 0 the format's own, else A, B, C, D, # */
    int        cid_date, cid_called, cid_type;  /* what else is sent: 0 or 1 */
    int        serial_port;     /* TCP port where a computer has this phone port as its modem (srv/sersvc.h), 0 = off */
    cfg_net_t  serial_allow[CFG_NETS_MAX];  /* the IPs that may connect there; none = the box's own network */
    char       serial_numbers[CFG_NUMS_MAX][CFG_SVC_NUMBER_MAX + 1];  /* the numbers it answers; none = the port's own */
    int        dc_now, dc_lan, dc_upnp;    /* 0/1, for the dreamcast service: report to Dreamcast Now; the console
                                            * as a host on the LAN; ask the router for the game ports (UPnP) */
} cfg_port_t;

#define CFG_PORTS 2

/* IPv4 addresses are in host byte order: 192.168.1.2 is 0xC0A80102. */
typedef struct {
    /* [network] */
    int        lan_dhcp;        /* 1 = DHCP client, 0 = static */
    uint32_t   lan_addr;
    uint32_t   lan_netmask;
    uint32_t   lan_gateway;     /* static mode; 0 = none */
    uint32_t   ppp_local;
    uint32_t   ppp_peer;
    uint32_t   dns[2];          /* 0 = none */
    uint32_t   wins[2];         /* the clients' WINS servers, 0 = none */
    int        nat;
    int        ipv6;            /* 1 = IPv6 on the LAN port (an address from router advertisements; #7) */
    int        dns_relay;       /* 1 = the callers' name server is the box (srv/dnsrelay.h), which asks
                                   dns[] (or the system's) and answers no IPv6 addresses; 0 = dns[] itself */
    /* [ppp] */
    int        auth;            /* CFG_AUTH_* */
    int        mru;
    int        echo_interval;   /* seconds, 0 = off */
    int        logins;          /* CFG_LOGIN_* bits: the methods asked for with a login */
    int        mppe;            /* CFG_MPPE_*: encryption when the client asks, never, or always */
    int        mppe_bits;       /* CFG_MPPE_* bits: the key lengths allowed */
    int        deflate, mppc;   /* 1 = PPP compression by that method is offered */
    int        give_dns;        /* 1 = the client gets the DNS and WINS servers */
    int        vj;              /* 1 = Van Jacobson's TCP/IP header compression is offered */
    int        field_compression;   /* 1 = shorter protocol, address and control fields are offered */
    int        callback;        /* 1 = [ppp] callback */
    int        callback_wait;   /* seconds from the end of the first call, at least */
    int        callback_number; /* CFG_BACKNUM_* */
    int        multilink;       /* 1 = [ppp] multilink */
    int        mschap1_lm_ok;   /* 1 = accept an MS-CHAP v1 LM-only response (Windows 95
                                   Dial-Up Networking); off by default, no MPPE keys from it */
    int        old_encryption;  /* read only: an older file had encryption or encryption2 = on
                                   (required); never written: [ppp] mppe has its place */
    int        n_users;
    cfg_user_t users[CFG_MAX_USERS];
    /* [modem] */
    int        exact_mode;      /* CFG_EXACT_* on incoming calls */
    int        v34_precoding;   /* CFG_V34PRE_*: V.34's precoding for a caller that asks for it */
    unsigned   modulations;     /* CFG_MOD_* bits */
    int        max_down;        /* bit/s */
    int        max_up;          /* bit/s */
    int        tx_level;        /* dBm0 */
    int        v90_level;       /* dBm0: the V.90 / V.92 downstream's highest power */
    int        v42;
    int        v42bis;
    int        v92;             /* 1 = offer V.92 PCM upstream to V.92 callers (needs v90 in modulations to matter) */
    int        x2;              /* 1 = offer x2 (U.S. Robotics' 56k of 1997) to callers whose modem does it (answering only, needs v34 in modulations; may be on for both ports, but the daemon serves one heavy call at a time) */
    int        k56;             /* 1 = offer K56flex (the 1996 56k, experimental) to callers whose modem does it (answering only, needs v34 in modulations; shares the one heavy call at a time with x2) */
    int        bell103;         /* 1 = answer Bell 103 callers (default 1) */
    int        bell212a;        /* 1 = answer Bell 212A callers (default 1; only with V.22 / V.22bis on) */
    int        v23;             /* 1 = offer V.23 (default 0; untested against real modems) */
    int        mnp;             /* 1 = MNP error control for a caller's LR (default 0; needs v42) */
    int        hst;             /* 1 = HST (default 0; needs v42; MNP on for the call): answering, and calling when the port calls with V.22 on */
    int        v8;              /* 1 = answer with V.8 (default 1); 0 = plain ANS: no V.34, V.90, V.92, x2 or K56flex (needs a no-V.8 modulation) */
    unsigned   opts;            /* the further switches: CFG_OPT(CFG_OPT_*) bits (default CFG_OPT_DEFAULTS) */
    int        rings;
    int        law;             /* CFG_LAW_* */
    /* [line] */
    char       line_number[CFG_NUMBER_MAX + 1];  /* "" = any number connects */
    int        line_tones;      /* CFG_TONES_* */
    int        busy_chance;     /* percent, 0..100 */
    int        drop_mean_min;   /* minutes, 0 = never */
    int        session_limit_min;   /* minutes, 0 = none */
    int        idle_timeout_min;    /* minutes, 0 = none */
    int        service;         /* CFG_SERVICE_* */
    cfg_dc_t   dc;
    int        dc_iwango;       /* 0/1, for the dreamcast service: the VPN that the IWANGO games' servers are behind (srv/main.c, OpenVPN) */
    int        sat_match;       /* 0/1, for the saturn service: pair players through the match server (srv/saturn.h); off = direct only */
    int        standby_voltage; /* V on hook, CFG_STANDBY_V_MIN..MAX */
    int        ring_cadence;    /* CFG_CADENCE_*; cfg_ring_eu tells which */
    int        ring_25hz;       /* 1 = the line rings at 25 Hz, 0 at 20 */
    int        cid_format;      /* CID_* (tel/cid.h) or CFG_CID_REGION; cfg_cid tells which */
    int        cid_start, cid_stop;             /* DTMF: 0 the format's own, else A, B, C, D, # */
    int        cid_date, cid_called, cid_type;  /* what else is sent: 0 or 1 */
    int        serial_port;     /* TCP port where a computer has this phone port as its modem (srv/sersvc.h), 0 = off */
    cfg_net_t  serial_allow[CFG_NETS_MAX];  /* the IPs that may connect there; none = the box's own network */
    char       serial_numbers[CFG_NUMS_MAX][CFG_SVC_NUMBER_MAX + 1];  /* the numbers it answers; none = the port's own */
    int        dc_now, dc_lan, dc_upnp;    /* 0/1, for the dreamcast service: report to Dreamcast Now; the console
                                            * as a host on the LAN; ask the router for the game ports (UPnP) */
    /* [status] */
    int        status_listen;   /* CFG_LISTEN_* */
    int        status_port;
    char       admin_password[CFG_SECRET_MAX + 1];  /* "" = settings open */
    /* [log] */
    int        log_level;       /* CFG_LOG_* */
    /* [services] */
    int        svc_netstalgia;  /* 1 = answer the numbers of Netstalgia's list too */
    int        svc_menu;        /* 1 = the terminal menu on the Internet service (term/tmenu.h): a
                                   terminal program gets it, Dial-Up Networking still goes straight to PPP */
    int        webtv_server;    /* CFG_WTV_*: where a WebTV box's service goes (srv/webtv.h) */
    uint32_t   webtv_addr;      /* CFG_WTV_OTHER: the owner's server, host order */
    cfg_profile_t profiles[CFG_PROFILES];
    uint32_t lns;
    char realm[CFG_NAME_MAX + 1];
    char tunnel_secret[CFG_SECRET_MAX + 1];
    int        n_services;
    cfg_service_t services[CFG_MAX_SERVICES];
    /* [dialout] */
    int        do_raw_port;     /* 0 = off */
    int        do_rfc2217_port; /* 0 = off */
    /* [system] */
    int        update_check;    /* 1 = check GitHub daily for a newer release and offer it on the Firmware page; off = never phone home */
    char       time_zone[ZONE_MAX + 1];     /* a rule (zone.h), "" = UTC */
    int        ntp;             /* CFG_NTP_DHCP, CFG_NTP_SERVERS, CFG_NTP_OFF */
    char       ntp_server[2][CFG_SVC_HOST_MAX + 1];     /* "" = none */
    int        ntp_serve;       /* 1 = the time is given to the local network */
    /* [radius] */
    int        radius_on;       /* 1 = each PPP login goes to the RADIUS server first (srv/radius.h) */
    uint32_t   radius_addr;     /* the server, host order; 0 = none */
    int        radius_port;
    char       radius_secret[CFG_SECRET_MAX + 1];   /* the shared secret, "" = none */
    int        radius_timeout;  /* seconds to wait for an answer, 1..10 */
    int        radius_tries;    /* times a request is sent, 1..5 */
    int        radius_require_ma;   /* 1 = a reply without a Message-Authenticator is dropped (BlastRADIUS) */
    int        radius_acct;     /* accounting (RFC 2866) */
    int        radius_acct_port;
    int        radius_acct_every;   /* minutes between interim records, 0 = as the RADIUS server says */
    /* [diag] */
    int        diag_full;       /* retain session audio in RAM, manual only */
    int        diag_auto;       /* explicit consent for future failures at Netstalgia */
    char       diag_url[CFG_DIAG_URL_MAX + 1];     /* manual destination, "" = Netstalgia */
    char       diag_header[CFG_DIAG_HEADER_MAX + 1];    /* the header the token goes in */
    char       diag_token[CFG_SECRET_MAX + 1];     /* the box's token for it, "" = none (nothing sent) */
    /* [fax] */
    char       fax_number[CFG_SVC_NUMBER_MAX + 1];  /* "" = no faxes */
    char       fax_id[CFG_FAX_ID_MAX + 1];          /* "" = fax_number */
    int        fax_max;         /* the fastest rate offered, bit/s: one of cfg_fax_speeds */
    char       fax_post_url[CFG_DIAG_URL_MAX + 1];  /* where faxes are sent; "" = nowhere */
    char       fax_post_user[CFG_SECRET_MAX + 1];
    char       fax_post_secret[CFG_SECRET_MAX + 1];
    int        fax_post_delete; /* 1 = a fax goes once it was sent */
    int        fax_keep;        /* hours a fax is kept, 0 = no limit */
    int        fax_pages;       /* the most pages of one fax */
    /* [calling] */
    int        call_on;
    char       call_number[2][CFG_SVC_NUMBER_MAX + 1];  /* what reaches port 1, 2; "" = nothing */
    int        call_rings;
    int        call_identity;   /* CID_SHOWN, CID_PRIVATE, CID_UNAVAILABLE */
    char       call_from[CFG_CALL_FROM_MAX + 1];
    char       call_name[CFG_CALL_NAME_MAX + 1];
    /* port 2; the [modem] and [line] fields above and ppp_peer are port 1 */
    cfg_port_t port2;
} cfg_t;

/* what [fax] max_speed can be */
#define CFG_FAX_SPEEDS 4
extern const int cfg_fax_speeds[CFG_FAX_SPEEDS];

/* Live can still be dialled with *68 when the default is remote. */
static inline int cfg_dc_live(const cfg_t *c)
{
    return c->service == CFG_SERVICE_DREAMCAST && (c->dc.server == CFG_DC_LIVE || c->dc.prefixes);
}

int cfg_route_parse(const char *v, size_t n, cfg_service_t *e, const char **why);
const cfg_service_t *cfg_route(const cfg_t *c, const char *number, int *progress);

/* Fill *c with the defaults. Zeroes the whole struct first, so two configs
 * with equal settings compare equal with memcmp. */
void cfg_default(cfg_t *c);

/* Check ranges and cross-field rules of a config however it was built.
 * 0 if valid; CFG_ERR and a message in err otherwise. */
int cfg_validate(const cfg_t *c, char *err, size_t errsz);

/* Parse len bytes of config text. `name` is only used in messages. Starts
 * from the defaults. Returns CFG_OK, or CFG_ERR with err holding
 * "name:line: what is wrong" (or "name: what is wrong" for a rule broken by
 * defaults alone). On error *c holds the defaults, never a half-read file.
 * err may be NULL if errsz is 0. */
int cfg_parse(cfg_t *c, const char *name, const char *text, size_t len,
              char *err, size_t errsz);

/* Read and parse a file. A file that does not exist is not an error:
 * *c gets the defaults and CFG_DEFAULTS is returned. Any other failure
 * (unreadable, too large, invalid) returns CFG_ERR with a message. */
int cfg_load(cfg_t *c, const char *path, char *err, size_t errsz);

/* Write the effective config in canonical form: every key, fixed order,
 * loadable by cfg_parse when with_secrets is nonzero. With with_secrets 0
 * each user secret and a non-empty admin password are printed as
 * <redacted> (and the text is deliberately not loadable). Never writes more
 * than cap bytes, always NUL terminates when cap > 0. Returns the length
 * without the NUL, or -1 if cap is too small. */
int cfg_write(const cfg_t *c, int with_secrets, char *buf, size_t cap);

/* Store the config in a file so that a crash or power cut leaves either
 * the old file or the new one: the canonical text with secrets goes to
 * "<path>.tmp" (mode 0600), is synced, and is renamed over path. A config
 * that does not pass cfg_validate is not written. path is at most
 * CFG_PATH_MAX characters. Returns CFG_OK, or CFG_ERR with "path: what is
 * wrong" in err; the temporary is removed on failure and path is left as
 * it was. Blocks on the file system: not for the sample loop. */
int cfg_save(const cfg_t *c, const char *path, char *err, size_t errsz);

/* The configuration as one port's server wants it: *out is *c with, for
 * port 1 (the second port; port 0 is the first), the [modem2], [line2],
 * ppp_peer2 values in the fields of [modem], [line] and ppp_peer. */
void cfg_for_port(const cfg_t *c, int port, cfg_t *out);

/* What a line rings with, of its [line] fields (cfg_for_port): 1 the
 * European rhythm, 0 the North American one; and the caller ID format, CID_*
 * (tel/cid.h). The region (line_tones) decides where nothing is set. */
int  cfg_ring_eu(const cfg_t *c);
int  cfg_cid(const cfg_t *c);

/* One service, as the value of a service line ("NUMBER HOST:PORT MODE
 * NAME", blanks between the words, the name the rest), into *e. 0, or -1
 * and why in *why (a short phrase). Checks the form only, not the
 * numbers the box keeps for itself (cfg_svc_number_taken). */
int cfg_svc_parse(const char *v, size_t n, cfg_service_t *e, const char **why);
/* Does dialled call the service number listed? The same digits, or one of
 * them 11 digits with a 1 in front and the other the 10 behind it. */
int cfg_svc_number_match(const char *listed, const char *dialed);
/* Dialling so far: 2 = dialed calls listed (cfg_svc_number_match), 1 =
 * dialed begins a number that would, 0 = neither. */
int cfg_svc_number_begins(const char *listed, const char *dialed);
/* The digits dialled against a pattern: 0 = they do not match, 1 = they begin
 * a number that does, 2 = they match, 3 = they match and more may follow. */
int cfg_pattern_begins(const char *pattern, const char *dialed);
/* 1 if number is one the box answers by itself: 1 800 227 3425 and the
 * board numbers 227 + seven digits (srv/bbs.h), with or without a 1 */
int cfg_svc_number_taken(const char *number);

/* One dotted IPv4 address, nothing around it, into host byte order.
 * Returns 0, or -1 if v is not one. */
int cfg_parse_ip(const char *v, uint32_t *out);
/* a list of addresses and subnets as serial_allow has it; "" and "none"
 * are an empty one. 0, or -1 with the reason, which names the entry, in why
 * and *out as it was */
int cfg_parse_nets(const char *v, cfg_net_t out[CFG_NETS_MAX], char why[CFG_NETS_WHY]);
/* 1: the address (host order) is in the list */
int cfg_nets_have(const cfg_net_t nets[CFG_NETS_MAX], uint32_t a);
/* a list of numbers and patterns as serial_numbers has it, the same way */
int cfg_parse_numbers(const char *v, char out[CFG_NUMS_MAX][CFG_SVC_NUMBER_MAX + 1], char why[CFG_NUMS_WHY]);
/* 1: the port's serial port is on and answers the numbers of its list alone */
int cfg_serial_listed(const cfg_t *c);
/* how many numbers that list has, 0 while the serial port is off */
int cfg_serial_count(const cfg_t *c);
/* The entry of a list of n numbers and patterns that has the number dialled,
 * or -1: a number before a pattern, of the patterns the most specific one.
 * *progress as for cfg_serial_number. */
int cfg_number_in(const char (*list)[CFG_SVC_NUMBER_MAX + 1], int n, const char *dialed, int *progress);
/* Whether the serial port's list has the number dialled: CFG_SERNUM_NONE
 * (also while cfg_serial_listed is 0), _PATTERN for one that only a pattern
 * takes, _EXACT for one that is listed itself. *progress (may be NULL) is as
 * cfg_route gives it. */
enum { CFG_SERNUM_NONE = 0, CFG_SERNUM_PATTERN, CFG_SERNUM_EXACT };
int cfg_serial_number(const cfg_t *c, const char *dialed, int *progress);
/* [services] webtv_server: WebTV Redialed (followed by its name, srv/webtv.h),
 * HackTV's public minisrv, ZefieTV, or an IPv4 address of the owner's */
enum { CFG_WTV_REDIALED = 0, CFG_WTV_HACKTV = 1, CFG_WTV_ZEFIE = 2, CFG_WTV_OTHER = 3, CFG_WTV_COUNT = 4 };
#define CFG_WTV_REDIALED_ADDR 0x1F616496u  /* 31.97.100.150: WebTV Redialed until its name is looked up */
#define CFG_WTV_HACKTV_ADDR   0x47F479EAu  /* 71.244.121.234: HackTV Public Minisrv */
#define CFG_WTV_ZEFIE_ADDR    0xD87EE8ABu  /* 216.126.232.171: ZefieTV */
/* the server's fixed address, host order; 0 for WebTV Redialed (looked up) */
uint32_t cfg_webtv_fixed(const cfg_t *c);
/* 1 when the address can be a WebTV server: not 0/8, loopback, multicast
 * or above, nor one of the boxes' own old addresses (10.0.0.1, 10.0.0.2,
 * 10.0.128.1, 10.0.1.129: sent there, they would come back); an address on
 * the home network is fine */
int cfg_webtv_usable(uint32_t a);
/* the server's name, for the log and the pages ("Other" for an address) */
const char *cfg_webtv_name(int server);
/* [diag] upload_url's parts: the host into host[hcap], the port (443 when
 * the URL names none) and the path from its first '/' ("/" when it has
 * none). 0, or -1 when u is not a URL upload_url takes (an empty one
 * included). */
int cfg_diag_url_parts(const char *u, char *host, size_t hcap, unsigned *port, const char **path);
/* the same for [fax] post_url: which of them u is, or -1 */
enum { CFG_URL_HTTPS, CFG_URL_HTTP, CFG_URL_FTP };
int cfg_url_parts(const char *u, char *host, size_t hcap, unsigned *port, const char **path);
/* 1 if h is a [diag] token_header value */
int cfg_diag_header_ok(const char *h);

#endif
