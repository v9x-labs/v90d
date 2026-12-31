# v90d: a dial-up server in a Grandstream HT80x

v90d is replacement firmware for Grandstream analogue telephone adapters
(the HT801, HT802 and HT813) and runs on the Obihai OBi200. It turns the box into a small dial-up internet provider: plug an
old computer's modem into one of the two phone ports, dial the number, and
the modem connects (up to V.90 / V.92 speeds) and gets a PPP session that is
routed out of the box's Ethernet port. No phone line, no SIP, no PC in
between.

It also gives bulletin boards their telephone numbers back: dial
**227 835 3422** from a terminal program and the box joins the call to
Telehack on the internet, the way boards were called before there was a
web. More than a thousand boards have a number, and **1 800 BBS DIAL** is
the operator.

It installs from the stock firmware's own upgrade page with one file, and
the stock firmware stays in the box, one click away.

## What it does

- Answers a modem on either phone port: V.92, V.90, V.34, V.32bis, V.22bis,
  V.22, V.21, Bell 212A and Bell 103, with V.42 error correction and V.42bis / V.44
  compression, or MNP with class 5 compression (`mnp`, off by default).
- Can also offer the two pre-V.90 56k schemes to a modem that speaks one:
  x2 (U.S. Robotics, 1997) and K56flex (1996, experimental). Both are
  answering only, off by default, and share one call at a time; see "Modems".
- PPP server with users and passwords, MPPC compression and optional
  Van Jacobson TCP/IP header compression (RFC 1144: Windows' "Use IP
  header compression", classic Mac OS, BinModem), which makes typing in a
  remote session much quicker at modem speeds;
  MPPE encryption for a client that asks for it, or required of all (MS-CHAPv2
  is offered first; 128-bit keys, or 40/56-bit for Windows 9x/ME without
  the 128-bit upgrade), compressed first when the caller asks for both, NAT to the
  network on the Ethernet port, DNS handed to the
  caller. Logins can go to a RADIUS server first, with the box's own user
  list behind it (below).
- Telephony the way an exchange does it: dial tone, tone or pulse dialling,
  ringing tone, busy, a number per port (North American or European tones).
- A service per port:
  - **Internet**: the plain connection.
  - **Archive**: web names are steered to Protoweb, so period browsers get
    period sites.
  - **Dreamcast**. Choose Dreamcast Live (default), DC-Net or a custom
    raw PPP server per line under **Consoles → Dreamcast**. Optional dialing
    prefixes select DC-Net (`*69`) or Dreamcast Live (`*68`) for one call.
    See the [setup and login instructions](cfg/README.md) before using remote PPP.
    Dreamcast Live disables PPP compression and supplies
    the DNS servers of the Dreamcast Live community, the packet fixes, the
    games' dead server addresses turned to today's, the games' ports let
    in. Optional switches (per port, off unless you turn them on): the
    console as a host of its own on the network (DHCP), port mapping on the
    router by UPnP, reporting to "Dreamcast Now" (with an Edit profile
    button that sets the box's name and Gravatar picture there from the
    web UI; only a hash of the email leaves the box), and a VPN for the IWANGO
    games (below).
  - **Saturn**: two consoles that telephone each other (NetLink), each
    dialling into its own box, joined over the network. Dial `0` to wait,
    `#a*b*c*d#` to call the player at that address. An optional matchmaking
    mode (off by default) pairs players who dial the same game through a
    match server and works through home routers. Speaks the DreamPi
    tunnel's protocol, so the other side can be a DreamPi.
  - **WebTV**: a WebTV or MSN TV box reaches WebTV Redialed, whatever
    number it dials (below).

  The two console services are written from the DreamPi project's
  published behaviour and tested against simulations; neither has been
  tried with a real console yet. The IWANGO games (Sega Tetris, Aero
  Dancing, Golf Shiyouyo 2, Daytona USA) reach their servers through an
  OpenVPN tunnel: turn the switch on and paste your own `.ovpn` profile on
  the Consoles page. v90d ships no profile or keys of its own; bring one
  from whoever runs that network. Not done: DreamPi's closed helper programs.
- A telephone number for every bulletin board and **1 800 BBS DIAL**
  (1 800 227 3425), on every port, whatever its service: see below.
- Numbers that connect straight to a service, raw or over telnet: your own
  and Netstalgia's (a game server, a text service): see below.
- A web interface, **V.9x-OS**, for all of it, laid out as a router's set-up
  pages: six tabs (Status, Phone Lines, Modem, Users, Services,
  Administration), and down the left the box's lamps, its lines at a glance
  and the pages of the tab. It has a Consoles page (the Dreamcast switches
  and the Saturn matchmaking switch) when a port uses one of those services,
  follows the box (both phone ports on an HT802, a single port on a one-port
  box), comes light or dark (the browser's choice, or the switch in its
  header), and fits a phone as well as a wide screen. See below.
- A **Hang up** button for each line on Status > Lines while it has a call,
  in any phase (ringing, training, the terminal menu, PPP, a board, a raw
  or telnet service, a game, L2TP). After a Yes in the small "Are you sure
  you want to hang up?" dialog it ends that line's call from our side, the
  modem's orderly way, and leaves the other line alone; the caller hears
  busy tone until they hang up, and the call log says "hung up from the web
  page".
- A **System Log** page under Status, and the same as a plain-text file at
  **`/log`** (behind the same login, Download log on the page): the
  box's recent log and the kernel's, to read or save and attach to a bug
  report, so a board that misbehaves need not be opened for a serial console.
  Nothing leaves the box on its own; the owner chooses to share the file.
  With the log level at debug, each call's PPP exchange is in it too: every
  LCP, login, IPCP and CCP packet each way, with the time (logins show
  their header only, never a password). A Windows caller that hangs up
  with error 742 shows in the log as "the caller asked for encryption ...
  and none was agreed" (it could not log in with MS-CHAPv2).
- A negotiation log for each call the modem ran for, linked from the Calls
  page: what we offered, whether the caller used V.8 and what its menu
  offered, how far the start-up got, each fallback tried for a modem without
  V.8, the modulation chosen and why it ended. For finding out why a modem
  does not connect. It opens on the page, to read or copy. Also as JSON; see
  [cfg/README.md](cfg/README.md).
- An optional update check (off by default, under System on the Settings
  page): once a day the box asks GitHub whether a newer release exists and,
  if so, offers it on the Firmware page with one-click install. It contacts
  no one until you turn it on, and installs nothing without a click. See
  [FLASHING.md](FLASHING.md).

## The web interface

Open the box's address in a browser. These are the real pages of an HT802
on the bench, during a V.92 call that logged in through RADIUS.

![The Status page during a call: Line 2 connected at 54666 / 40000 bit/s, the lamps, the recent calls](docs/img/webui-status.png)

| | |
|---|---|
| ![The same page in the dark look](docs/img/webui-status-dark.png) | ![On a phone: the tabs scroll, the lines at a glance on one strip](docs/img/webui-phone.png) |
| ![The login](docs/img/webui-login.png) | ![Users > RADIUS](docs/img/webui-radius.png) |

Every page carries the light and dark switch in its header (Auto follows the
browser). No page needs a script; none fetches anything from elsewhere.

## 1 800 BBS DIAL

Bulletin boards are still running, hundreds of them, reached over telnet
today instead of a telephone line. The box puts the telephone line back,
and gives every board a number:

- **227 and seven digits** is a board. 227 is BBS on the keys of a
  telephone, the seven digits are the board's name on the same keys, with
  zeros behind a short name: `telehack` is **227 835 3422**, `agency` is
  227 243 6290. Dial it and you are on the board.
- **1 800 227 3425** (1 800 BBS DIAL) is the operator. After "ANSI
  colour? Y/n" you get the BBS directory, the same list as the terminal
  menu's (below), with a `BBS:` line to type at. Type a board's name
  (`telehack`, `20forbeers`, ...) or its number and press Enter, and you
  are put through. In colour the list narrows to what you type as you type
  it; without colour it follows when you press Enter, which also opens a
  board's page when what you typed is only part of a name. The arrow keys
  (or Ctrl-E, Ctrl-X, `<` and `>`) move through the list, Esc clears the
  line, and Esc on an empty line hangs up.

Either with or without a 1 in front, on any phone port of the box, whatever
its service, from anything that can dial: HyperTerminal, Telix, Procomm, a
Commodore or Amiga terminal. The modem connects, with error correction if
the modem has it, and without PPP: the computer needs no TCP/IP at all. The
telnet negotiation stays inside the box; the terminal sees the board, ANSI
and all. When the board logs you off, a board's own number drops the line,
as it always was; through 1 800 BBS DIAL you are back in the directory.

The **BBS** page of the web interface (under **Services**) lists the boards with their numbers,
a hundred to a page, with a search by name or number.
The boards are those of the [Telnet BBS Guide](https://www.telnetbbsguide.com),
more than a thousand of them: a box that uses the numbers fetches the list
once a day and stays current without a firmware release. It comes from
[Netstalgia](https://netstalgia.online), which serves the guide's list
ready for v90d and signs it: a box takes only a list Netstalgia signed.
They go by the login names 2600.network uses for the same boards
(`20forbeers` for "20 For Beers BBS"). Where two names begin alike, the
second board takes the next free number, so look a number up on the page or
with `?` before you put it in a phone book. The list as it was at the release
([lists/bbs.txt](lists/bbs.txt)) is in the image and serves until the
first fetch or when the box has no way out. Only boards of the list can be called. The port's own
number is still the dial-up connection (a ten-digit one also with a 1 in
front, the way Windows dials it).

The idea is that of [2600.network](https://2600.network), which does this
for callers on the real telephone network; here it is one box and your own
telephone line to it.

## 1 776 869 3200: PROTOWEB

**776 869 3200** (PROTOWEB on the keypad, with or without the 1) is the old
web on any port whose service is the plain internet: the port's own dial-up
connection with its login, but every web, FTP and name lookup of that call
goes to the archive gateway (Protoweb's web as it was), as on a port set to
Archive. The port's own number stays the internet as it is. Netstalgia
answers the same number the same way.

## WebTV

Set a port's service to **WebTV** (Line page, or `service = webtv`) and plug
a **WebTV or MSN TV box** into it. Every call on that port is the box's,
whatever number it dials; its own numbers, **800 932 8800**
(1-800-WEBTV-00), **800 613 8199** and **484 820 1337** (with or without
the 1), answer at once, any other after a 3 second pause. On the two 800
numbers the call is offered V.34 at most (800 613 8199 is the toll-free
number a box with no TellyScript dials, and such a box hangs up above
33.6K); 484 820 1337, the 56K number, gets the port's own modulations. On V.34 the box is sent
no faster than its own line probe projected (its modem sometimes asks for
more and then fails error control); the log shows both rates after the
call. A box whose call-waiting detection is on can hang up after a short
stop of the data that it takes for call waiting; every stop is in the log
(`data stopped ...`), and turning that detection off in the box's dialing
settings is the fix. On every call, WebTV or not, the MSS of each TCP
connection's opening packets is lowered to fit the smaller of the two
sides' packet sizes (MRU), so a caller that takes packets under 1500 octets
still gets whole pages and images (up to 0.14.5 the full-size packets of a
download were dropped and it stalled). Other packets too large for it go in
pieces, or their sender is told the size. The log line `packet size: ...`
after the call shows both sizes, the connections held and any packet still
too big. The box answers no PPP echo request, so a WebTV port
sends it none (up to 0.14.1 a busy box was cut off after about 2 minutes,
"the caller stopped answering echo requests"). A WebTV Plus whose log shows a rate renegotiation
begun by the caller about every 22 s is running its modem's automatic
fall-forward (the factory default); `AT%E1` in its TellyScript turns that
off. The call is a dial-up
connection, but the box logs in with its own built-in name and password,
so any is taken, with no encryption and no terminal menu. For that call
the box's old service addresses (10.0.0.1, 10.0.0.2, 10.0.128.1 and
10.0.1.129) go to the **WebTV server** and its fixed name server to the
port's. A Dreamcast Live port sends 10.0.1.129, the address of WebTV for
Dreamcast (the Japanese WebTV client for the console), to the same server.

The WebTV server is chosen on the Services page (`[services]
webtv_server`): **WebTV Redialed** (the default; community.webtv.zone,
looked up every 10 minutes, 31.97.100.150 until a lookup has worked),
**HackTV Public Minisrv** (71.244.121.234), **ZefieTV** (216.126.232.171),
or the address of a server of your own, on your network if you like.
Netstalgia answers the same numbers the same way.

## 1 303 494 4774: the time

**303 494 4774** (with or without the 1), the number of NIST's Automated
Computer Time Service, gives the time on any port in ACTS's own format, so
the time-setting programs of the day and the NTP ACTS driver, which come set
to that number, work unchanged against the box. The box answers it while
its clock is set (NTP), at up to 9600 bit/s and on (V.32bis and below, as
ACTS) with no error control or compression: the banner, then a line a
second (each two seconds at 300 bit/s) with the Modified Julian Date, the
date and time in UTC, the US daylight time code and the on-time marker,
sent 45 ms ahead of its second. A program that echoes the marker has the
advance measured for its line, and the marker turns from `*` to `#` once
three measurements agree; `?` gives a short help. The call ends after 55
seconds. The number is fixed. Netstalgia answers the same number the same
way. The marker is within about 5 ms of its time: the box works in 10 ms
blocks.

## Multilink

A client with two modems can use both lines at once as one connection
(Multilink PPP, RFC 1990). It is off by default. Turn it on on Internet / PPP,
and set **Links** to 2 for the user on Users. The computer dials both lines
and logs in on each with the same name. The two lines then have one address,
and carry parts of the same packets, each by its speed. When one line ends,
the connection goes on with the other, and the line can be dialled again.

With Links at 1 a second line of the same computer is hung up, and also when
there is no memory left for it; the first one goes on. Another computer that
logs in with the same name gets a connection of its own.

A client that adds and drops its second line by the traffic can ask first
(BAP, RFC 2125; in Windows 2000 and XP "Dial devices only as needed"). This is
on with Multilink. When the client wants to dial, the box gives it the number
for the other line: the one that the first modem has dialled, if that line
answers it with PPP too, else the line's own number. The line is then kept from
calls of the box for a minute. When the client wants to be called, the box
rings the other line; this needs Calling. The number that the client gives is
only shown, or has to be one of the other line's when **Callback number** is
**Must match the line** or **Choose the line by number** (see Callback below),
and the limit of 5 calls in 10 minutes counts both. A user who must be called
back cannot dial in on the second line this way. The Lines page, the call log
and the PPP log show these requests and calls.

## Calling

Under Phone Lines > Calling the box can call the modem or telephone on one of
its ports: Dial takes the number and whose number is shown as the caller ID.
When a modem answers, the box is the calling modem (V.34 at most) and serves
it like a caller. A port with a **number** can also be dialed from
the other port: the two are joined inside the box, and the caller hears
ringback, busy tone, or congestion tone when nobody answers. Calling is
off by default. The HT801, HT802, HT812 and the PHONE port of the HT813 ring,
each with the voltage of its original firmware. It has been tried on an HT802
with one two-channel line chip, and not yet on the HT801, the HT813 and the
HT802 with two line chips. The OBi200 does not ring yet, and has no page and no
settings for it.

What a line rings with is its own, under Phone Lines > Line Settings: the
standby voltage, the rhythm, the ring frequency and the caller ID. The line's
region, North America or Europe, gives the defaults: 2 s of ringing in 6 s and
caller ID as Bell 202 with number and name, or 1 s in 5 s and ETSI data. The
ring frequency is 20 Hz in both, and can be set to 25 Hz.

**Caller ID** is sent after the first ring: as Bell 202, a single data message
(number) or a multiple one (number and name), or as V.23 to ETSI EN 300 659-1
and -3. The date and time go with it once the clock is set. The status page
and the call log show the calls placed, with both numbers and the result.

## Callback

A user can be called back after logging in: the first call ends, the server
calls the same line, and the same user has to log in again. It is off by default
and needs Calling. Turn it on on Internet / PPP. On Users each user has a
**Callback** field: with **Optional** the client is called back when it asks for
it, with **Required** always, and the user cannot get in without it. When a
callback is not possible (Calling is off, one is under way already), an optional
one is not offered and the call goes on, and a required one ends the call. While
the switch is off, all users log in without callback.

The client asks with the LCP callback option (RFC 1570) or with CBCP, which also
says how many seconds to wait before the call (0 to 255; the server waits at
least the time set, 3 by default). A RADIUS server orders callback with
Service-Type Callback-Framed, which is always required. A number from the client
or from RADIUS (Callback-Number, Callback-Id) is not dialled: the call goes to
the line of the first call, and the number is shown and logged. **Callback
number** changes that. With **Must match the line** it has to be a number of
that line, else the callback is refused. With **Choose the line by number** the
line whose number it is is called, the other one too; a number of no line is
refused, and without a number it is the line of the first call. The numbers of a
line are on Calling: its own, and up to three under **Also known as** by which
it is known outside. A line in use or not answered
is tried three times, 30 seconds apart, and a user is called back at most five
times in ten minutes. The call log names the other call of the two. With RADIUS
accounting on each of the two is a session of its own, and the first ends with
Acct-Terminate-Cause 16 (Callback).

## Fax

Set a **fax number** on Status > Fax and a fax machine that dials it, on
either port, is answered by the box: Group 3, black and white, V.27ter, V.29
and V.17 up to 14400 bit/s, coded in MH, MR or MMR, with or without error
correction (ECM). Super G3 (V.34) is not offered. An empty number, the
default, means no faxes, and the number is not taken without an
administrator password of your own.

The page shows a call as it goes and draws the page coming in, line by line,
and lists what was received: view, PNG, PDF, TIFF, delete. The PNG and the PDF
are made in the browser; without a script there is the TIFF.

Without error correction a page ends with a mark. Some modems stop before it is
out; such a page is taken when its rows are good, and marked **incomplete (no
end mark)**: rows may be missing at its end. The result of its fax is
Incomplete in the list, in the log and in what is sent to a web server.

**Log** tells how a fax came, as text to copy: the sender's number and
subaddress, what the box offered and what the sender chose, each speed and
why it changed, the trainings and repeats, every page with its size, bad rows,
time, level, signal to noise ratio and our answer, and the signals of the call
with their times. A sending machine does not tell what else it can do, so the
log cannot either. Above the list are the calls, faxes and pages since the box
started, how the calls that failed ended, and the log of the last one that
left no page.

Faxes are kept in memory only: a restart loses them. They may take half of the
memory that is free when the fax number is set, 6 MB at most, or a quarter
while full-call recording is on, which has the other quarter. 1 MB holds some
20 full pages of text at fine resolution, some 40 with MMR. A page that has
begun may go 256 KB over that limit; pages after it are refused. When room is
needed, the oldest fax that was downloaded goes first. One that nobody has
downloaded is never dropped: with no room left the box confirms no further
page, so the sending machine reports it as not sent, and the next caller
hears busy tone. A firmware update waits until they are downloaded or
deleted. A fax call is never recorded or reported to the diagnostics server.

Three limits, none of them set by default. **Pages of a fax**: the page after
that many is not confirmed and the call ends; the confirmed ones stay.
**Keep faxes for** so many hours: then a fax is deleted, also when nobody has
downloaded it or the server below has not taken it yet. The hours are counted
from the end of its call, whether the box's clock is set or not. **Delete
after sending**: a fax goes as soon as the server has taken it. A fax that is
being received, sent on or downloaded is deleted only after that.

**Send to** passes each fax on as a TIFF file to one server of yours, off by
default: `ftp://nas/faxes`, `https://server/path` or `http://server/path`,
with a user name and password. It is sent when both lines are free, stops when
one is picked up, and is tried again until the server has it; the list says
Waiting, Sending, Sent, or Failed with the reason. A fax that was sent counts
as downloaded. With ftp and http neither the fax nor the password is
encrypted, so keep those to your own network. With https the server's
certificate must come from Let's Encrypt. An FTP file is written under its
final name, so an upload that was cut short stays there as a part of a fax
until the next try overwrites it. The web server gets a form's POST
(multipart/form-data) with the fields time, line, from, pages, speed, ecm,
result and the file as fax; any 2xx answer means it was taken.

## Numbers to services

A number can also connect a caller straight to one service on the internet,
with no PPP and no prompt. **Raw** passes what the modems send both ways as
it is, for a game or program with its own protocol: the AOL client of
Neverwinter Nights dials **1 696 738 4825** (NWN-REV-IVAL) and reaches the revived server.
**Telnet** says `Calling` and the name, then joins a board or text service.
The call ends when the service hangs up.

Put up to 16 numbers of your own on the **Dialplan** page (number, host,
port, raw or telnet, a name); a host on your own network is fine. The box
also answers the numbers in [Netstalgia](https://netstalgia.online)'s
signed list of services, which it fetches once a day (switch it off on the
same page and it never asks). Your numbers come first. The list as it was
at the release ([lists/services.txt](lists/services.txt)) is in the image.

## The callers' names

A dial-up caller's name server is the box itself (`[network] dns_relay`, on
by default): the box asks the DNS servers of the Network settings, or with
both empty the ones your network gave it, and passes the answers on. It
answers a question for IPv6 addresses (AAAA) itself, with none: the dial-up
link carries IPv4 only, and a caller with an IPv6 stack (Windows XP with
IPv6 installed, on a network that is mostly IPv6) would otherwise be handed
addresses it cannot reach. With it off the callers are given the two
servers to ask themselves, as before. A Dreamcast Live port keeps its own name
servers, and a call in archive mode keeps the archive's.

## IPv6

The box takes an IPv6 address on its LAN port when your network's router
offers one (Network page, IPv6, on by default), and with it the router's
IPv6 name servers. Its own connections to boards and services then go over
IPv6 or IPv4, whichever the name has and works. The dial-up callers stay on
IPv4 (their name server answers them no IPv6 addresses, above); on a
network with IPv6 alone their names still resolve, through the router's
name servers.

On a network that has no IPv4 at all, the box still carries the callers'
IPv4 out over IPv6: it translates each caller's packets to IPv6 (through
your network's NAT64) and back, so an old machine with no IPv6 of its own
reaches the IPv4 internet. A site that has only an IPv6 address is reached
too, through a stand-in IPv4 address the box's name server hands out for
it. None of this is set up or seen by the caller, and where the network
has IPv4 the callers' IPv4 goes out as IPv4 as before.

## The terminal menu

With **Terminal menu** on (Dialplan page), a caller who dials a
port's Internet number with a terminal program (HyperTerminal, Telix,
minicom) gets Netstalgia's main menu instead of silence: the planet and
the wordmark in ANSI art, "ANSI colour? Y/n" (n: plain ASCII), then a
menu with a highlight bar. **1 Start PPP** hands the same call over to PPP,
**2 Who's online** shows what the box's lines are doing, **3 BBS
directory** lists every board of 1-800-BBS-DIAL, 15 a page, with a search
over names, places, software and descriptions and a page for each board
(location, software, nodes, the login for new users, the guide's
description), and **C** there connects to the board on the same call;
logging off the board comes back to the directory. **G** says goodbye.
Dial-Up Networking callers never see it: their first PPP frame takes them
straight to PPP, also when the program sends something else first (a chat
script's CR after CONNECT); a frame does not while the caller is on a board. The board details come from the Telnet BBS Guide, by way
of a second signed list from Netstalgia; until the box has it, the
directory shows names and numbers. Off by default: a PPP program that waits
for the box to speak first needs it off. The menu is shared with
Netstalgia's own dial-in (`term/`).

## RADIUS

The PPP logins can be checked by a RADIUS server (RFC 2865) as well as by
the box's own user list. It is **off until you turn it on**, on the RADIUS
page beside Users (or `[radius]` in the config file): the server's address,
its port (1812), the shared secret, how long to wait for an answer (3 s)
and how many times to ask (2).

The order: each login goes to the server first. When it accepts, the
caller is in. When it rejects the login, or does not answer within the
wait times the tries, the user list on the Users page decides, so a user
listed there can always log in, server or no server. With RADIUS on, the
list may be empty. The line never waits for the server: other calls and
the pages go on while it thinks.

An accept may name the service it is for (Service-Type). Only PPP is given:
Framed-User and no Service-Type at all are taken, and Callback-Framed-User
while callback is on; an accept for anything
else (Login-User, Administrative-User and so on) counts as a reject, as RFC
2865 asks, and the log says so. A `radius` number's check before the answer
may also be accepted with Call-Check.

All four logins work through it: PAP (User-Password), CHAP-MD5
(CHAP-Password and CHAP-Challenge), MS-CHAP v1 and MS-CHAPv2 (Microsoft's
attributes of RFC 2548). For MS-CHAPv2 the server's MS-CHAP2-Success is
what the caller gets back, and MPPE is keyed from its MS-MPPE-Send-Key and
-Recv-Key (v1: MS-CHAP-MPPE-Keys), so encryption works as with the list.
The server can also require encryption for a user
(MS-MPPE-Encryption-Policy = Encryption-Required) and limit the key lengths
(MS-MPPE-Encryption-Types). Such a user's call is encrypted or it ends: one
whose program does not encrypt, or that logged in with PAP or CHAP-MD5, which
make no keys, is refused, and the log and the call list say "encryption
required, not agreed".
Every request carries a Message-Authenticator (first), and every answer must
carry a right one too, checked before anything else in it, then its Response
Authenticator; one that does not check out is dropped as if it never came
(so a server that never sends one counts as not answering). This is the
defence against BlastRADIUS (CVE-2024-3596), a forged answer that would let
a caller in. For an old server that cannot send it, "Require
Message-Authenticator" on the RADIUS page (`require_message_authenticator`)
can be turned off; keep it on otherwise. The box
names itself `v90d` (NAS-Identifier) and sends its LAN address, the port
(NAS-Port 1 or 2, Async), Service-Type Framed-User, Framed-Protocol PPP and
the number dialled (Called-Station-Id). A WebTV box's built-in login is
never sent.

An accept can limit the call: its length (Session-Timeout), the time without
traffic (Idle-Timeout) and the user's calls at a time (Port-Limit). An
address for the client (Framed-IP-Address) must be the one the port gives its
client; any other counts as a reject, and the log says so. With multilink on,
a Port-Limit of 2 or more lets the user join both lines; without one the user
has one line to a connection.

**Accounting** (RFC 2866) is a switch of its own on the same page, off until
you turn it on, with its own port (1813). Each client's call is then reported
when its IP comes up or callback is agreed, and when it ends, with the user,
the address, the length,
the octets and packets each way and the reason for the end; and in between as
often as the RADIUS server asks for the user (Acct-Interim-Interval) or as the
page says. Each line of a multilink connection has a report of its own, with
the octets of that line, framing included, and the packets of the whole
connection on one of them; Acct-Multi-Session-Id is the same for all its lines
and Acct-Link-Count says how many it has had. The Class of the accept goes back
unchanged. Session names (Acct-Session-Id) begin with 64 random bits drawn at
each start of the daemon, so they do not repeat after a restart. A report
without an answer is sent again for several minutes and then given up, with a
line in the log; calls never wait for it.

The daemon's log has a line for each login that went to the server, such as
`login "alice" (PAP): RADIUS rejected, local list accepted`, and each call's
log says the same ("Login:").

With FreeRADIUS 3, for a box at 192.168.1.2:

    # clients.conf
    client v90d {
        ipv4addr = 192.168.1.2
        secret = the-shared-secret
        require_message_authenticator = yes
    }

    # mods-config/files/authorize (the "users" file)
    alice   Cleartext-Password := "wonderland"

A cleartext (or NT-Password) entry serves all four logins; `mschap` and
`chap` are in the default site's authorize and authenticate sections, and
`mschap` sends the MPPE keys (`use_mppe = yes`, its default); its
`require_encryption = yes` has every MS-CHAP user encrypt. FreeRADIUS
3.2.5 and later put a Message-Authenticator in every answer; an older one
may not, and its answers then count as none until it is upgraded or the
switch above is turned off. `radiusd -X`
shows each request. Before dialling, `radtest alice wonderland 127.0.0.1 0
testing123` on the server itself (localhost is a client there by default)
checks the users file.

## The dial-out modem (HT813)

The HT813 has a LINE (FXO) jack as well as its phone jack. There, v90d is
also a modem for a computer on your network to dial out with, reached over
TCP on the box's address (the box is on its WAN and LAN jacks alike). It is
**off until you turn it on**: under Phone Lines > Modem (FXO) in the web pages,
give one or both of its services a TCP port (0 is off). The examples below
use 2218 and 2217. The modem itself is set by AT commands, as below.

- **raw TCP** (2218 here): the octets as they are, both ways, as a COM-over-TCP
  bridge sends them (`nc`, `socat`, a terminal program's TCP connection).
  Closing the connection hangs up.

      socat pty,link=/tmp/modem,raw,echo=0 tcp:192.168.1.2:2218   # a serial port for pppd

- **telnet with the Com Port Control Option, RFC 2217** (2217 here): `telnet
  192.168.1.2 2217` to type AT commands, or pyserial's
  `rfc2217://192.168.1.2:2217` URL or a virtual COM port driver that
  speaks RFC 2217, which see the control lines too: DTR off hangs up
  (`&D2`, the default), DCD is on during a call, RI while the line rings.

One computer at a time on either port (another is told the modem is in
use). Both are only on the box's Ethernet: a dial-up caller of the box
cannot reach them.

The commands:

| command | |
|---|---|
| `ATD<number>` | dial: waits for dial tone (`NO DIALTONE`), DTMF; `,` pauses S8 seconds, `W` waits for dial tone again |
| `ATA` | answer a ringing line (`RING` is shown; `ATS0=n` answers after n rings) |
| `ATH` | hang up |
| `+++` | back to commands during a call, with S12 of silence either side; `ATO` goes back to it |
| `AT+MS=V90` | the modulations offered: `V92`, `V90`, `V34` (the default when dialling), `V32B`, `V32`, `V22B`, `V22`, `V21`, each with those below it; `AT+MS=V34,1,0,28800,0,28800` also caps the rates sent and received; `AT+MS?` shows it. The settings of the box stay the limit |
| `AT+ES=3,0,2` | V.250's error control: when we call `1` none, `3,0` if the far end has it (the default), `3,2` or hang up, `3,3` V.42 or hang up; the third number the same for a call we answer: `1`, `2` (the default), `4`, `5`. `AT\N0`, `\N3`, `\N2`, `\N4` do both at once |
| `AT+DS=3`, `AT+DS44=3` | V.42bis and V.44 compression: `0` off, `1` sent only, `2` received only, `3` both; `AT%C0` and `AT%C1` switch both kinds. MNP 5 is taken only with `AT+DS=3` |
| `AT+MR=1`, `AT+ER=1`, `AT+DR=1` | report the modulation and rates, the error control and the compression before `CONNECT` |
| `AT+GMI`, `+GMM`, `+GMR`, `+GCAP` | who we are and what we have; several extended commands on a line have `;` between them |
| `AT&W` | keep the settings until the box restarts: `ATZ` and the next connection bring them back, `AT&F` the defaults |
| `ATX0`, `AT&C0` | `CONNECT` without its text; DCD always on |
| `ATE`, `ATV`, `ATQ`, `ATZ`, `AT&F`, `AT&D`, `ATI`, `A/` | as on any Hayes modem |
| `ATSn=v`, `ATSn?` | S0 rings to answer, S7 seconds to connect (50), S8 the comma (2), S12 the guard time |
| `ATI6` | the call, this one or the last, as a US Robotics modem's link diagnostics: characters, octets and V.42 blocks each way, blocks resent, retrains, the modulation, protocol and compression, both rates (`Speed 49333/31200`, from / to the far end), SNR, how long, and why it ended |
| `AT\V1`, `AT\V0` | the `CONNECT` line: `\V1` (the default) the single-line form, `CONNECT 49333/ARQ/V90/LAPM/V42BIS`; `\V0` the rate alone, `CONNECT 49333` |

V.42 and V.42bis are used when the far end has them. `CONNECT` gives the
rate from the far end, then (with `\V1`) `/ARQ` when V.42 is up, the
modulation (`V90`, `V34`, `V32`, `V22BIS`, ...), and `/LAPM` with
`/V42BIS` or `/V44` when compression is on (an MNP caller of a phone port:
`/MNP`, with `/MNP5` when class 5 is on; `+DR: MNP5`); a call without error
control reads `CONNECT 19200/V34`. Results so far are in [BOARDS.md](BOARDS.md) (the HT813): V.90
at about 40 000 bit/s down when dialling v90d on another box.

## A phone port as a modem for your computer

A program that answers calls through a modem on a serial port (a bulletin
board, a terminal program, a PPP server of your own) can have a phone port of
the box for that modem. It is **off until you turn it on**: under Phone Lines,
give the port a TCP port (Serial port (RFC 2217); each phone port has its own,
`serial_port` in `[line]` and `[line2]`). Connect to it as to the dial-out
modem's telnet port above: with a virtual COM port driver that speaks RFC 2217,
with `rfc2217://192.168.1.2:2301` in pyserial, or with `telnet` to type the
commands yourself.

While a computer is connected, a call to the port's number rings there: `RING`
and RI. The box does not answer it; the computer does, with `ATA`, or by itself
after `ATS0=1`. Then come `CONNECT`, DCD and the call's data. `+++` and `ATH`
or DTR off hang up, and so does closing the connection. The commands are those
of the dial-out modem. After `AT+VCID=1` the first `RING` is followed by the
date, the time and the number of the calling port (`NMBR = 5550101`, from
Calling); `AT+VCID=2` gives the same as one message in hexadecimal.
`ATD` with the number of a phone port rings that port, its own or the other
one, and the modem there that answers is connected to the computer; `BUSY` and
`NO ANSWER` say why not. It is an error for any other number, and while Calling
is off or the box cannot ring its ports. S7, 50 seconds, counts the ringing too.
The port's settings are the most a call may have, and the commands can only take
from them.
**A computer that is connected and does not answer leaves the caller ringing.**

To keep the port's number for the box and give the computer numbers of its
own, list them under Numbers to answer, as the caller dials them: up to 16
numbers or patterns with commas between them,
`serial_numbers = 5551234, _555[2-5]XXX, _77.` (the patterns of the Numbers page:
`X` any digit, `Z` 1 to 9, `N` 2 to 9, `[2-5]` a range, a last dot one or more
digits). Then only those are the computer's. A listed number is never answered
by the box: with no computer connected it rings until the caller gives up, as
with a modem that is switched off. Every other number, the port's own too, is
answered as without a serial port; list the port's own number to give it to the
computer. Faxes, boards, services, the time service and the other port's number go before
a pattern, and one of those listed itself is refused. With the TCP port at 0
the list is kept and has no effect.

With nobody connected and no numbers listed the port works as without this setting. Boards, services
and numbers with a service of their own are answered by the box as before,
and so is every call on a port whose service is Saturn. One computer at a
time on each port, only on the box's Ethernet, **with no password and not
encrypted**: anyone on your network can connect, unless you give the
Allowed IPs: up to 16 addresses or subnets,
`serial_allow = 192.168.1.20, 192.168.2.0/24`. The box looks at the IP the
connection comes from. An empty list is the box's own network: the subnet of its
LAN address at that moment, so not an outside address that your router passes
on, and nobody without a LAN address. A list that is not empty is all there is:
name your own network too if it is to connect. Any other IP gets no answer at
all and is not logged. A change counts for the next connection, and an IP that
is no longer allowed (also because the box's address has changed) is
disconnected when it has no call. The Status page shows which IP is connected
and for how long, the line settings, the control lines as lights (RI is lit for
as long as the line is ringing, pauses included) and the octets.

## What it is made of

Linux, busybox and a C library are used as they are. Everything else in the
image is written here from the ITU-T recommendations and the RFCs: the board
support and drivers for the HT802's chips, the telephony, the modem itself
(the signal processing of every modulation above, in fixed-point C99), the
link layers, the PPP server, the telnet side of the bulletin board calls,
the web interface, the loader and the build.
The one other outside part is OpenVPN (with mbed TLS), built unchanged from
source for the optional IWANGO tunnel. There is no Grandstream code or
binary in the image and no closed blob.

The modem is [libv90modem](https://github.com/v9x-labs/libv90modem)
(GPL-2.0-only), a library in a repository of its own that v90d builds
against. `fw/setup.sh` fetches a pinned release of it (0.7.5, checked by
SHA-256, like the other dependencies) and unpacks it next to this tree
(`fw/setup-libv90m.sh` does that part alone); to
build against a working copy instead, say where it is with `LIBV90M=`
(`libv90m.mk`).

`DESIGN.md` says how it is built and why, `HARDWARE.md` what was learned
about the box, `PROGRESS.md` what was measured and when, with the test
output.

## Boards

| board | part number | phone ports | status |
|---|---|---|---|
| HT802 V2.5A | `9610003725A` | 2 | **Tested** (the bench unit) |
| HT802 V1.6A | `9610003716A` | 2 | **Confirmed by its owner** (issue #4) |
| HT802 V1.6C | `9610003716C` | 2 | **Runs v90d from flash, PHONE 2 tested** (owner's local build; PHONE 1 unqualified) |
| HT802 V1.5A | `9610003715A` | 2 | **Confirmed by its owner** (issue #48) |
| HT802 V1.5B | `9610003715B` | 2 | **Confirmed by its owner** (issue #131) |
| HT802 V2.1A | `9610003721A` | 2 | **Confirmed by its owner** (issue #26) |
| HT802 V3.0A | `9610003730A` | 2 | **Accepted by the loader, untested** (issue #115) |
| HT801 V1.0A | `9610003610A` | 1 | **Confirmed by its owner** (a V.90 call) |
| HT801 V1.1A | `9610003611A` | 1 | runs v90d from flash; no dial-up call yet |
| HT801 V3.0A | `9610003630A` | 1 | **Confirmed by its owner** (issue #75) |
| HT812 V1.5B | `9610005015B` | 2 | **Tested** (V.34, V.90 and V.92 calls) |
| HT812 V1.5A | `9610005015A` | 2 | **Accepted by the loader, untested** |
| HT813 | `9610006311A` | 1 (and an FXO dial-out line) | runs v90d from flash; bring-up |
| HT813 V1.1E | `9610006311E` | 1 (and an FXO dial-out line) | starts v90d (issue #139); phone jack, LINE jack and calls untested |
| Obihai OBi200 (hardware 1.4) | (none) | 1 | **Tested** |

The loader starts v90d only on a part number it knows. On any other board it
hands the box back to the stock firmware, so an unlisted board ends up where it
started. The status words and what is still untried are in
[BOARDS.md](BOARDS.md). Other HT802 and HT801 revisions are not listed yet.

The HT813 is the one-port box with a LINE jack as well: there v90d also runs a
dial-out modem for a computer on your network (see "The dial-out modem (HT813)"
below).

The **HT802V2** is a different, newer product that runs signed firmware
(stock 1.0.15.x, `SecureStatus: 3`). Its stock upgrader refuses v90d, because
the install relies on the upgrader taking an unsigned image, so the normal
install path is closed. Whether v90d can still be booted another way (its
kernel and userspace written past the upgrader, under the genuine signed
U-Boot) is an open question, not yet decided. See [BOARDS.md](BOARDS.md).

The **Obihai OBi200** runs v90d on its own Linux 6.6 kernel, on top of the
community firmware: a V.92 call at 54 666 bit/s with PPP and the internet
through it has been made on a unit. Its v90d file (`v90d-obi200.fw` in each
release) is installed on the OBi's update page; see
[fw/obi/README.md](fw/obi/README.md).

Tested with three modems:

| modem | what connects |
|---|---|
| Conexant CX93001 (USB) | every modulation in the list; V.90 about 50666 down / 28800 up; V.92 about 50666 / 25333 (`AT+PIG=0`) |
| U.S. Robotics 5686 (external, V.92) | V.90 54666 / 26400; V.92 54666 / 40000 (it asks for PCM upstream by itself) |
| U.S. Robotics 56K of 1998 (x2 with the V.90 upgrade) | V.90 54666 to 56000 / 28800; x2 56000 / 28800 when x2 is offered |

From Linux pppd and from Dial-Up Networking in Windows 98 SE and Windows XP
with MPPC compression: V.90 in both, V.92 in Windows 98 SE with the 5686.
Two calls at once, one on each port, have been made at V.90 and at V.92.

V.92 is offered by default (`v92 = off` to stop it) and used when the
caller's modem asks for PCM upstream; a caller that does not ask gets V.90,
and so does a V.92 call whose start-up does not succeed (with the Conexant
about one call in seven). An upgraded box keeps the setting it had.
With V.92 on, a caller's modem that asks for V.92 Quick Connect (it has
called this box before and remembers the line) gets the short start-up,
which skips most of V.8 and the line probing; one that does not finish it
within 2 s gets the ordinary start-up. After each call where it was asked
for, the log says what came of it (`V.92 Quick Connect: asked ...`). It has
not been tried with a real V.92 modem yet.

The two 56k schemes from before V.90, x2 (U.S. Robotics, 1997) and K56flex
(1996), can be offered to a modem that speaks one. Both are answering only,
need V.34 in the modulation list, are mu-law only, and are off by default;
turn either on per port on the Modem page (`x2 = on`, `k56 = on`). They are
heavy in data mode, so the box serves only one such call at a time across
both ports, whichever scheme it is.

x2 is tested: the U.S. Robotics 56K of 1998 above connected at x2 56000 /
28800 with a PPP session that held for 3:50 (the caller hung up), clean,
once libv90modem 0.5.0's error-control fixes were in. A caller that does not
take x2 up is left with V.90 or V.34 as before.

K56flex is experimental and has not been tried on a real K56flex modem yet
(a Zoom 2948 is on the way); it has only been proven against Motorola's SM56
soft modem run under emulation, which connects at 32000 to 52000 down and
28800 up. Leave it off unless you are testing it. The box offers K56flex
versions 1 and 2 and takes version 2; a modem that chooses version 1 (an
early Rockwell one, such as a WebTV Plus) is declined and goes on as V.90
or V.34. After each such call the log shows what the caller chose
(`K56flex: we offered versions 1 and 2; the caller chose version 1,
declined ...`). Neither scheme was ever
published; see libv90modem/DESIGN.md, 4.2b.

The bulletin board calls were made with the Conexant: a board's own
number from Linux (227 835 3422 reached Telehack), and 1 800 BBS DIAL from
HyperTerminal in Windows XP at V.90 with error correction. The box fetched
the Telnet BBS Guide's list by itself, 1073 boards that day.

Not tested yet: other modems, the HT801 V1.1C, a real Dreamcast or Saturn,
Windows 95 and Windows Me, and a file transfer (Zmodem) on a bulletin
board call.

## Installing

Download the file for your box from the releases page and see
[FLASHING.md](FLASHING.md): `v90d-ht801fw.bin` for an HT801, `v90d-ht802fw.bin`
for an HT802, `v90d-ht812fw.bin` for an HT812 (its stock page wants the name
`ht81xfw.bin`), `v90d-ht813fw.bin` for an HT813, and `v90d-obi200.fw` for an
OBi200 (see [fw/obi/README.md](fw/obi/README.md)). In short: log in to the stock web page, wait two
minutes after the box has started, upload the file on the firmware upload
page, wait three minutes. The box comes back on the same address with the
v90d pages (user `admin`, password `admin`; change it). An existing v90d is
upgraded the same way from its own Firmware page, and the settings are kept.

## Building

A Linux PC with the usual build tools (gcc, make, python3, curl, bc, flex,
bison) is enough.

```
sh fw/setup.sh          # fetches libv90modem, the cross toolchain, Linux, busybox, OpenVPN and mbed TLS (checked by SHA-256) and builds them
make -C fw release      # fw/build/release/: v90d-ht801fw.bin, v90d-ht802fw.bin, v90d-ht813fw.bin
make -C fw release-ht812 # fw/build/release/v90d-ht812fw.bin, the HT812's file
```

Tests (no box needed):

```
sh fw/setup-libv90m.sh  # enough for make check alone: fetches only libv90modem
make check              # everything on the PC (libv90modem's suite first)
make check-host         # the same without libv90modem's own suite (what CI runs)
make check-arm          # the same code built for the box, under qemu-arm (needs qemu-user-static)
make -C fw test-release # the firmware file, the flash tools and the loader against models of the box
```

## Layout

| directory | what |
|---|---|
| `ppp/` | the PPP server |
| `tel/` | tones, dialling, the call's life |
| `dce/` | modem, link layer and PPP tied into one call |
| `srv/` | the daemon: calls, network, NAT, the per-port services, the bulletin board and service calls, the RADIUS client |
| `term/` | the terminal menu: screen, art, the BBS directory and the Telnet BBS Guide's details (shared with Netstalgia) |
| `lists/` | Netstalgia's signed lists in the image: the bulletin boards, the numbers to services |
| `cfg/` | settings, status and the web interface |
| `arch/` | the Archive service's helpers |
| `fw/` | the firmware: kernel board support and drivers, loader, flash tools, image and release build |
| `test/`, `rig/` | the test harness, real-modem test rigs for a PC |
| `live/` | the bench scripts used for the measurements in `PROGRESS.md` |
| `refs/` | notes on the hardware, as facts |

## Licence

GPL-2.0-only, see [LICENSE](LICENSE). Contributions are welcome, see
[CONTRIBUTING.md](CONTRIBUTING.md).

This project is not affiliated with Grandstream. Flashing third-party
firmware is at your own risk.
