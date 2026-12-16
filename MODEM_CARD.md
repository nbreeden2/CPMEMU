# CPMEMU Modem

*Status: shipped 2026-04-29 (Steps 1-6 complete). Verified end-to-end
against QTERM v4.3e on the comms disk: dial-out, telnet IAC handling,
inbound RING/ATA, S0 auto-answer, +++ escape, ATH hangup, phonebook.
Status inspection via `MON> MODEM`.*

The Phase 4 modem is, in essence, a **Hayes Smartmodem 1200 living
on the far end of one of the SIO-2 / 88-2SIO channels** — except the
phone line goes to the internet instead of POTS. CP/M sees a UART
with a thing on the other side that responds to `AT` commands and,
when told to dial, opens a TCP connection to a telnet BBS. To any
CP/M comm program (BYE, MEX, IMP, MDM7, Kermit), it is a Smartmodem.

This is a card emulated as a **new serial backend**, not a new S-100
card. A real Smartmodem was external hardware on the RS-232 line, not
a bus card; the CPMEMU equivalent is a backend on whatever serial
port the user plugs it into.

New to the modem? Start with the [Quick start](#quick-start). The
numbered sections after it are the full reference and the design
notes.

---

## Quick start

### Dial out

1. Start the `comms` profile. It puts a modem on the second SIO-2
   card, channel A (ports 22/23), and listens for incoming calls on
   TCP port 2323:

   ```
   cpmemu --profile comms
   ```

2. At `MON>`, put the comms disk on drive B:, boot CP/M, and start
   the QT-IMSAI terminal program (QTERM 4.3e set up for those ports):

   ```
   MON> FIF MOUNT B comms.unpacked
   MON> GO F800

   Memon/80 2.6 by M.Eberhard
   RAM: F78F
   >BO
   Booting
   62K CP/M VERS 2.2 D01

   A>B:
   B>QT-IMSAI
   QTERM  V4.3e
   (C) Copyright  DPG  1991 - All rights reserved
   Version for IMSAI 8080 - VT 100
   Escape character is ^^
   ```

3. Type AT commands. They go straight to the modem:

   ```
   ATI
   CPMEMU 1.0

   OK
   AT&V
   E1 Q0 V1 X1   S0:000 S2:043 S12:050   rate=2400 listen=2323

   OK
   ```

4. Dial. Any of these forms works (see [§5](#5-dial-string-syntax)):

   | Type | Meaning |
   |---|---|
   | `ATDT bbs.fozztexx.com` | host name; port 23 (telnet) unless given |
   | `ATDT heatwave.ddns.net:9640` | host and port (`telnet://host:port` also works) |
   | `ATDT 5551212` | a "phone number" from the phonebook |
   | `ATDT heatwave` | a name from the phonebook |

   The modem answers `CONNECT 2400`, and from then on everything you
   type goes to the far end. The shipped phonebook,
   `modem-phonebook.txt` next to `cpmemu.exe`, lists seven telnet
   BBSes: `fozztexx`, `heatwave`, `particles`, `apple2`, `blackflag`,
   `dura` and `cave` (see [§6](#6-phonebook)).

5. Hang up. Wait a second, type `+++`, and wait another second. The
   modem says `OK` and is back in command mode with the call still
   up. Then `ATH` hangs up (or `ATO` goes back online):

   ```
   +++
   OK
   ATH
   OK
   ```

6. Leave QT-IMSAI with **Ctrl-^** (Ctrl+Shift+6 on a US keyboard),
   then `q`. Its escape key is Ctrl-^, not QTERM's usual Ctrl-\,
   because Ctrl-\ is cpmemu's break-to-`MON>` key.

### Take a call

Another program "calls" the modem by opening a telnet connection to
its listen port, for example from a Windows prompt:

```
telnet 127.0.0.1 2323
```

The modem rings, and you answer with `ATA`:

```
RING
ATA
CONNECT 2400
```

To answer automatically, set the number of rings first: `ATS0=1`.
When the caller hangs up, the modem says `NO CARRIER`. The listener
only accepts connections from this PC (127.0.0.1).

### Put a modem in your own profile

A modem is a serial backend, so it goes on any SIO-2 or 88-2SIO
channel. This is the comms profile's setting:

```
SIO2B = on
[SIO2B]
CHA      = modem:listen=2323
CHA_BAUD = 9600
```

Options go after `modem:`, separated by commas
(`modem:listen=2323,connect-rate=1200`):

| Option | Meaning |
|---|---|
| `listen=PORT` | accept incoming calls on TCP `127.0.0.1:PORT`; omit for dial-out only |
| `phonebook=PATH` | use this phonebook instead of `modem-phonebook.txt` |
| `connect-rate=N` | the speed in `CONNECT N`: `300`, `1200`, `2400` (default) or `9600` |

`MON> MODEM` shows each modem's state (see MONITOR.md).

---

## Contents

0. [Quick start](#quick-start)
1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Architecture](#3-architecture)
4. [AT command set (v1)](#4-at-command-set-v1)
5. [Dial-string syntax](#5-dial-string-syntax)
6. [Phonebook](#6-phonebook)
7. [Telnet protocol handling](#7-telnet-protocol-handling)
8. [Behavior edge cases](#8-behavior-edge-cases)
9. [Hardware-side notes](#9-hardware-side-notes)
10. [Resolved decisions](#10-resolved-decisions)
11. [References](#11-references)

---

## 1. Goals

- **Authentic Hayes Smartmodem behavior** at the AT-command and
  result-code layer. Any 1980s comm program written for a
  Smartmodem 300/1200 should drive this modem unmodified.
- **Telnet BBSes as the "phone network."** `ATDT bbs.example.com`
  opens a TCP connection on port 23 and patches it through to the
  serial line. The user lands on a working BBS prompt.
- **Inbound calls supported.** A configured listen port lets a
  remote telnet client (another cpmemu, a real CP/M box via
  `tcpser`, or a human with PuTTY) call in. The modem emits
  `RING`, the comm program answers with `ATA` (or auto-answers
  per S0), and a session opens.
- **No CP/M-side driver work.** Configure a modem on an SIO-2
  channel in CPMEMU.CNF, run BYE or MEX, dial. That's it.
- **Plays nicely with the existing serial framework.** Drops in as
  one more option alongside `cmd:`, `tcp:`, `tcp-listen:`, `com:`,
  `file:` — same backend vtable, same card-side code paths, same
  CNF surface.

## 2. Non-goals

- **No real baud-rate emulation on the IP side.** The CP/M-side
  serial line still runs at whatever baud the SIO-2 is configured
  for; the *internet* side runs as fast as TCP allows and bytes
  queue at the UART. Existing SIO-2 TxRDY throttle keeps CP/M from
  drowning. Result codes report a fictional connect speed
  (`CONNECT 2400`) for software that parses it.
- **Only the S-registers and `AT&` commands that matter.** S0
  (auto-answer), S2 (escape character) and S12 (escape guard time)
  work; other S-registers store and read back a value but do
  nothing (S7 dial timeout, S11 DTMF duration and the like are
  meaningless on a virtual line). `AT&F` and `AT&V` work; no other
  `AT&` or `AT%` command does.
- **No fax, no compression, no error correction.** MNP, V.42, V.42bis
  — none of it. Telnet is an 8-bit clean pipe.
- **No dial pulse / DTMF distinction.** `ATDT` and `ATDP` do the
  same thing.
- **Carrier detect is the only modem-status line modelled.** It is
  reported on the SIO-2's DSR status bit and the 88-2SIO's DCD bit
  (see §3.4), and in the result codes. DTR, RTS and CTS are not
  modelled: dropping DTR does not hang up.

---

## 3. Architecture

```
 CP/M comm program        SIO-2 channel B          serial_modem backend
   (BYE, MEX, IMP)       (existing 8251 emu)       (new this phase)

   ┌────────────┐         ┌──────────────┐         ┌─────────────────┐
   │ writes AT  │ ──RS── │  UART rx/tx  │ ──byte→ │ command-mode    │
   │ command    │  bytes │              │         │ AT parser       │
   │            │         │              │         │       │         │
   │ reads      │ ←──── │              │ ←byte── │       ↓         │
   │ "OK\r\n"   │  bytes │              │         │ result codes    │
   └────────────┘         └──────────────┘         │       │         │
                                                    │       ↓ ATDT   │
                                                    │ data-mode       │
                                                    │ TCP socket ─────┼─→ telnet BBS
                                                    │       ↑         │
                                                    │ inbound listener┼─← remote dialer
                                                    │ (RING / ATA)    │
                                                    └─────────────────┘
```

The modem is a `serial_backend_t` whose `tx()` is fed by the SIO-2
channel and whose `rx()` feeds the SIO-2 back. It has two internal
states — **command mode** (the AT parser eats every byte and replies
with result codes) and **data mode** (every byte gets shoveled to/from
the open TCP socket, with the `+++` escape sequence watching). A
third sub-state of command mode — **ringing** — applies when an
inbound caller is on the listener but not yet answered.

### 3.1 Wiring in CNF

A modem is set as a channel's backend, in that card's section:

```
SIO2 = on
[SIO2]
CHB = modem:
```

A `modem:` URL with no parameters uses defaults (the default
phonebook, no listen port, default escape settings). Optional
parameters, comma-separated, keep the CNF idiom consistent with
`tcp:host:port`:

```
CHB = modem:phonebook=modem-phonebook.txt
CHB = modem:phonebook=phonebook.txt,connect-rate=9600
CHB = modem:phonebook=phonebook.txt,listen=2323
```

The shipped `comms` profile uses the second SIO-2 card instead
(`SIO2B = on`, `[SIO2B]`, `CHA = modem:listen=2323`): ports 22/23,
which QT-IMSAI expects.

`listen=PORT` enables inbound calling — the modem binds
`127.0.0.1:PORT` and accepts incoming TCP connections as
"someone calling." Omit it (or set `listen=0`) for outbound-only.
Localhost-only bind matches the project's posture for the other
TCP-server backends; a separate `listen-bind=ADDR` option can be
added later if anyone needs externally-reachable inbound.

Multiple modems on different channels are allowed (each is an
independent backend instance with independent sockets and AT
state). Two modems sharing a `listen=` port is rejected at config
parse time.

### 3.2 Backend lifecycle

`serial_modem_new(opts)` returns a `serial_backend_t *`. The factory
parses the URL options, allocates per-instance state, and returns
the vtable pointer. Memory is owned by the backend until shutdown.

The backend's `tick()` runs each CPU batch and:
- Drains the TCP socket into the rx ring (only in data mode),
  stripping IAC sequences along the way (see §7).
- Watches the escape-sequence guard timer.
- Detects far-end disconnect and queues `NO CARRIER\r\n` into the
  rx ring before flipping back to command mode.
- Polls the inbound listener (if `listen=` is set and the modem
  is idle): on accept, transitions to ringing state, queues a
  `RING\r\n` into the rx ring, and starts the ring-cadence timer.
- Drives the ring cadence: every ~4 seconds while ringing, queues
  another `RING\r\n`. After S0 rings (if S0 ≥ 1), auto-answers
  identically to `ATA`. Inbound caller that doesn't get answered
  within a reasonable timeout (~30 s) is dropped with TCP RST.

Same idle-hook discipline as `serial_tcp` — no blocking.

### 3.3 DNS

Existing `serial_tcp_new()` is dotted-quad IPv4 only. The modem
backend needs hostname resolution (BBSes are advertised by name).
This is the one piece of new transport code outside the modem
state machine itself: a small `resolve_host()` helper using
`getaddrinfo()`, **synchronous on `ATDT`** (a brief stall during
dial is authentic — real modems had handshake delays of several
seconds). A failed lookup emits `NO CARRIER\r\n` after a short
delay, same as a refused connection.

### 3.4 Carrier (DCD) signalling

Some comm software (notably MEX) checks DCD on the UART to detect
carrier loss instead of watching the byte stream for `NO CARRIER`.
The serial backend vtable gains an optional getter:

```c
/* Optional. 1 = carrier asserted (modem is connected to far end),
 * 0 = no carrier. NULL => SIO-2 treats DCD as always-on (current
 * behavior, preserves compatibility with cmd:/tcp:/com:/file:). */
int (*get_carrier)(serial_backend_t *b);
```

The modem backend implements it as `connected ? 1 : 0`. The SIO-2
8251 emulation reads it when reporting modem-status to the CPU.
All other backends leave it NULL and behave exactly as today.

---

## 4. AT command set (v1)

Commands are case-insensitive, terminated by CR (0x0D). The AT
parser accumulates bytes into a line buffer; LF is ignored,
backspace (0x08 or 0x7F) erases. An empty `AT\r` (just the prefix)
returns `OK`. Commands can be chained without separators on one
line: `ATE0Q0V1\r`.

| Command | Behavior |
|---|---|
| `AT` | No-op. Returns `OK`. |
| `ATD<dial-string>` | Dial. See §5. Tone vs. pulse (`ATDT` / `ATDP`) ignored, both behave as ATDT. |
| `ATA` | Answer an inbound caller. If the modem is in ringing state, accepts the inbound connection, switches to data mode, returns `CONNECT 2400`. If no caller is ringing, returns `NO CARRIER`. |
| `ATH` | Hang up. Closes the TCP connection if open (inbound or outbound). Returns `OK`. Has no effect in command mode with no connection (still `OK`). |
| `ATO` | Return online. If a connection is open, switches back to data mode. If not, `NO CARRIER`. |
| `ATZ` | Soft reset. Hangs up if connected, restores defaults (E1, Q0, V1, X1), forgets the dialed-number stack. Returns `OK`. |
| `ATE0` / `ATE1` | Command-mode echo off / on (E1 is default). Affects only the AT parser echoing typed bytes back to the DTE. |
| `ATQ0` / `ATQ1` | Result codes on / off (Q0 is default). When Q1, no result codes are emitted. |
| `ATV0` / `ATV1` | Numeric / verbose result codes (V1 verbose default). See table below. |
| `ATX0` ... `ATX4` | Result-code subset. We support X0 (basic: OK / CONNECT / RING / NO CARRIER / ERROR) and X1+ (adds CONNECT *speed* and BUSY / NO DIALTONE / NO ANSWER). Default X1. |
| `ATM0` / `ATM1` / `ATM2` / `ATM3` | Speaker control. Accepted and ignored. |
| `ATL0` ... `ATL3` | Speaker volume. Accepted and ignored. |
| `ATI` / `ATI0` | Identification. Returns the string `CPMEMU 1.0` followed by `OK`. (`ATI3` likewise; `ATIn` accepted, all return the same.) |
| `ATS<n>=<v>` / `ATS<n>?` | S-register read/write. Accepted, stored in a 256-entry table. Honored: **S0** (rings before auto-answer; 0 disables auto-answer), **S2** (escape character), **S12** (escape guard time). All others are read-back-what-you-wrote. |
| `AT&F` | Restore factory defaults. Same as ATZ but also clears stored S-registers. |
| `AT&V` | Display current settings. Prints a small summary block followed by `OK`. |
| anything else | `ERROR`. |

### 4.1 Result codes

Verbose (`V1`, default) and numeric (`V0`):

| Verbose | Numeric | When |
|---|---|---|
| `OK` | `0` | Command accepted. |
| `CONNECT` | `1` | Connection established (X0). |
| `RING` | `2` | Inbound caller present. Repeated at ~4 s cadence until `ATA` or timeout. |
| `NO CARRIER` | `3` | Far end disconnected, or dial failed after connect. |
| `ERROR` | `4` | Bad command. |
| `CONNECT 2400` (default) / `300` / `1200` / `9600` | `10` / `1` / `5` / `13` | Connection established (X1+). Speed is faked (see §2). Default is `CONNECT 2400`; configurable via the `connect-rate=` URL option. |
| `NO DIALTONE` | `6` | (Not emitted — there's no dialtone concept on TCP.) |
| `BUSY` | `7` | TCP `ECONNREFUSED` on dial. |
| `NO ANSWER` | `8` | DNS lookup failed, or connect timed out. |

Result codes are framed `\r\n<code>\r\n`. With Q1 they are suppressed.

### 4.2 Escape sequence

The `+++` escape per Hayes:
- Default escape character `+` (S2 = 43).
- Default guard time 1 second (S12 = 50, in 20ms units).
- In data mode, three escape characters in a row, with no other
  bytes either side for the guard time, switches to command mode
  *without* dropping the connection. `ATO` returns to data mode;
  `ATH` hangs up.
- The escape characters themselves are **not** sent over TCP.

This is the one bit of state machinery that real software actually
relies on (BYE's "exit to command mode" sequence, MEX's batch
hang-up). Worth getting right.

### 4.3 Worked example

```
DTE                                Modem
─────────────────────────────────  ──────────────────────
"AT\r"                       →
                              ←   "AT\r\nOK\r\n"        (ATE1, echo on)
"ATDT bbs.fozztexx.com\r"    →
                              ←   "ATDT bbs.fozztexx.com\r\n"
                              ←   (~1 s pause: DNS + TCP connect)
                              ←   "\r\nCONNECT 2400\r\n"
"\r"                          →   (forwarded to BBS)
                              ←   (BBS welcome banner streams in)
... session ...
"+++"                        →    (consumed; not forwarded; guard timer arms)
                              ←   (after 1 s guard: "\r\nOK\r\n", command mode)
"ATH\r"                       →
                              ←   "ATH\r\nOK\r\n"  (TCP closed)
```

---

## 5. Dial-string syntax

`ATD` accepts four forms:

1. **Hostname or `host:port`** — `ATDT bbs.fozztexx.com`,
   `ATDT bbs.fozztexx.com:23`, `ATDT 192.168.1.10:2323`. Default
   port is 23 (telnet). Recognized by the presence of `.` or `:`.
2. **`telnet://` URL** — `ATDT telnet://bbs.fozztexx.com:2323`.
   Same parse as form 1, just tolerant of the prefix.
3. **All-digits string → phonebook digit lookup** — `ATDT 5551212`
   means "look up the entry whose digits column is `5551212` in
   the phonebook." See §6. If no match, emits `NO ANSWER`.
4. **Alphanumeric → phonebook name lookup** — `ATDT heatwave`
   matches case-insensitively against the phonebook's name column.
   Recognized as form 4 when the string contains no `.` or `:`
   *and* is not all digits. If no match, emits `NO ANSWER`. This
   is the most ergonomic form for human dialing; period software
   that only knows digit strings still uses form 3.

Whitespace, dashes, parentheses, and commas inside the dial string
are stripped before parsing (`ATDT 1-555-555-1212` and
`ATDT (555) 555,1212` both reduce to `15555551212` for phonebook
lookup). The trailing modifier characters Hayes defined (`W` = wait
for dialtone, `,` = pause, `;` = return to command after dial,
`@` = wait for silence) are all stripped without effect, *except*
`;` which behaves as documented (dial succeeds, but stays in
command mode instead of switching to data — useful for scripted
batch dialers that want to dial and then send AT setup before
going online).

Mode letter (`T`/`P`) is allowed and ignored — both behave as tone.

The dial-string parser does **not** support the Hayes modifier
`R` (reverse mode), `S=n` (call-back-stored-number), or DTMF tone
generation.

---

## 6. Phonebook

A plain-text file mapping fake phone numbers and friendly names to
host:port targets, so that both period dialer software (digits-only)
and humans (names) can reach modern BBSes.

Default: `modem-phonebook.txt` in the folder cpmemu runs in, which
is normally the one holding `cpmemu.exe` (the package ships one
there). Override per-backend with the `phonebook=PATH` URL option;
a relative `PATH` is also taken from that folder. Absent file is fine — the modem
boots, but phonebook-form dial strings will get `NO ANSWER` until
you populate it.

Format — three whitespace-separated columns per entry,
`#`-prefixed comments allowed, blank lines ignored:

```
# digits         host[:port]                  name             # comment
5551212          bbs.fozztexx.com             fozztexx         # Foz's BBS
5551313          heatwave.ddns.net:9640       heatwave         # Heatwave!
5551414          particlesbbs.dyndns.org:6400 particles        # Particles
5551515          a80sappleiibbs.ddns.net:6502 apple2           # 80s Apple II BBS
5551616          blackflag.acid.org           blackflag        # Black Flag / ACiD
5551717          dura-bbs.net:6359            dura             # Dura-BBS
5551818          cavebbs.homeip.net           cave             # Cave BBS
```

Column rules:
- **digits** — the form-3 lookup key. Whitespace and punctuation
  are stripped from the dial input before matching, so
  `ATDT 1-555-555-1212` and `ATDT (555) 555,1212` both reduce
  to `15555551212`. Exact-string match against the digits column.
- **host[:port]** — the destination. Default port 23 if `:port`
  is omitted. May be a hostname or a dotted-quad address.
- **name** — the form-4 lookup key. Case-insensitive,
  whitespace-trimmed exact match. Single token per entry (no
  spaces inside a name); use a dash or underscore if you want
  a multi-word identifier.
- Trailing `#` introduces a comment, ignored by the parser.

A sample phonebook ships in the repo (`modem-phonebook.txt`)
seeded with the verified-working BBSes above so the day-one
dial-this-and-it-works experience is real.

---

## 7. Telnet protocol handling

Many BBSes negotiate telnet options on connect. A pure raw-TCP
passthrough mostly works but leaves IAC bytes (0xFF) embedded in
the stream, which corrupts ANSI display and confuses CP/M-side
terminal emulators. The modem does **minimal-correct** telnet:

- **Filter incoming IAC sequences** (0xFF + verb + option triples,
  plus IAC-IAC literal-FF, plus IAC SB ... IAC SE subnegotiation
  blocks). They never reach the SIO-2 rx ring.
- **Respond to negotiation:**
  - `WILL ECHO` (server) → reply `DO ECHO`.
  - `WILL SUPPRESS-GO-AHEAD` → reply `DO SUPPRESS-GO-AHEAD`.
  - `DO BINARY` / `WILL BINARY` → reply matching `WILL` / `DO`.
  - `DO ECHO` (server asking us to echo) → reply `WONT ECHO`
    (the CP/M comm program handles echo).
  - Any other `DO`/`DONT`/`WILL`/`WONT` → reply `WONT` / `DONT`
    respectively. (Standard "decline everything else" posture.)
- **Outbound:** if the user types a literal 0xFF byte, double it
  (`0xFF 0xFF`) per RFC 854. Otherwise pass through unchanged.

This level is enough for every BBS we expect to dial. NAWS,
terminal-type, environment, new-environ — all declined; CP/M comm
software has no idea what to do with them anyway.

The IAC filter runs in `tick()` on the rx pump, not in `rx()`
itself, so the SIO-2 always sees a clean byte stream.

---

## 8. Behavior edge cases

| Situation | What happens |
|---|---|
| `ATDT` with no argument | `NO ANSWER`. |
| `ATDT host` for an unresolvable hostname | After getaddrinfo fails, `NO ANSWER`. |
| `ATDT host` where TCP connect is refused (`ECONNREFUSED`) | `BUSY`. |
| `ATDT host` where TCP connect times out | `NO ANSWER` after the connect timeout (default 30 s, hard-coded for v1). |
| Already connected, user sends another `ATDT` | Modem must be in command mode to receive AT at all. From command mode while connected: hangs up the existing connection silently, then dials. (Matches Smartmodem behavior.) |
| Inbound TCP connection arrives while the modem is idle | Listener accepts. Modem enters ringing state, queues `RING\r\n`, repeats every 4 s. If S0 ≥ 1, auto-answers after S0 rings (`CONNECT 2400`, switch to data mode). If S0 = 0, waits for `ATA`. |
| `ATA` with no caller present | `NO CARRIER`. |
| Inbound caller hangs up before being answered | Listener detects EOF, modem leaves ringing state, returns to plain command mode. No result code (no `NO CARRIER` — there was no carrier to lose). |
| Inbound ringing call exceeds answer timeout (~30 s) | Modem closes the inbound socket with RST, returns to plain command mode. |
| Second inbound TCP connection arrives while a session is active | Accepted-and-immediately-closed. The user-visible behavior is "the line is busy"; from the caller's TCP stack it shows as connection-then-EOF. Real modems can only hold one call. |
| `+++` typed as part of legitimate data | If the guard time is honored on either side, no escape. If a fast typist or a pasted block hits exactly three `+` with quiet either side, escape happens — same false-positive surface a real modem has. |
| Far end closes TCP mid-session | rx pump sees EOF; modem queues `\r\nNO CARRIER\r\n` into the SIO-2 rx ring, drops to command mode. |
| User asserts DTR drop (not modeled) | No-op for v1. |
| `AT` command longer than the line buffer (e.g. 256 bytes) | Returns `ERROR` and resets the line buffer. |
| `cpu.pause` from monitor / control protocol | Modem state is part of the emulator; pausing the CPU pauses the AT parser, but the TCP socket keeps draining (rx pump runs in `tick()`, not on CPU). On resume, queued bytes flow through. This is the right behavior — pausing should not drop a live connection. |
| `MON> RESET` (S-100 RESET) | `serial_modem.reset()` hangs up if connected, restores defaults (same as `ATZ` + `AT&F`). The phonebook is reloaded fresh from disk (cheap, and lets the user edit it without restarting cpmemu). |
| cpmemu is restarted | Connection drops. CP/M comm program will see NO CARRIER (or, more likely, the SIO-2 going silent — the comm program redials). |
| Modem assigned to two SIO-2 channels (or one channel of each card) | Two independent modems, two independent TCP sockets, two independent AT states. They don't share phonebook caches — each parses on first dial. (Cheap; phonebook is small.) |

---

## 9. Hardware-side notes

A real-world equivalent of this card would be a Hayes Smartmodem
(or compatible — Practical Peripherals 1200, US Robotics
Sportster, Anchor Volksmodem) plugged into the IMSAI's SIO-2
channel B, with the phone line replaced by a modern serial-to-IP
gateway like:

- A Lantronix UDS / XPort device, configured for telnet-out mode.
- A FreeBSD / Linux box running `mgetty` or a Hayes-AT emulator
  daemon like `tcpser` (which is, effectively, what we're
  implementing).
- The DREAMS / RetroBattlestations TCP-to-modem bridge.

The emulator's contract matches what the comm software sees from
any of those: a UART speaks RS-232; on the other side, an
AT-command interpreter; on the other side of *that*, an IP
network. We are not emulating the modem's internal DSP, modulation,
training tones, or compression — none of which the CP/M-side ever
saw anyway. The Smartmodem's CPU, ROM, and AT firmware are what
we emulate, and that's what the software is written against.

The fictional `CONNECT 2400` is the equivalent of saying "the
modem's V.22bis modulation locked at 2400 baud." Software that
parses it (autobaud detection, auto-config of half-duplex
behavior, banner timing) gets a plausible answer. We could pick
1200 instead and most period software wouldn't notice.

---

## 10. Resolved decisions

All five questions raised during the design spike have been
settled (2026-04-28). Recorded here for traceability:

1. **Sample phonebook entries.** Use the verified-up BBSes listed
   in §6: fozztexx, heatwave (`heatwave.ddns.net:9640`),
   particles (`particlesbbs.dyndns.org:6400`), apple2
   (`a80sappleiibbs.ddns.net:6502`), blackflag
   (`blackflag.acid.org`), dura (`dura-bbs.net:6359`), cave
   (`cavebbs.homeip.net`). Re-verify before each release; BBSes
   come and go.

2. **Connect-speed default — `CONNECT 2400`.** Plausible middle
   for the 1980-86 software corpus. Override per-instance via
   `connect-rate=` URL option (`300`, `1200`, `2400`, `9600`).

3. **Inbound calling in v1.** Yes. `listen=PORT` URL option opens
   a localhost TCP listener. `ATA`, `RING`, S0 honored. Edge cases
   (second caller while connected, answer timeout, hangup before
   answer) are spec'd in §8.

4. **DCD signalling.** Yes. Add an optional `get_carrier()`
   callback to `serial_backend_t` (NULL = always-on, preserves
   current behavior of all other backends). Modem implements it;
   SIO-2 8251 emulation reads it for modem-status reporting.

5. **Phonebook format — three columns.** `digits  host[:port]
   name`. Form 4 of the dial-string syntax (alphanumeric →
   name lookup) consumes the new column. See §5 and §6.

---

## 11. References

- Hayes Smartmodem 1200 user manual:
  <https://archive.org/details/Hayes_Smartmodem_1200_Users_Manual>
- AT command set summary (USR Sportster, similar enough):
  <https://www.usr.com/en/products/sportster-courier-modems/>
- RFC 854 — Telnet Protocol Specification.
- RFC 855 — Telnet Option Specifications.
- RFC 857 — Telnet Echo Option.
- RFC 858 — Telnet Suppress Go Ahead.
- RFC 856 — Telnet Binary Transmission.
- `tcpser` reference implementation (open-source AT-to-TCP
  bridge): <https://github.com/go4retro/tcpser>
- Telnet BBS Guide (curated list of running telnet BBSes):
  <https://www.telnetbbsguide.com/>
- Project precedent: `serial_tcp.c` (non-blocking TCP backend
  pattern), `SOUND_CARD.md` (spec format).
- Roadmap entry: `PLAN.md` § Phase 4 (in the source tree).

---

## 12. Implementation history

All six implementation steps shipped. In order:

1. **Step 1** — `serial_modem.{c,h}` skeleton: AT command parser
   (E/Q/V/X/M/L/Z/H/O/A/I/S/&F/&V), result codes, S-register table,
   DTE output ring; `get_carrier()` callback on `serial_backend_t`
   (NULL on cmd/tcp/com/file backends; reflected on SIO-2 DSR bit
   and 88-2SIO DCD bit). CNF wires the `modem:` URL prefix.
2. **Step 2** — Outbound dial: `AF_UNSPEC` getaddrinfo, non-blocking
   TCP connect with idle-hook spin, `CONNECT/BUSY/NO ANSWER` result
   codes, `+++` escape with S2/S12 guard timing, `ATH`/`ATO`,
   far-end-EOF emits `NO CARRIER`. Dial-string forms 1-2 (host,
   `host:port`, `telnet://` prefix). Verified against
   `bbs.fozztexx.com`.
3. **Step 3** — Telnet IAC filter on the rx pump. Whitelist accepts
   BINARY (both directions), WILL ECHO, WILL SGA; declines
   everything else. Outbound 0xFF doubled per RFC 854. Verified
   ANSI is clean against multiple live BBSes.
4. **Step 4** — Inbound listener (`listen=PORT` URL option). Binds
   `127.0.0.1:PORT` with `SO_REUSEADDR`. New `MM_RINGING` state
   emits `RING\r\n` at 4s cadence. `ATA` answers manually; `S0=N`
   auto-answers after N rings. Edge cases all covered:
   caller-hangup-before-answer reverts silently, second-caller-
   while-busy is accepted-and-immediately-closed,
   answer-timeout (30s) drops the call.
5. **Step 5** — Phonebook (3-column whitespace-separated text:
   digits, `host[:port]`, name). Default `modem-phonebook.txt`,
   override with `phonebook=PATH`. Sample ships seven verified
   BBSes. Hayes phone-modifier stripping (`W`/`@`/`,`) scoped to
   the digit-form lookup path so hostnames containing `w` (e.g.
   `heatwave.ddns.net`) aren't corrupted. Reloads on S-100 RESET.
6. **Step 6** — Docs/polish: this implementation history, status
   header, `MON> MODEM` monitor command for live introspection
   (one line per modem instance: mode, listen port, peer,
   S0, phonebook size, DTE queue depth), CPMEMU.CNF documentation
   for the `modem:` form and the `listen=` example, em-dash
   cleanup in stderr strings (CP437 console code page), and the
   `mcp-bridge/src/bridge.py` backslash-escape interpreter so AT
   commands can be driven from Claude Code.

End-to-end verified via QTERM v4.3e on the comms disk.
