# Adding a New S-100 Card to CPMEMU

A practical recipe for adding a card. Tracks how the MMU, RTC, PTR-300,
sound, dazzler, and modem cards were built, so a new card lands in
the same place using the same patterns.

---

## Contents

1. [What "a card" means in CPMEMU](#1-what-a-card-means)
2. [The `s100_card_t` interface](#2-the-s100_card_t-interface)
3. [Recipe — minimum-viable card in six edits](#3-recipe)
4. [Worked example: the RTC card](#4-worked-example)
5. [Optional integrations](#5-optional-integrations)
    1. [CNF keys (config-driven cards)](#51-cnf-keys)
    2. [MCP bridge tools (Claude-side control)](#52-mcp-bridge-tools)
    3. [Monitor commands (`MON>` diagnostics)](#53-monitor-commands)
    4. [Memory-mapped cards (watchers)](#54-memory-mapped-cards)
5. [Testing your card](#6-testing)
7. [Common gotchas](#7-gotchas)

---

## 1. What "a card" means

In CPMEMU, an **S-100 card** is any device that claims one or more
8-bit I/O ports (and optionally a memory range to watch for writes).
The CPU's `IN` / `OUT` instructions are dispatched through the card
registry in [src/s100.c](cpmemu/src/s100.c); a card with a port
claim sees those operations as `port_in(port)` / `port_out(port, val)`
calls.

A card may also subscribe to:

- **System RESET** — the CP-A front-panel button and the monitor's
  `RESET` command both broadcast to every card.
- **Periodic ticks** — about once per millisecond while the CPU is
  running, suppressed during `MON>` (matches a paused CPU). For
  cards with their own timing needs: TCP reconnect, frame emission,
  ring-buffer flush, etc.
- **Memory-write watchers** — a card can register a contiguous
  range; writes inside it trigger a callback after the byte is
  stored. Used by the DAZZLER for shadow-RAM frame capture.

Cards do **not** see memory reads. The CPU reads directly from
`g_mem[]` (matching real DMA behavior where the card pulls RAM at
its own clock).

## 2. The `s100_card_t` interface

Defined in [src/s100.h](cpmemu/src/s100.h) — the full struct:

```c
typedef struct s100_card {
    const char *name;
    void    (*reset)    (void);
    void    (*shutdown) (void);
    uint8_t (*port_in)  (uint8_t port);
    void    (*port_out) (uint8_t port, uint8_t val);
    void    (*mem_write)(uint16_t addr, uint8_t val);
    void    (*tick)     (void);
    const char *(*status)(void);
} s100_card_t;
```

Every callback is optional; leave the slot `NULL` if you don't need it.
The required ones depend on what you're claiming:

| If you claim... | You need... |
|---|---|
| One or more I/O ports | `port_in` and `port_out` |
| A memory range to watch | `mem_write` |
| Anything | `name` (shown in `MON> CARDS`) |

`reset`, `shutdown`, `tick`, `status` are pure quality-of-life.

## 3. Recipe — minimum-viable card in seven edits

The cheapest card is one that compiles, registers, and answers a port
with `0xFF` (the bus-pull-up "no device" value). That's the
correct stub to start from.

### Step 1: Create `src/yourcard.h`

```c
#ifndef CPMEMU_YOURCARD_H
#define CPMEMU_YOURCARD_H

/* Brief description of what the card does and which ports it claims. */
void yourcard_init(void);

#endif
```

### Step 2: Create `src/yourcard.c`

```c
#include "yourcard.h"
#include "s100.h"

#include <stdint.h>

static uint8_t yourcard_port_in(uint8_t port) {
    (void)port;
    return 0xFF;        /* stub: "no device responding" */
}

static void yourcard_port_out(uint8_t port, uint8_t val) {
    (void)port; (void)val;
}

static s100_card_t yourcard = {
    .name     = "YOUR",
    .port_in  = yourcard_port_in,
    .port_out = yourcard_port_out,
};

void yourcard_init(void) {
    static const uint8_t yourcard_ports[] = { 0x50, 0x51 };  /* edit */
    s100_register(&yourcard, yourcard_ports,
                  sizeof yourcard_ports, 0, 0);
}
```

### Step 3: Add the include + init call to `src/io.c`

In the includes block near the top:

```c
#include "yourcard.h"
```

Then inside `io_init()`, after the other `s100_register(...)` lines:

```c
yourcard_init();
```

### Step 4: Add `src/yourcard.c` to `build.bat`

Find the `cl ...` line listing the .c files and append `src\yourcard.c`.
Do the same in `build-tk.bat`, so cpmemutk gets the card too.

### Step 5: Describe the card in `src/card_desc.c`

Every card has a descriptor: its ports, their roles, its decode width and
its CNF keys ([PROFILE_EDITOR.md](PROFILE_EDITOR.md) §5). Copy an entry of
the same shape (one fixed port: `APU`; a strappable base: `D7A`), give it
your card's `s100_card_t.name` as `s100_name`, and add it to `g_cards[]`:

```c
static const card_inst_t your_inst[]  = { { "YOUR", 0x00, NULL } };
static const port_role_t your_ports[] = {
    { 0x50, 0, PR_RW, 0, 0, "data" },
    { 0x51, 0, PR_RW, 0, 0, "status / command" },
};
static const key_desc_t your_keys[] = {
    KBOOL("YOUR", "off", KF_ENABLE, "Install the YOUR card."),
};
/* in g_cards[]: */
{ "YOUR", "Your card", "maker", "YOUR",
  DECODE_FULL, 0, NULL, CARD_ARRAYS(your_inst, your_ports, your_keys),
  "", NULL },
```

Two checks keep it honest. `build.bat` runs `tests\config\keys.py`,
which fails the build if a key `config.c` parses is missing from the
descriptors (or the other way round). At startup cpmemu prints
`desc: ...` if the ports your card registers differ from the descriptor.

### Step 6: Build

```
> build.bat
```

You should see `yourcard.c` in the compile list, no warnings, an exe
at `build\cpmemu.exe`.

### Step 7: Verify the card registered

Launch cpmemu, type `Ctrl-\` to get to `MON>`, then:

```
MON> CARDS
```

Your card name should be in the list with its claimed port(s), and the
startup output should have no `desc:` line.

That's the floor. Now replace the stubs with real behavior.

## 4. Worked example

The RTC card ([src/rtc.c](cpmemu/src/rtc.c), [src/rtc.h](cpmemu/src/rtc.h),
~80 lines total) is a good reference: pure state, no networking, no
config, takes a host primitive (the wall clock) and exposes it to
CP/M through two ports using a Z80pack-compatible protocol.

What it does:

- Claims port `41h` (CLKCMD — selector write) and port `42h` (CLKDAT
  — data read).
- Maintains one byte of state: the currently-selected RTC field
  (seconds / minutes / hours / days-low / days-high / dom / month /
  year).
- On `port_out(0x41, val)`: stores `val` as the new selector (or
  toggles BCD/decimal mode if `val == 0xFF`).
- On `port_in(0x42)`: calls `localtime(time(NULL))`, computes the
  requested field, returns BCD (or binary for days-since-1978).
- Registered with `s100_register()` in `rtc_init()`, called from
  `io_init()`.

Why this is a clean template:

- No CNF — the RTC reflects host time, nothing to configure.
- No tick — reads are on-demand (when CP/M does `IN 42H`).
- No reset — the selector defaults to 0 at startup and that's fine.
- No shutdown — nothing to release.
- Pure compute on each read; no buffered state to flush.

Code under 80 lines, one source pair, one line in `io_init`, one entry
in `build.bat`. That's the minimum complete card.

## 5. Optional integrations

The mandatory recipe gets you a working card. The integrations below
are opt-in — pick what your card needs.

### 5.1 CNF keys (config-driven cards)

If the card behavior depends on user choices (which TCP host to dial,
which port to listen on, what backend to use), expose CNF keys.

1. Add field(s) to `cpmemu_config_t` in [src/config.h](cpmemu/src/config.h).
2. Add a parser entry in `config_load()` in [src/config.c](cpmemu/src/config.c)
   — match the pattern of `CPU_SPEED` or `CATCHUP_MS`.
3. Add a default in `main()` in [src/main.c](cpmemu/src/main.c) (the
   block near the top of `main()` that sets up `g_config.control_port`,
   `g_config.catchup_cap_ms`, etc.). The default applies when the key
   is absent from the CNF.
4. Read `g_config.your_field` from inside your `init()` function in
   `io.c`. Cards that allocate resources (open files, bind sockets)
   should only do so when the user has actually configured them —
   PTR-300 only installs the card if `g_config.ptr300_backend_spec`
   is non-NULL.
5. List each key in the card's descriptor in
   [src/card_desc.c](cpmemu/src/card_desc.c), with its type, default and
   a one-line help. The build fails until you do.

Reference: PTR-300 ([src/ptr300.c](cpmemu/src/ptr300.c)) for a
config-gated card. Sound card ([src/sound.c](cpmemu/src/sound.c))
for a card with multiple CNF keys.

### 5.2 MCP bridge tools (Claude-side control)

If you want to drive the card from Claude (or any MCP client), add a
tool to [mcp-bridge/src/bridge.py](mcp-bridge/src/bridge.py).

Two flavors:

- **Direct host-side ops.** If the work is on the host (file
  manipulation, calling fdcServer's HTTP API, etc.), implement the
  tool entirely in Python. The disk-ops tools (`cpm_upload_file`,
  `cpm_read_file`, `cpm_list_files`, `cpm_mount`) work this way.
- **Talk to the running emulator.** If you need to read/write
  hardware state, add a JSON-RPC method to the control protocol in
  [src/control.c](cpmemu/src/control.c) and call it from the Python
  tool via `client.rpc(...)`. Example: `dazzler_snapshot` calls
  `dazzler.state`. The dispatch table and method-handler
  conventions live in `control.c` itself; the header comment in
  [src/control.h](cpmemu/src/control.h) is the entry point.

The bridge restarts to pick up new `@mcp.tool()` decorations. There's
no hot-reload.

### 5.3 Monitor commands (`MON>` diagnostics)

If you want a debugging affordance ("show me this card's current
state"), add a `MON>` command. Pattern:

1. Write a `cmd_yourcard(...)` static function in
   [src/monitor.c](cpmemu/src/monitor.c) that prints state via
   `mon_puts` / `mon_printf`.
2. Add an entry to the `CMDS[]` table near `monitor.c:1874`:
   ```c
   { "YOURCARD", 4, wrap_yourcard, "YOURCARD",
     "show your card status", G_SYS },
   ```
   The number `4` is the minimum unique prefix the user must type.
   Pick something that doesn't collide with existing entries.

Reference: `MON> MODEM` ([src/monitor.c](cpmemu/src/monitor.c)) for a
multi-line per-instance status command. `MON> CART` for a simpler
single-purpose query.

### 5.4 Memory-mapped cards (watchers)

If your card cares about memory writes (e.g. a graphics card that
needs to know when its framebuffer changes), pass a `mem_base` and
`mem_size` to `s100_register` and implement the `mem_write` callback.

```c
s100_register(&yourcard, ports, n_ports, 0x8000, 0x800);
```

`mem_write` fires after the byte is stored in `g_mem[]`, but only for
addresses inside the registered range, and only when the
`g_watch_bits` bit is set (handled automatically by `s100_register`).
Banked addresses below `0xC000` go through the MMU before reaching
your callback, so the address you see is the logical CPU view, not
the physical bank.

Reference: DAZZLER ([src/dazzler.c](cpmemu/src/dazzler.c)). The
framebuffer is watched at the address CP/M's `JZ20` graphics driver
writes to.

## 6. Testing

A card without a test plan rots. The minimum verification flow:

1. **Build clean** — `build.bat` returns 0, no warnings.
2. **Card registers** — `MON> CARDS` lists it.
3. **Ports respond** — Touch the port from CP/M (or with `MON> OUTP`
   / `INP` directly) and observe the expected behavior.
4. **State reset works** — Press `RESET` on the front panel (or
   `MON> RESET`). The card should return to its cold-start state.
5. **MON> doesn't break it** — Hit `Ctrl-\` while the card is
   active. Ticks suspend; the card should resume cleanly when you
   `GO`.

For cards with non-trivial behavior, also add:

- **MCP-driven smoke test.** A Python script using the bridge that
  exercises the card and asserts a known good output.
- **`LOGIO` snapshot.** Run `MON> LOGIO <port> baseline.log` before
  a known-good test, then again after a change. Diff the logs.
  This is how the Phase 5 MMU work was validated.

## 7. Gotchas

- **Forgetting `s100_register()`** — card compiles and links, but
  the CPU never reaches its callbacks. `MON> CARDS` will show this
  because the card name won't appear.
- **`port_in` returning `0x00` for "no response"** — some BIOSes
  interpret `0x00` as "card present but error." Use `0xFF` to mean
  "bus pull-up, no card." This matters even more on a shared port:
  the bus ANDs every decoding card's value, so a card that answers
  `0x00` on a port it doesn't implement blanks out the other card.
- **Two cards on one port** — allowed, as on real hardware: every card
  that claims the port gets each `OUT`, and an `IN` returns the AND of
  their `port_in` values. Unless the port is shared by design (register
  it with `s100_register_shared(..., "<group>")` on every card in the
  group), cpmemu prints a `bus:` overlap warning at startup.
- **Tick callback doing work every call** — `tick` fires
  ~1000 Hz. Cards with their own pacing (DAZZLER's 30 Hz frame
  emit) must self-throttle via `GetTickCount()` or similar.
- **`fprintf(stderr, ...)` from an async callback** — async network
  events (TCP listener bind-complete, peer disconnect) used to
  print to stderr and visually buried the `MON>` prompt. Route
  those through `trace_printf()` instead so they land in
  `trace.log` only. See [src/serial_tcp.c](cpmemu/src/serial_tcp.c)
  for the pattern. Sync init messages (printed during `io_init()`,
  before `MON>` appears) should use `log_status(...)` from
  [src/config.h](cpmemu/src/config.h) so they're suppressed when
  the user sets `VERBOSE = 0`.
- **Touching memory directly via `g_mem[]`** instead of going
  through `mem_read()` / `mem_write()`. Banked addresses below
  `0xC000` will see whichever bank is currently selected, not the
  one your card expects. Always use the accessors. (Exception:
  diagnostic snapshots that explicitly want the physical bank-0
  view — see [src/control.c](cpmemu/src/control.c)'s hex dump.)
- **Initializing in `init()` instead of `reset()`** — if the card
  has runtime state, set the defaults in `reset()` so a `MON> RESET`
  restores them. `init()` runs once at startup; `reset()` runs each
  time the user (or the front-panel button) asks for a clean slate.
- **Not declaring includes** — using `g_config.verbose` (or
  `log_status`) requires `#include "config.h"`; using `trace_printf`
  requires `#include "trace.h"`. The compiler will tell you.

---

## See also

- [src/s100.h](cpmemu/src/s100.h) — full registry interface
- [src/io.c](cpmemu/src/io.c) — where cards get instantiated and registered
- [src/control.c](cpmemu/src/control.c) + [src/control.h](cpmemu/src/control.h) — the JSON-RPC control protocol; add MCP-callable methods here
- [mcp-bridge/README.md](mcp-bridge/README.md) — bridge architecture and tool surface
- [MONITOR.md](MONITOR.md) — `MON>` command set, useful as testing reference
- [SOUND_CARD.md](SOUND_CARD.md), [MODEM_CARD.md](MODEM_CARD.md),
  [TEK_DISPLAY.md](TEK_DISPLAY.md), [APU_CARD.md](APU_CARD.md) —
  design specs for cards that shipped; useful as templates for
  non-trivial designs
- [SNAPSHOT.md](SNAPSHOT.md) — `MON> SAVE` / `RESTORE` design;
  §8 + §12 cover the per-card `serialize` / `deserialize` hooks
  on `s100_card_t` if your new card has interesting runtime state
