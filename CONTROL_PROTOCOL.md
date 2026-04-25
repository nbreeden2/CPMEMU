# CPMEMU Control Protocol — Design Specification

*Status: draft for discussion. Nothing is built from this yet.*

This document specifies a programmatic control interface for the
`cpmemu` emulator. The interface is designed to be driven by scripts,
test harnesses, and — most immediately — an MCP bridge that lets
Claude work with the emulator as a first-class collaborator rather
than through pipe-stdin contortions.

---

## Contents

1. [Goals](#1-goals)
2. [Non-goals](#2-non-goals)
3. [Architecture](#3-architecture)
4. [Wire protocol](#4-wire-protocol)
5. [Connection lifecycle](#5-connection-lifecycle)
6. [API reference](#6-api-reference)
   1. [monitor.*](#61-monitor)
   2. [cpu.*](#62-cpu)
   3. [memory.*](#63-memory)
   4. [bp.*](#64-bp)
   5. [disk.*](#65-disk)
   6. [console.*](#66-console)
   7. [dazzler.*](#67-dazzler)
   8. [card.*](#68-card)
   9. [speed.* / trace.*](#69-speed-and-trace)
   10. [emulator.*](#610-emulator)
   11. [events.*](#611-events)
7. [Events reference](#7-events-reference)
8. [Error codes](#8-error-codes)
9. [Example sessions](#9-example-sessions)
10. [Security and access](#10-security-and-access)
11. [Implementation notes](#11-implementation-notes)
12. [Versioning](#12-versioning)
13. [Open questions](#13-open-questions)

---

## 1. Goals

- **Structured access to the emulator** — every monitor command and
  more, in a form that a program can call and parse without scraping
  terminal text.
- **Async events** — clients can subscribe to CPU stops, console
  output, framebuffer changes, etc., without polling.
- **Coexist with the interactive monitor** — a human at the CMD
  window and a program on the control port can both be active; each
  sees the other's effects (neither is locked out).
- **Enable high-level workflows** — "compile this source, run the
  resulting .COM, capture output" becomes a single tool call for
  higher layers (MCP bridge, test scripts).
- **Local-machine only** — this is a developer/debug interface, not
  a production RPC surface. No auth, localhost-only bind.

## 2. Non-goals

- **Not a remote API.** No TLS, no authentication, no network exposure.
- **Not multi-client.** One active connection at a time. Second
  client gets a connection refused.
- **Not a replacement for the monitor.** The interactive `MON>`
  prompt stays. Control protocol is a peer, not a replacement.
- **Not for high-bandwidth streams** (DAZZLER frames, audio). Those
  have their own purpose-built sockets. Control protocol is for
  commands and modest-rate events.
- **Not backwards-compatible with anything pre-existing.** We are
  defining this from scratch; no obligation to match Z80pack or
  similar tools' control layers.

---

## 3. Architecture

```
 MCP client (Claude / scripts / tests)
         │
         │ MCP (stdio JSON-RPC)
         ▼
  ┌──────────────────┐
  │  mcp-bridge      │   separate program, sibling to dazzler-display
  │  (node/python)   │
  └────────┬─────────┘
           │
           │ Control Protocol (TCP JSON-RPC, localhost:13760)
           ▼
  ┌──────────────────┐         ┌──────────────────┐
  │     cpmemu       │───TCP──▶│    fdcServer     │   (existing)
  │                  │         └──────────────────┘
  │   ┌──────────┐   │
  │   │ monitor  │   │
  │   │  (human) │   │
  │   └──────────┘   │         ┌──────────────────┐
  │                  │───TCP──▶│  dazzler-display │   (existing)
  └──────────────────┘         └──────────────────┘
```

The control protocol is a new TCP listener inside `cpmemu.exe` at
port **13760** (configurable via `CONTROL_PORT` CNF entry). It is
independent of the other sockets (fdcServer client, DAZZLER display
client, future sound card client).

The `mcp-bridge` program is a separate concern. It consumes this
protocol as one of many possible clients. Nothing in this spec
constrains the bridge implementation; it could be Node.js, Python,
Rust, or a shell script around `nc`.

### Why a separate bridge?

- MCP servers are traditionally launched by the MCP client (Claude
  Code in our case) via stdio. cpmemu.exe is launched by the user
  and runs independently. Coupling them would be awkward.
- Keeping cpmemu.exe MCP-agnostic means the same control protocol
  can drive test harnesses, CLI tools, headless runs in CI, etc.
- Easier to iterate on the bridge (add new tools, change MCP
  surface) without rebuilding cpmemu.

---

## 4. Wire protocol

- **Transport:** TCP, IPv4 loopback, port 13760 (configurable).
- **Framing:** newline-delimited JSON (ndjson). Each message is one
  JSON value terminated by `\n`. UTF-8. No length prefix.
- **Encoding:** JSON-RPC 2.0. Standard request/response/notification
  envelope.
- **Byte data:** lowercase hex strings, no spaces, no `0x` prefix.
  Example: `"3e423cc9"`. 2× overhead vs base64 but trivial to read
  and debug with `nc` or netcat.
- **Integers:** bare JSON numbers. Hex integers are accepted as
  strings prefixed with `0x` where the caller finds it more natural
  (e.g. address fields). The server returns integers as numbers.
- **Encoding of addresses/bytes:** addresses are integers 0..65535.
  Byte values are integers 0..255. Arrays of bytes are hex strings
  as above (more compact than a JSON array of numbers for large
  regions).

### Request

```json
{ "jsonrpc": "2.0", "id": 42, "method": "cpu.state", "params": {} }
```

### Response (success)

```json
{ "jsonrpc": "2.0", "id": 42, "result": { "pc": 256, "sp": 65535 } }
```

### Response (error)

```json
{ "jsonrpc": "2.0", "id": 42, "error": {
    "code": -32602, "message": "invalid params",
    "data": { "field": "addr", "reason": "out of range" } } }
```

### Notification (no reply expected)

```json
{ "jsonrpc": "2.0", "method": "cpu.stopped", "params": {
    "reason": "halt", "pc": 259, "cycles": 4817 } }
```

Notifications flow **server → client only** (events). Clients never
send notifications.

---

## 5. Connection lifecycle

1. Server listens on 127.0.0.1:13760.
2. Client connects. If another client is already connected, server
   closes the new connection immediately (no data).
3. Server sends a `hello` notification with version/capabilities:

   ```json
   { "jsonrpc": "2.0", "method": "hello", "params": {
       "protocol": 1, "emulator_version": "cpmemu-0.3",
       "capabilities": ["monitor","cpu","memory","bp","disk",
                        "console","dazzler","events"] } }
   ```

4. Client sends requests. Server responds synchronously to each.
5. If client subscribes to events via `events.subscribe`, server
   starts emitting notifications on the relevant topics.
6. Either side closes the TCP connection at any time. Server
   unsubscribes and returns to listening; client must handle server
   close gracefully.

### Reconnection

If the client connection drops while the CPU is running, the CPU
keeps running. Subsequent reconnects can re-subscribe to events.
Any events emitted during the disconnect window are lost (no buffer).

### Interactive monitor coexistence

Both can be active simultaneously. They see the same underlying
emulator state: if the human sets a breakpoint via `B 0100`, a
control-protocol `bp.list` reflects it. If a control client calls
`cpu.pause`, the monitor prompt appears with "Z80 STOPPED" on the
human's screen. Neither locks the other out.

---

## 6. API reference

All parameter and result types documented inline. Unless otherwise
noted, results omit error cases — on error the server returns a
standard JSON-RPC error response rather than the documented `result`
shape.

### 6.1 `monitor.*`

#### `monitor.execute`

Runs an arbitrary monitor command and returns its captured output.
Fallback for operations not yet exposed as structured methods.

**Params:** `{ "command": "<monitor command>" }`
**Result:** `{ "output": "<string>" }` — text the monitor would have
printed (with CRLF line endings preserved).

```json
// → { "id": 1, "method": "monitor.execute", "params": { "command": "X" } }
// ← { "id": 1, "result": { "output":
//      "PC=0000 SP=FFFF  A=00 F=00(--------)  BC=0000 DE=0000 HL=0000\r\n..." } }
```

### 6.2 `cpu.*`

#### `cpu.state`

Returns the full CPU register file.

**Params:** `{}`
**Result:**
```json
{
  "pc": 256, "sp": 65535,
  "a": 0, "f": 0, "flags": "--------",
  "bc": 0, "de": 0, "hl": 0, "ix": 0, "iy": 0,
  "af_": 0, "bc_": 0, "de_": 0, "hl_": 0,
  "i": 0, "r": 3,
  "im": 0, "iff1": 0, "iff2": 0,
  "halted": false,
  "cycles": 4817
}
```

Primed and shadow registers are separate fields. `flags` is the
8-character decoded string (`SZ5H3PNC` with `-` for clear).

#### `cpu.set_register`

Sets one register. Byte registers must be 0..255, IM 0..2,
IFF1/IFF2 0..1, word registers 0..65535.

**Params:** `{ "name": "HL", "value": 4660 }`
**Result:** `{}`

Register names are case-insensitive and match the monitor's `X`
table exactly: `A F B C D E H L I R AF BC DE HL IX IY SP PC IM IFF1
IFF2 A' F' B' ... HL'`.

#### `cpu.step`

Execute one or more instructions. Breakpoints are ignored (matches
the `T` command's convention — stepping always progresses).

**Params:** `{ "n": 1 }` (default 1)
**Result:**
```json
{
  "executed": 1,
  "pc": 258, "cycles": 4824, "halted": false,
  "last_instruction": {
    "addr": 256, "bytes": "3e42", "mnemonic": "LD A,42"
  }
}
```

If `n > 1`, `last_instruction` describes the *final* instruction
executed. Stops early on halt; `executed` reflects actual count.

#### `cpu.run`

Starts continuous execution. Returns immediately with `running:
true`. Execution proceeds until one of:
- a breakpoint is hit
- the CPU halts
- the client calls `cpu.pause`
- the optional `timeout_ms` elapses

A `cpu.stopped` event is sent when execution stops (if the client
is subscribed).

**Params:** `{ "pc": 63488, "timeout_ms": 5000 }` (both optional;
`pc` defaults to current PC; no timeout if omitted)
**Result:** `{ "running": true, "started_at_pc": 63488 }`

If the CPU is already running when `cpu.run` is called, returns an
error (`-32010`, "already running").

#### `cpu.pause`

Stops a running CPU at the next instruction boundary.

**Params:** `{}`
**Result:** `{ "pc": 63520, "cycles": 8431 }`

If the CPU isn't running, returns an error (`-32011`, "not running").

#### `cpu.reset`

System reset — CPU reset + broadcast to all cards. Equivalent to
the monitor's `R` command but returns before continuing execution.

**Params:** `{}`
**Result:** `{ "pc": 0 }`

### 6.3 `memory.*`

#### `memory.read`

**Params:** `{ "addr": 256, "len": 16 }` — len max 65536.
**Result:** `{ "addr": 256, "bytes": "3e423ccd..." }`

#### `memory.write`

**Params:** `{ "addr": 256, "bytes": "3e423cc9" }`
**Result:** `{ "written": 4, "skipped": 0 }`
— `skipped` counts bytes dropped due to ROM or write-protect.

#### `memory.fill`

**Params:** `{ "start": 256, "end": 511, "value": 0 }`
**Result:** `{ "bytes": 256, "skipped": 0 }`

#### `memory.search`

**Params:** `{ "start": 0, "end": 65535, "pattern": "cd1ef9" }`
**Result:** `{ "matches": [62020, 63905] }`

Pattern is a hex string 1..64 bytes long.

#### `memory.map`

Returns which address ranges are marked ROM, protected, or watched.

**Params:** `{}`
**Result:**
```json
{
  "rom":       [{ "start": 63488, "end": 65243 }],
  "protected": [{ "start": 1024,  "end": 2047 }],
  "watched":   [{ "start": 61440, "end": 63487, "card": "DAZZLER" }]
}
```

### 6.4 `bp.*`

#### `bp.set` / `bp.clear` / `bp.list`

**`bp.set`** — params `{ "addr": 0x0102 }`, result `{}`
**`bp.clear`** — params `{ "addr": 0x0102 }` or `{}` for all, result `{ "cleared": N }`
**`bp.list`** — result `{ "breakpoints": [0x0102, 0xF800] }`

### 6.5 `disk.*`

#### `disk.disks_root`  *(implemented)*

**Params:** `{}`
**Result:** `{ "path": "C:\\path\\to\\disks" }`

Returns the absolute host path of the `.unpacked` disk-image tree
that the running fdcServer is using. Set from `DISKS_ROOT` in
`CPMEMU.CNF` (default: `<exe_dir>\disks`).

The bridge uses this to write source files (.MAC, .C, .SUB, etc.)
directly into the right CP/M user-area folder on the host
filesystem. fdcServer detects the change automatically and
re-stats the disk; a `^C` at the CP/M prompt forces an immediate
directory refresh on the CP/M side. **No FIF round-trip, no CPU
pause** — this is a deliberate divergence from earlier drafts of
this section that proxied writes through fdcServer.

#### Planned verbs *(not implemented)*

The following were sketched in earlier drafts. They may still be
useful for binary writes, hot-swap, etc. — but for now the
host-filesystem-direct model above covers the source-edit
workflow without server-side support.

- `disk.list { drive }` — directory listing
- `disk.read_file { drive, filename }` — read into hex
- `disk.write_file { drive, filename, bytes }` — write from hex
- `disk.delete { drive, filename }`
- `disk.mount { drive, path }` — hot-swap an image

If/when these land, error code `-32020` ("fdc unavailable") is
reserved for the case where fdcServer can't be reached.

### 6.6 `console.*`

#### `console.input`

Injects bytes into the SIO card's RX queue — as if the user typed
them at the console keyboard.

**Params:** `{ "bytes": "44 49 52 0d" }` (DIR + CR)
**Result:** `{}`

Note: human-readable "DIR\r" maps to a 4-byte hex string. A helper
convenience method `console.input_text("DIR\r\n")` could be added
in the bridge rather than here (keeping this spec byte-accurate).

#### `console.output` (event topic, not a method)

Emitted when the CP/M program writes a byte to the console.
Subscribe via `events.subscribe({"topics":["console.output"]})`.

```json
{ "method": "console.output", "params": { "bytes": "0a41 3e" } }
// "\nA>" — byte 0A (LF), 41 (A), 3E (>)
```

### 6.7 `dazzler.*`

#### `dazzler.state`

Current DAZZLER card state plus its framebuffer.

**Params:** `{}`
**Result:**
```json
{
  "enabled": true, "mode": 63, "fbbase": 61440,
  "framebuffer": "<hex, 2048 bytes>",
  "display_connected": true
}
```

Useful for programmatic screenshot / visual regression testing —
e.g., snapshot the framebuffer after running a known program,
compare to a reference image.

#### `dazzler.frame` (event, not method)

Emitted each time a frame is sent to the display. Payload matches
`dazzler.state`. Subscribe to enable.

### 6.8 `card.*`

#### `card.list`

Enumerate the S-100 card registry.

**Params:** `{}`
**Result:**
```json
{ "cards": [
    { "name": "SIO",     "ports": [2,3,4,5,0x22,0x23,0x24,0x25] },
    { "name": "FIF",     "ports": [0xFD] },
    { "name": "CP-A",    "ports": [0xFF] },
    { "name": "DAZZLER", "ports": [0x0E, 0x0F] }
  ] }
```

#### `card.status`

Card-specific status. Generic fallback returns `{}`.

**Params:** `{ "name": "DAZZLER" }`
**Result:** implementation-defined per card.

### 6.9 `speed` and `trace`

#### `speed.get` / `speed.set`

**`speed.get`** — result `{ "mhz": 2 }` (0 = unlimited)
**`speed.set`** — params `{ "mhz": 4 }`, result `{}`

#### `trace.start` / `trace.stop` / `trace.status`

**`trace.start`** — params `{ "path": "session.log" }`, result `{}`
**`trace.stop`**  — params `{}`, result `{}`
**`trace.status`** — result `{ "active": true, "path": "session.log" }`

### 6.10 `emulator.*`

#### `emulator.version`

**Params:** `{}`
**Result:**
```json
{ "emulator": "cpmemu", "version": "0.3",
  "protocol": 1, "capabilities": [...] }
```

#### `emulator.shutdown`

Requests clean shutdown. Server sends success response, closes the
control connection, then exits the emulator (same as monitor `Q`).

**Params:** `{}`
**Result:** `{}` (before close)

### 6.11 `events.*`

#### `events.subscribe`

**Params:** `{ "topics": ["cpu.stopped", "console.output"] }`
**Result:** `{ "subscribed": ["cpu.stopped","console.output"] }`

#### `events.unsubscribe`

**Params:** `{ "topics": ["cpu.stopped"] }`
**Result:** `{ "subscribed": ["console.output"] }`

Calling `events.subscribe` multiple times is additive.

---

## 7. Events reference

All events are JSON-RPC notifications — no `id`, no reply.

| Topic | Params | Emitted when |
|---|---|---|
| `hello` | `{ protocol, emulator_version, capabilities }` | Server → client on accept |
| `cpu.stopped` | `{ reason, pc, cycles }` | CPU halts, hits BP, timeout fires, pause requested |
| `cpu.breakpoint` | `{ addr, pc, cycles }` | Breakpoint hit (subset of cpu.stopped) |
| `console.output` | `{ bytes }` | CP/M writes to SIO TX (batched per ~10ms) |
| `dazzler.frame` | `{ enabled, mode, fbbase, framebuffer }` | DAZZLER sends frame to its display |
| `card.reset` | `{ name }` | System reset completes |
| `emulator.shutdown` | `{}` | Final notification before close |

Events fire regardless of whether the cause was a human at the
monitor or another control-protocol caller. If a human types `R` in
the monitor, a subscribed control client sees `card.reset` events
for every registered card.

### Event buffering

Server buffers at most **256 events** per topic per connection. If
the client is slow and the buffer fills, oldest events for that
topic are dropped. A single `{ method: "events.dropped", params: {
"topic": "x", "count": N } }` notification is emitted per topic
after a drop to signal loss.

---

## 8. Error codes

JSON-RPC 2.0 standard:

| Code | Meaning |
|------|---------|
| -32700 | Parse error |
| -32600 | Invalid Request |
| -32601 | Method not found |
| -32602 | Invalid params |
| -32603 | Internal error |

CPMEMU-specific (-32000 range):

| Code | Meaning |
|------|---------|
| -32000 | Generic emulator error |
| -32010 | CPU already running |
| -32011 | CPU not running |
| -32012 | Invalid memory range |
| -32013 | Memory write refused (all bytes in ROM/protect) |
| -32020 | fdcServer unavailable |
| -32021 | Disk file not found |
| -32022 | Disk image error |
| -32030 | Card not found |
| -32040 | Feature not implemented yet |

All errors include a human-readable `message`. Some include a `data`
object with machine-parseable context.

---

## 9. Example sessions

### 9.1 Register dump + two-step

```json
→ { "jsonrpc":"2.0","id":1,"method":"cpu.state" }
← { "jsonrpc":"2.0","id":1,"result":{"pc":0,"sp":65535,"a":0, ... } }

→ { "jsonrpc":"2.0","id":2,"method":"memory.write",
      "params":{"addr":256,"bytes":"3e423cc9"} }
← { "jsonrpc":"2.0","id":2,"result":{"written":4,"skipped":0} }

→ { "jsonrpc":"2.0","id":3,"method":"cpu.set_register",
      "params":{"name":"PC","value":256} }
← { "jsonrpc":"2.0","id":3,"result":{} }

→ { "jsonrpc":"2.0","id":4,"method":"cpu.step","params":{"n":2} }
← { "jsonrpc":"2.0","id":4,"result":{
      "executed":2,"pc":259,"cycles":11,"halted":false,
      "last_instruction":{"addr":258,"bytes":"3c","mnemonic":"INC A"} } }
```

### 9.2 Set breakpoint, run, wait for stop

```json
→ { "id":1,"method":"events.subscribe","params":{"topics":["cpu.stopped"]} }
← { "id":1,"result":{"subscribed":["cpu.stopped"]} }

→ { "id":2,"method":"bp.set","params":{"addr":0xF800} }
← { "id":2,"result":{} }

→ { "id":3,"method":"cpu.run","params":{"pc":0}  }
← { "id":3,"result":{"running":true,"started_at_pc":0} }

(… time passes; CPU executes 0 NOP NOP NOP until it reaches F800 …)

← { "method":"cpu.stopped","params":{
      "reason":"breakpoint","pc":0xF800,"cycles":1572863 } }
```

### 9.3 Compile + run workflow (at the bridge level, uses several methods)

```text
bridge.compile_m80(source_bytes) is implemented as:

  1. disk.write_file(A:, "TEMP.MAC", source_bytes)
  2. console.input("M80 =TEMP\r\n")
  3. Wait for console.output matching "A>" (CP/M prompt returned)
  4. disk.read_file(A:, "TEMP.REL") → bytes to caller
  5. disk.delete(A:, "TEMP.MAC")
  6. disk.delete(A:, "TEMP.REL")

bridge.run_com_and_capture(drive, name, stdin_text, timeout_ms):

  1. console.subscribe
  2. console.input(f"{drive}:\r\n{name}\r\n")
  3. If stdin_text: console.input(stdin_text)
  4. Accumulate console.output events until "A>" or timeout
  5. Return captured output
```

None of these compound operations are part of this spec — they
live in the bridge. The protocol only provides primitives; the
bridge composes workflows.

### 9.4 Framebuffer snapshot

```json
→ { "id":1,"method":"dazzler.state" }
← { "id":1,"result":{
      "enabled":true,"mode":63,"fbbase":61440,
      "framebuffer":"<4096 hex chars>",
      "display_connected":true } }
```

Bridge-side: decode framebuffer via DAZZLER's quadrant layout, save
as PNG, attach as tool result.

---

## 10. Security and access

- **Bind address:** 127.0.0.1 only. No listen on 0.0.0.0 without
  an explicit `CONTROL_BIND` CNF key. The emulator refuses non-
  loopback binds unless that key is present — guards against
  accidental exposure.
- **Auth:** none. Anyone with local process access can use this.
  Same threat model as the existing FIF port.
- **Destructive operations:** `memory.write`, `memory.fill`,
  `cpu.reset`, `cpu.set_register`, `emulator.shutdown`, disk.*
  writes — all unrestricted. Clients are trusted.
- **Rate limiting:** none. Single-client protocol, no contention.

Future: a lightweight HMAC over requests keyed by a token in the
CNF file could enable safe non-loopback use. Out of scope for v1.

---

## 11. Implementation notes

### cpmemu side

- New module `src/control.c` / `src/control.h`
  - Owns the TCP listener thread or non-blocking accept in main loop
  - Implements JSON-RPC 2.0 framing (newline-delimited)
  - Per-method handlers dispatch to cpu/memory/s100/etc. modules
  - Manages event subscription table and buffered emit
- Winsock init shared with fif.c / dazzler.c (already in place)
- JSON parsing: keep it small. Option A — a tiny hand-rolled parser
  (200 lines, complete for our needs). Option B — vendor cJSON or
  similar (~1000 lines, complete). Lean toward A to avoid a new
  external dependency.
- **Threading model.** The run loop is single-threaded today. For
  the control port we have two choices:
  - Poll the TCP socket at batch boundaries (same pattern as
    `s100_tick_all`). Simple but adds latency ≤ 1 batch to every
    request (~µs at host speed).
  - A second thread that owns the socket and marshals requests to
    the main thread via a lock-free queue. Snappier but more code
    and the locking around cpu state needs care.
  - Start with option A. Upgrade if latency becomes a problem.

### Event emission points

- CPU stops → emit `cpu.stopped` in main.c, same spot where
  monitor_enter is invoked
- Breakpoint hit → emit `cpu.breakpoint` first, then `cpu.stopped`
- Console TX → hook into `tty_tx` or the SIO card's port_out
- DAZZLER frame → hook into `send_frame` or right after
- Card reset → emit from `s100_reset_all` after each card's reset

### Configuration

New CNF keys:

```
# Control protocol listener port. 0 disables. Default 13760.
CONTROL_PORT = 13760

# Bind address. "loopback" (default) = 127.0.0.1, "any" = 0.0.0.0.
# The non-loopback option is explicit and documented as insecure.
CONTROL_BIND = loopback
```

### Line length

JSON messages can be long — a full `dazzler.state` is ~5KB with the
framebuffer as hex. Client must use a streaming JSON reader or
generous line buffer. Server writes one message per write() with
a trailing `\n`.

### Concurrency with the human-facing monitor

Both share the same CPU and memory state. For most operations there
is no conflict (both are just reading/writing the same structures
under the single-threaded main loop). The one case worth thinking
about: if a human types `G F800` right as a control client calls
`cpu.run`, the second `cpu.run` returns `-32010` "already running."
Fine — clients see a clean error.

---

## 12. Versioning

- The `hello` notification advertises `protocol: N`.
- v1 is this spec. Breaking changes bump to v2.
- Additive changes (new methods, new event topics, new fields in
  existing results) do NOT bump the protocol version — clients must
  ignore unknown fields/topics.
- Servers advertise all their capabilities; clients check
  `capabilities` to feature-detect before calling optional methods.
- Removing or renaming a method is a breaking change.

---

## 13. Open questions

*Things deliberately left for discussion before writing code.*

### 13.1 Encoding of byte data

Going with lowercase hex strings. Alternative: base64 (33% smaller
for large buffers). Hex wins on debuggability; the only truly large
buffers (framebuffers, disk files) are rare enough that 2× overhead
doesn't matter.

**Decision needed:** stick with hex, or switch to base64 for fields
over some size threshold?

### 13.2 Disk operations via fdcServer

Two approaches:
- **Proxy**: cpmemu forwards `disk.*` calls to fdcServer via the
  existing FIF socket, returns results. Decouples the bridge from
  fdcServer's API.
- **Direct**: mcp-bridge talks to fdcServer directly on a separate
  socket for disk operations, leaving cpmemu out of it.

The proxy approach keeps the bridge simpler (one endpoint) and
matches the client's mental model ("the emulator owns the disks").
Direct is less code but makes the bridge aware of fdcServer's
existence and protocol.

**Decision needed:** proxy (recommended) or direct?

### 13.3 Threading model

Single-threaded (poll at batch boundaries) vs two-threaded (dedicated
socket thread). Start single, upgrade later? Or accept the extra
complexity up front?

**Decision needed:** confirm single-threaded start.

### 13.4 Multi-client

Spec says "one client at a time." Could be relaxed:
- Multiple readers, one writer (trickier to define "writer")
- Subscriber multiplexing with per-client event queues
- Full multi-client with broadcast

Single client is simplest; multi would be useful if you wanted a
monitoring dashboard *and* an MCP bridge connected at the same time.

**Decision needed:** single-client v1 or design for multi from the
start?

### 13.5 Console injection — bytes vs text

`console.input` takes raw bytes (hex string). A bridge tool
`console.input_text("DIR\r\n")` would be nicer at the MCP layer.
Keeping the protocol byte-level is more honest — CP/M's SIO doesn't
know about strings — but a `console.input_text` convenience method
might be worth adding directly to the server too.

**Decision needed:** byte-only, text-convenience, or both?

### 13.6 "Run until pattern" convenience

A common pattern will be "run until the console emits 'A>'." This
requires the client to:
1. Subscribe to console.output
2. cpu.run
3. Accumulate bytes
4. Pattern-match
5. cpu.pause

Five round trips. A server-side `cpu.run_until_console_matches(
pattern)` would collapse this to one call. Convenient but adds
complexity and a specific use case to the protocol.

**Decision needed:** keep the primitives, add convenience server-
side, or leave it for the bridge?

### 13.7 Screenshots

`dazzler.state` returns the raw framebuffer. The bridge can render
to PNG. Alternative: a `dazzler.screenshot` method that returns
a PNG directly. Requires server-side PNG encoding (small library,
~500 lines, or use zlib + a hand-rolled encoder).

**Decision needed:** PNG at server or client?

### 13.8 Version freeze

Should we declare this v1 "frozen" after we ship, or allow one
more breaking round of revisions after real-world use? The latter
is more practical — we'll find problems once the bridge is real.

**Decision needed:** how protective of v1 stability?

---

*CPMEMU Control Protocol v1 spec — Neil Breeden & Claude, 2026.*
