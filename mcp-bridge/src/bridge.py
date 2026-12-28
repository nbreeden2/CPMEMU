#!/usr/bin/env python3
"""MCP server bridging Claude Code to cpmemu's control protocol.

Runs as a Claude Code subprocess (stdio JSON-RPC). Maintains an
async TCP connection to cpmemu's control port (default 13760) and
exposes a set of structured tools to Claude.

Env vars (optional):
  CPMEMU_HOST = "127.0.0.1"
  CPMEMU_PORT = "13760"

The underlying protocol is defined by cpmemu/src/control.c.
"""

import asyncio
import datetime
import json
import os
import re
import struct
import time
import zlib
from typing import Optional

import httpx

from mcp.server.fastmcp import FastMCP, Image


# ------------------------------------------------------------ config

HOST = os.environ.get("CPMEMU_HOST", "127.0.0.1")
PORT = int(os.environ.get("CPMEMU_PORT", "13760"))
FDCSERVER_URL = os.environ.get("FDCSERVER_URL", "http://localhost:8000")


# ------------------------------------------------------------ client

class CpmemuClient:
    """Async JSON-RPC 2.0 client for cpmemu's control port.

    One reader task drains the socket and demultiplexes messages into
    per-id response futures and per-topic event queues. RPC callers
    await the future; event consumers poll the queues.
    """

    def __init__(self) -> None:
        self.reader: Optional[asyncio.StreamReader] = None
        self.writer: Optional[asyncio.StreamWriter] = None
        self.id_counter: int = 0
        self.waiters: dict[int, asyncio.Future] = {}
        self.event_queues: dict[str, list[dict]] = {}
        self.hello_params: Optional[dict] = None
        self.reader_task: Optional[asyncio.Task] = None
        self.connected: bool = False

    async def connect(self, host: str, port: int) -> None:
        self.reader, self.writer = await asyncio.wait_for(
            asyncio.open_connection(host, port), timeout=5.0
        )
        self.reader_task = asyncio.create_task(self._reader_loop())
        # Wait briefly for the hello notification so the capability list
        # is known before the first tool call.
        for _ in range(20):
            if self.hello_params is not None:
                break
            await asyncio.sleep(0.05)
        self.connected = True

    async def disconnect(self) -> None:
        if self.writer:
            self.writer.close()
            try:
                await self.writer.wait_closed()
            except Exception:
                pass
        if self.reader_task:
            self.reader_task.cancel()
        self.connected = False

    async def _reader_loop(self) -> None:
        try:
            while True:
                line = await self.reader.readline()
                if not line:
                    break
                try:
                    msg = json.loads(line.decode())
                except json.JSONDecodeError:
                    continue
                if "id" in msg and msg["id"] is not None:
                    fut = self.waiters.pop(msg["id"], None)
                    if fut and not fut.done():
                        fut.set_result(msg)
                elif "method" in msg:
                    topic = msg["method"]
                    if topic == "hello":
                        self.hello_params = msg.get("params", {})
                        continue
                    self.event_queues.setdefault(topic, []).append(
                        msg.get("params", {})
                    )
        except asyncio.CancelledError:
            pass
        except Exception:
            pass
        finally:
            self.connected = False
            # Fail any in-flight waiters so RPC callers don't hang.
            for fut in self.waiters.values():
                if not fut.done():
                    fut.set_exception(ConnectionError("emulator disconnected"))
            self.waiters.clear()

    async def rpc(self, method: str, params: Optional[dict] = None,
                  timeout: float = 30.0) -> dict:
        if not self.connected:
            raise ConnectionError(f"not connected to cpmemu at {HOST}:{PORT}")
        self.id_counter += 1
        rid = self.id_counter
        req = {"jsonrpc": "2.0", "id": rid, "method": method,
               "params": params or {}}
        fut = asyncio.get_event_loop().create_future()
        self.waiters[rid] = fut
        self.writer.write((json.dumps(req) + "\n").encode())
        await self.writer.drain()
        resp = await asyncio.wait_for(fut, timeout=timeout)
        if "error" in resp:
            err = resp["error"]
            raise RuntimeError(
                f"{err.get('message', 'rpc error')} "
                f"(code {err.get('code')})"
            )
        return resp.get("result", {})

    async def next_event(self, topic: str, timeout: float = 0.1
                         ) -> Optional[dict]:
        """Return the next queued event on `topic`, or None if nothing
        arrives within `timeout` seconds."""
        deadline = time.time() + timeout
        while True:
            q = self.event_queues.get(topic)
            if q:
                return q.pop(0)
            remaining = deadline - time.time()
            if remaining <= 0:
                return None
            await asyncio.sleep(min(0.05, remaining))


client = CpmemuClient()
_connect_lock = asyncio.Lock()


async def ensure_connected() -> None:
    async with _connect_lock:
        if client.connected:
            return
        try:
            await client.connect(HOST, PORT)
        except Exception as e:
            raise RuntimeError(
                f"Cannot connect to cpmemu at {HOST}:{PORT}. "
                f"Is cpmemu.exe running with CONTROL_PORT enabled? "
                f"({type(e).__name__}: {e})"
            ) from e


# ------------------------------------------------------------ tools

mcp = FastMCP("cpmemu")


@mcp.tool()
async def emulator_version() -> dict:
    """Report cpmemu's version, protocol level, and supported
    capabilities. Good for a smoke test that the control port is
    actually reachable."""
    await ensure_connected()
    return await client.rpc("emulator.version")


@mcp.tool()
async def cpu_state() -> dict:
    """Full Z80 CPU register state — PC, SP, A, F (decoded flag
    letters), BC, DE, HL, IX, IY, the shadow set (AF', BC', DE',
    HL'), I, R, IM, IFF1, IFF2, halted flag, and total cycle count.
    Also mhz: the measured CPU speed over the last 3 s of running (null
    until it has run a quarter second), and mhz_set: the CLOCK setting
    (0 = unlimited)."""
    await ensure_connected()
    return await client.rpc("cpu.state")


@mcp.tool()
async def cpu_set_register(name: str, value: int) -> dict:
    """Set a single register by name. Accepts A, F, B, C, D, E, H, L,
    I, R, IM (0..2), IFF1/IFF2 (0..1), AF, BC, DE, HL, IX, IY, SP,
    PC, and the shadow variants (A', F', ..., HL'). Names are
    case-insensitive. Value range is validated."""
    await ensure_connected()
    return await client.rpc("cpu.set_register",
                             {"name": name, "value": value})


@mcp.tool()
async def cpu_step(n: int = 1) -> dict:
    """Single-step n instructions (breakpoints ignored; stepping
    always progresses). Returns post-step register state and the
    last instruction's disassembly."""
    await ensure_connected()
    return await client.rpc("cpu.step", {"n": n})


@mcp.tool()
async def cpu_run(pc: Optional[int] = None) -> dict:
    """Start the CPU running. Non-blocking — returns immediately.
    If you want to wait for it to stop, use cpu_run_until_stopped.
    Optional `pc` to start at a specific address."""
    await ensure_connected()
    params = {}
    if pc is not None:
        params["pc"] = pc
    return await client.rpc("cpu.run", params)


@mcp.tool()
async def cpu_run_until_stopped(pc: Optional[int] = None,
                                 timeout_s: float = 30.0) -> dict:
    """Start the CPU and block until it stops (halt, breakpoint, or
    timeout). Returns a dict with `reason` and the final `state`.
    If the timeout expires, pauses the CPU and returns reason='timeout'."""
    await ensure_connected()
    await client.rpc("events.subscribe", {"topics": ["cpu.stopped"]})
    # Drain any stale queued events from a prior run.
    client.event_queues.pop("cpu.stopped", None)
    params = {}
    if pc is not None:
        params["pc"] = pc
    await client.rpc("cpu.run", params)
    ev = await client.next_event("cpu.stopped", timeout=timeout_s)
    if ev is None:
        await client.rpc("cpu.pause")
        state = await client.rpc("cpu.state")
        return {"reason": "timeout", "state": state}
    state = await client.rpc("cpu.state")
    return {**ev, "state": state}


@mcp.tool()
async def cpu_pause() -> dict:
    """Pause a running CPU at the next instruction boundary. The CPU stays
    paused (no MON> prompt) until cpu_run. Returns the post-pause PC."""
    await ensure_connected()
    return await client.rpc("cpu.pause")


@mcp.tool()
async def cpu_reset() -> dict:
    """Full system reset (equivalent to the monitor's RESET command).
    CPU goes to the power-on jump (AUTOSTART, else 0000), cards are reset,
    RAM contents preserved. Returns the new PC."""
    await ensure_connected()
    return await client.rpc("cpu.reset")


@mcp.tool()
async def panel_state() -> dict:
    """The graphical front panel (FRONTPANEL = on): whether the display is
    connected, the model, power, RESET held, the 16 toggles (high byte =
    the sense switches IN FFh reads), whether the CPU is stopped, and
    step_cycle / step_cycles: which machine cycle of a SINGLE STEPped
    instruction the lights show (0 / 0 when not part way through one)."""
    await ensure_connected()
    return await client.rpc("panel.state")


@mcp.tool()
async def panel_press(switch: str = "", position: str = "",
                      toggles: int | None = None) -> dict:
    """Operate the front panel exactly as clicking frontpanel-display does.

    switch:   examine | deposit | reset | run | step | power | protect
    position: up | down | centre. Momentary switches (all but power) need
              the centre too, as a release: e.g. run/down then run/centre
              = STOP; examine/up = EXAMINE, examine/down = EXAMINE NEXT;
              deposit/up = DEPOSIT, deposit/down = DEPOSIT NEXT;
              reset/up = RESET held until centre, reset/down = EXT CLR.
              power/down = off (CPU held), power/up = full power-on.
              Positions are physical: the Altair's panel is the other
              way up, so there run/up = STOP, run/down = RUN,
              power/up = off, power/down = on, and step works up only.
    toggles:  instead of a switch, set the 16 address/data toggles.
    Returns panel_state afterwards. Needs FRONTPANEL = on."""
    await ensure_connected()
    if toggles is not None:
        return await client.rpc("panel.press", {"toggles": toggles})
    return await client.rpc("panel.press", {"switch": switch, "position": position})


@mcp.tool()
async def emulator_save(path: str) -> dict:
    """Snapshot emulator state to a folder. Captures CPU registers,
    bank-0 RAM (64 KB), banked memory (banks 1+), and per-card state
    for DCDD, CP-A, DAZZLER, SOUND, SIO-2, and 88-2SIO. Path is
    relative to cpmemu's working directory or absolute; the folder
    is created if missing and existing contents are overwritten.
    Equivalent to MON> SAVE."""
    await ensure_connected()
    return await client.rpc("emulator.save", {"path": path})


@mcp.tool()
async def emulator_restore(path: str) -> dict:
    """Restore emulator state from a snapshot folder previously
    written by emulator_save. Returns the post-restore PC, SP, and
    cycle count. Equivalent to MON> RESTORE. Cards listed in the
    snapshot's manifest get their state restored; cards not in the
    manifest are left in their current state; cards in the manifest
    but not registered in this profile are silently skipped."""
    await ensure_connected()
    return await client.rpc("emulator.restore", {"path": path})


@mcp.tool()
async def memory_read(addr: int, length: int) -> dict:
    """Read `length` bytes starting at `addr`. Returns {addr, bytes}
    where bytes is a lowercase hex string (2 chars per byte)."""
    await ensure_connected()
    return await client.rpc("memory.read", {"addr": addr, "len": length})


@mcp.tool()
async def memory_write(addr: int, bytes_hex: str) -> dict:
    """Write bytes (as a hex string, 2 chars per byte, no spaces) to
    memory starting at `addr`. Returns {written, skipped}; skipped
    counts bytes that fell on ROM or write-protected addresses."""
    await ensure_connected()
    return await client.rpc("memory.write",
                             {"addr": addr, "bytes": bytes_hex})


@mcp.tool()
async def memory_fill(start: int, end: int, value: int) -> dict:
    """Fill the inclusive range start..end with byte value."""
    await ensure_connected()
    return await client.rpc("memory.fill",
                             {"start": start, "end": end, "value": value})


@mcp.tool()
async def breakpoint_set(addr: int) -> dict:
    """Set an execution breakpoint at `addr`. The CPU halts into the
    monitor when PC reaches it (before the instruction executes)."""
    await ensure_connected()
    return await client.rpc("bp.set", {"addr": addr})


@mcp.tool()
async def breakpoint_clear(addr: Optional[int] = None) -> dict:
    """Clear one breakpoint, or all if no addr given. Returns a
    count of breakpoints cleared."""
    await ensure_connected()
    params = {"addr": addr} if addr is not None else {}
    return await client.rpc("bp.clear", params)


@mcp.tool()
async def breakpoint_list() -> dict:
    """List all currently-set breakpoints (by address)."""
    await ensure_connected()
    return await client.rpc("bp.list")


@mcp.tool()
async def console_send(text: str) -> dict:
    """Inject `text` into the emulated SIO keyboard queue, as if the
    user had typed it.

    The text is encoded byte-by-byte as the user typed it, with two
    backslash escape sequences interpreted on the bridge side:

      \\r  → 0x0D  (CR — CP/M line ending)
      \\n  → 0x0A  (LF)
      \\t  → 0x09  (TAB)
      \\\\ → 0x5C  (literal backslash)
      \\xHH → byte HH in hex (any byte 0x00..0xFF)

    Use the \\r form for CP/M line endings rather than a real CR
    character — some MCP transports normalize raw CR/LF in JSON
    string values, so a literal CR may arrive at the bridge as LF.
    The two-character escape is transport-stable.

    Any other character passes through as its Unicode codepoint
    truncated to a byte."""
    await ensure_connected()
    out = bytearray()
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if c == '\\' and i + 1 < n:
            nxt = text[i + 1]
            if nxt == 'r': out.append(0x0D); i += 2; continue
            if nxt == 'n': out.append(0x0A); i += 2; continue
            if nxt == 't': out.append(0x09); i += 2; continue
            if nxt == '\\': out.append(0x5C); i += 2; continue
            if nxt == 'x' and i + 3 < n:
                try:
                    out.append(int(text[i + 2:i + 4], 16))
                    i += 4
                    continue
                except ValueError:
                    pass
            # Unknown escape — pass the backslash through literally.
        out.append(ord(c) & 0xFF)
        i += 1
    hex_str = out.hex()
    return await client.rpc("console.input", {"bytes": hex_str})


@mcp.tool()
async def console_read(timeout_s: float = 2.0) -> dict:
    """Read accumulated CP/M console output since the last call.
    Auto-subscribes on first use. Returns {bytes (hex), text
    (ASCII best-effort)}. Returns empty strings if nothing was
    emitted within the timeout."""
    await ensure_connected()
    try:
        await client.rpc("events.subscribe",
                         {"topics": ["console.output"]})
    except RuntimeError:
        pass  # already subscribed — idempotent on our side
    collected = bytearray()
    deadline = time.time() + timeout_s
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            break
        ev = await client.next_event("console.output",
                                     timeout=min(0.2, remaining))
        if ev is None:
            if collected:
                # short quiet period after getting some bytes — probably
                # a natural boundary (prompt, etc.). Stop waiting.
                break
            continue
        collected.append(ev.get("byte", 0))
    text = collected.decode("ascii", errors="replace")
    return {"bytes": collected.hex(), "text": text}


@mcp.tool()
async def cpm_run_program(
    command: str,
    timeout_s: float = 30.0,
    prompt_pattern: str = r"\r?\n?[A-P]\d{0,2}>\s*$",
) -> dict:
    """Type a command at the CP/M console, capture all output, and
    return when CP/M prompts again (or the timeout fires).

    This composes console.input + console.output events into a
    single "run a CP/M program and get the output" call. Saves the
    caller from manually polling console_read in a loop and watching
    for the prompt to come back. Typical use:

        cpm_run_program("DIR")            -> directory listing
        cpm_run_program("STAT *.COM")     -> file sizes / attrs
        cpm_run_program("MYPROG ARG1")    -> run a program

    Args:
        command:        what to type. A trailing CR is appended
                        automatically — pass `DIR`, not `DIR\\r`.
        timeout_s:      max wall time to wait for the prompt to come
                        back. If exceeded, returns whatever has been
                        captured so far with returned_to_prompt=False.
                        The CPU is NOT paused on timeout — caller
                        decides what to do (cpu_pause, send Ctrl-C
                        bytes via console_send, etc.).
        prompt_pattern: regex marking "CP/M is idle again". Default
                        matches the standard A>..P> drive prompt at
                        end of the buffer, with an optional 1-2 digit
                        user-area number (e.g. `I4>`) and optional
                        preceding newline / trailing whitespace. Override if
                        your program emits its own prompt you want
                        to wait for (e.g., MBASIC's `Ok\\r\\n`, ED's
                        `:`, DDT's `-`).

    Returns:
        text                — captured output, ASCII best-effort
        bytes               — same as a hex string
        returned_to_prompt  — True if the regex matched, False on
                              timeout
        elapsed_s           — wall-time the call took (seconds)
    """
    await ensure_connected()

    # Subscribe (idempotent at the protocol level).
    try:
        await client.rpc("events.subscribe",
                         {"topics": ["console.output"]})
    except RuntimeError:
        pass

    # Drain anything queued from before — we want a clean view of
    # just this command's output.
    client.event_queues.pop("console.output", None)

    # Send the command + CR.
    line = command + "\r"
    hex_str = "".join(f"{ord(c):02x}" for c in line)
    await client.rpc("console.input", {"bytes": hex_str})

    pattern = re.compile(prompt_pattern)
    collected = bytearray()
    started = time.time()
    deadline = started + timeout_s

    # Read events until the prompt reappears or we run out of time.
    # We re-check the regex on every quiet period as well as every
    # arriving byte — the prompt may already be present and no
    # further bytes are coming, in which case event polling alone
    # would never trigger the check.
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            break
        ev = await client.next_event("console.output",
                                     timeout=min(0.5, remaining))
        if ev is not None:
            collected.append(ev.get("byte", 0))
        text = collected.decode("ascii", errors="replace")
        if pattern.search(text):
            return _format_run_result(collected, True,
                                      time.time() - started)

    return _format_run_result(collected, False, time.time() - started)


def _format_run_result(buf: bytearray, returned: bool,
                       elapsed: float) -> dict:
    return {
        "text": buf.decode("ascii", errors="replace"),
        "bytes": buf.hex(),
        "returned_to_prompt": returned,
        "elapsed_s": round(elapsed, 3),
    }


@mcp.tool()
async def cpm_compile_m80(
    args: str,
    timeout_s: float = 60.0,
) -> dict:
    """Run M80 (Microsoft macro assembler) with the given argument
    string, then parse the output for errors and the fatal-error
    count.

    Composition of cpm_run_program + M80-specific output parsing.
    M80.COM must be on a reachable drive (commonly the system drive
    or a tools drive — `B:M80 ...` works too), and the .MAC source
    must already exist on disk. (Source-upload is a separate disk
    write tool, not yet shipped.)

    Args:
        args:       Argument string passed to M80. M80's syntax:
                      =FILE          assemble FILE.MAC -> FILE.REL
                      OBJ=FILE       FILE.MAC -> OBJ.REL
                      OBJ,LST=FILE   also produce LST.PRN listing
                      ,=FILE         syntax check only (no .REL)
                    Z80 mode is selected by `.Z80` in the source or
                    M80's `/Z` flag.

        timeout_s:  default 60s — generous for emulated 8080 speeds
                    on a long source. Bump for big assemblies.

    Returns:
        success            — True iff M80 reported "No Fatal error(s)"
                             AND we returned to the CP/M prompt
        fatal_errors       — int from M80's summary line, or -1 if
                             the summary line couldn't be located
        errors             — list of flagged lines from M80 output
                             (lines starting with a single uppercase
                             error code letter — U/M/V/etc.)
        text               — full captured M80 output
        returned_to_prompt — True if CP/M prompt regex matched
        elapsed_s          — wall-time (seconds)
    """
    result = await cpm_run_program(f"M80 {args}", timeout_s=timeout_s)
    fatal_count, errors = _parse_m80_output(result["text"])
    return {
        "success": fatal_count == 0 and result["returned_to_prompt"],
        "fatal_errors": fatal_count,
        "errors": errors,
        "text": result["text"],
        "returned_to_prompt": result["returned_to_prompt"],
        "elapsed_s": result["elapsed_s"],
    }


def _parse_m80_output(text: str) -> tuple[int, list[str]]:
    """Pull the fatal-error count and any flagged source lines from
    M80's console output.

    M80 prints a summary line near the end like:
        No Fatal error(s)
    or:
        2 Fatal error(s)
    Per-line errors appear in the captured output as lines starting
    with a single uppercase letter (the error flag — U=undefined,
    M=multiply defined, V=value out of range, etc.) followed by
    whitespace and the offending source line.
    """
    fatal = -1
    if re.search(r"No\s+Fatal\s+error\(s\)", text, re.IGNORECASE):
        fatal = 0
    else:
        m = re.search(r"(\d+)\s+Fatal\s+error\(s\)", text, re.IGNORECASE)
        if m:
            fatal = int(m.group(1))
    errors = [
        ln.rstrip()
        for ln in text.splitlines()
        if re.match(r"^[A-Z]\s", ln)
    ]
    return fatal, errors


@mcp.tool()
async def cpm_link_l80(
    args: str,
    timeout_s: float = 60.0,
) -> dict:
    """Run L80 (Microsoft LINK-80) with the given argument string,
    parse the output for errors and the link summary.

    Composition of cpm_run_program + L80-specific output parsing.
    L80.COM and the input .REL file(s) must already be on disk.

    Args:
        args:       Argument string passed to L80. L80's syntax:
                      FILE,FILE/N/E    link FILE.REL -> FILE.COM, exit
                      A,B,OUT/N/E      concat A.REL+B.REL -> OUT.COM
                      *FILE/S          load .REL as a search library
                      /P:NNNN          set program origin (hex)
                      /D:NNNN          set data origin (hex)
                      /N               name output (mandatory before /E)
                      /E               write .COM and exit
                      /R               reset (clear loaded modules)

        timeout_s:  default 60s — generous for emulated 8080 speeds
                    on a multi-module link.

    Returns:
        success            — True iff no '?'-prefixed errors AND
                             returned to the CP/M prompt
        errors             — list of '?'-prefixed error lines
                             (e.g. "?Symbol XXX undefined")
        data_range         — (start_hex, end_hex) from L80's "Data"
                             line, or None if not found
        bytes_free         — int from "NNNNN Bytes Free", or -1
        text               — full captured L80 output
        returned_to_prompt — True if CP/M prompt regex matched
        elapsed_s          — wall-time (seconds)
    """
    result = await cpm_run_program(f"L80 {args}", timeout_s=timeout_s)
    errors, data_range, bytes_free = _parse_l80_output(result["text"])
    return {
        "success": not errors and result["returned_to_prompt"],
        "errors": errors,
        "data_range": data_range,
        "bytes_free": bytes_free,
        "text": result["text"],
        "returned_to_prompt": result["returned_to_prompt"],
        "elapsed_s": result["elapsed_s"],
    }


def _parse_l80_output(
    text: str,
) -> tuple[list[str], Optional[tuple[str, str]], int]:
    """Pull errors, data range, and bytes-free count from L80 output.

    L80 prefixes errors with '?', e.g. '?Symbol FOO undefined'. On a
    clean link it prints a 'Data <start> <end>' line, an
    'NNNNN Bytes Free' line, and a bracketed summary
    '[<entry> <end> <pages>]' before exiting.
    """
    errors = [
        ln.rstrip()
        for ln in text.splitlines()
        if ln.lstrip().startswith("?")
    ]
    data_range: Optional[tuple[str, str]] = None
    m = re.search(r"Data\s+([0-9A-Fa-f]+)\s+([0-9A-Fa-f]+)", text)
    if m:
        data_range = (m.group(1).upper(), m.group(2).upper())
    bytes_free = -1
    m = re.search(r"(\d+)\s+Bytes\s+Free", text, re.IGNORECASE)
    if m:
        bytes_free = int(m.group(1))
    return errors, data_range, bytes_free


@mcp.tool()
async def cpm_compile_bdsc(
    args: str,
    timeout_s: float = 120.0,
) -> dict:
    """Run CC (BD Software C compiler) with the given argument string,
    parse the output for errors and warnings.

    Composition of cpm_run_program + CC-specific output parsing. CC
    compiles FILE.C -> FILE.CRL; produce a runnable .COM by chaining
    a CLINK step (separate tool, not yet shipped — call via
    cpm_run_program directly for now).

    Args:
        args:       Argument string passed to CC. CC's syntax:
                      FILE           compile FILE.C -> FILE.CRL
                      FILE -O        also produce listing
                    (Library .CRL files live on the same drive as CC,
                    typically the system or tools drive.)

        timeout_s:  default 120s — BDS C is slower than M80, and a
                    medium-sized .C file can take a while on emulated
                    2 MHz 8080.

    Returns:
        success            — True iff no errors AND returned to prompt
        error_count        — number of error lines captured
        warning_count      — number of warning lines captured
        errors             — list of error lines
        warnings           — list of warning lines
        text               — full captured CC output
        returned_to_prompt — True if CP/M prompt regex matched
        elapsed_s          — wall-time (seconds)
    """
    result = await cpm_run_program(f"CC {args}", timeout_s=timeout_s)
    errors, warnings = _parse_bdsc_output(result["text"])
    return {
        "success": not errors and result["returned_to_prompt"],
        "error_count": len(errors),
        "warning_count": len(warnings),
        "errors": errors,
        "warnings": warnings,
        "text": result["text"],
        "returned_to_prompt": result["returned_to_prompt"],
        "elapsed_s": result["elapsed_s"],
    }


def _parse_bdsc_output(text: str) -> tuple[list[str], list[str]]:
    """Pull error and warning lines from BDS C's CC output.

    CC v1.60 emits per-line diagnostics in the form
        <file>.<ext>: <lineno>: <message>
    e.g. `HELLO.C: 5: Missing semicolon`. Warnings use the same shape
    with the message starting `Warning:` (some versions also use a
    bare `Warning ...` form). Fatal errors that are not tied to a
    source line (e.g. "Can't open foo.c") arrive as plain
    `Error: <msg>` / `Warning: <msg>`; both shapes are recognized.
    """
    errors: list[str] = []
    warnings: list[str] = []
    diag_re = re.compile(r"^\S+\.[A-Za-z][A-Za-z0-9]*:\s*\d+:\s*(.+)$")
    for ln in text.splitlines():
        stripped = ln.strip()
        m = diag_re.match(stripped)
        if m:
            if re.match(r"(?i)warning\b", m.group(1).strip()):
                warnings.append(ln.rstrip())
            else:
                errors.append(ln.rstrip())
        elif re.match(r"(?i)error\b", stripped):
            errors.append(ln.rstrip())
        elif re.match(r"(?i)warning\b", stripped):
            warnings.append(ln.rstrip())
    return errors, warnings


_disks_root_cache: Optional[str] = None

# Drives that fdcServer 1.3.0 does NOT auto-watch for host-side changes.
# Confirmed by the fdcServer developer 2026-04-26: the watcher only fires
# for floppy drives A:/B:/C:/D:, not for the hard-disk drive I:. Host
# writes into a non-watched drive's .unpacked folder will NOT be visible
# to CP/M until fdcServer is reloaded — but /reload while CP/M is running
# is known to halt CP/M with the [B1] LED pattern, so writes to these
# drives are only useful before CP/M boots.
_UNWATCHED_DRIVES = frozenset({"I"})


async def _get_disks_root() -> str:
    """Fetch and cache the absolute host path to the .unpacked tree."""
    global _disks_root_cache
    if _disks_root_cache is None:
        await ensure_connected()
        result = await client.rpc("disk.disks_root")
        _disks_root_cache = result["path"]
    return _disks_root_cache


def _get_diskmap(disks_root: str) -> dict:
    """Read <disks_root>/diskmap.json. Returns a dict mapping drive
    letters to their .unpacked subdirectory names.

    Not cached: diskmap.json is tiny and a swapped boot disk silently
    redirects every subsequent upload to the wrong host folder until
    the bridge restarts. Re-read per call."""
    path = os.path.join(disks_root, "diskmap.json")
    with open(path, "r", encoding="utf-8") as f:
        return json.load(f)


# Extensions where line endings and the Ctrl-Z EOF marker matter.
# Binary CP/M files (.COM, .REL, .CRL, etc.) skip conversion entirely.
_TEXT_EXTS = {
    "MAC", "ASM", "Z80", "C", "H", "SUB", "TXT", "DOC", "PRN",
    "INC", "CFG", "CNF", "HEX", "BAS", "PAS", "FOR",
}

_FILENAME_RE = re.compile(r"^([A-Z0-9$@_]{1,8})\.([A-Z0-9$@_]{0,3})$")


def _normalize_text(content: str) -> bytes:
    """Convert host text to CP/M form: CR/LF line endings + trailing
    Ctrl-Z (0x1A) EOF marker. Idempotent — strips any existing CR
    and trailing 0x1A first so re-uploads don't accumulate."""
    body = content.replace("\r\n", "\n").replace("\r", "\n")
    body = body.rstrip("\x1a")
    out = body.replace("\n", "\r\n").encode("ascii", errors="replace")
    if not out.endswith(b"\x1a"):
        out += b"\x1a"
    return out


async def _fdc_reload() -> bool:
    """POST <FDCSERVER_URL>/reload. fdcServer's file watcher should
    pick up host writes on its own, but in practice it sometimes
    misses new files (especially in newly created user-area folders);
    pressing the web UI's Reload button is what unsticks it. We hit
    the same endpoint here so cpm_upload_file works without manual
    intervention. Returns True on 2xx, False on any failure — never
    raises, since fdcServer's web UI may be off and that shouldn't
    abort an otherwise-successful write."""
    try:
        async with httpx.AsyncClient(timeout=2.0) as http:
            r = await http.post(f"{FDCSERVER_URL}/reload")
            return 200 <= r.status_code < 300
    except Exception:
        return False


@mcp.tool()
async def cpm_upload_file(
    drive: str,
    user: int,
    filename: str,
    content: str,
    text_mode: Optional[bool] = None,
    refresh: bool = False,
) -> dict:
    """Write a file directly into a CP/M drive's host-side .unpacked
    folder. fdcServer's file watcher picks up the change automatically
    on monitored drives; CP/M sees the new file on its next directory
    read.

    **Watcher coverage (fdcServer 1.3.0, confirmed 2026-04-26 by the
    fdcServer developer):**
      - **A:/B:/C:/D:** are watched. Create / modify / delete on the
        host all propagate to CP/M with no extra action. This is the
        path you want.
      - **I:** (the hard-disk drive) is NOT watched. Host writes are
        invisible to CP/M until fdcServer is reloaded. *Do not* upload
        to I: while CP/M is running and expect to use the file in this
        session — the only way to make it visible is /reload, which is
        documented below as a [B1] halt hazard. Uploads to I: are still
        useful before CP/M boots, or as part of an offline batch.

    **Refresh hazard.** `refresh=True` POSTs /reload to fdcServer,
    which remounts every drive. CP/M 2.2 BDOS sees this as a media-
    change event on every active drive; the next disk read faults
    with "QDOS error on X: Bad Sector" and the system halts with the
    `■∙■■∙∙∙■ / [B1]` LED pattern. Reproduced on this emulator and on
    real IMSAI hardware. Default is `refresh=False` for that reason.
    Only pass `refresh=True` when CP/M is NOT running, or when you
    have just edited diskmap.json by hand and want fdcServer to pick
    up the new mount layout before booting.

    **Ctrl-C is also a hazard.** This tool used to send Ctrl-C to the
    CCP after /reload to force a BDOS reset; that path also halts
    CP/M with [B1] (correlated with the same media-change). The
    Ctrl-C step is gone; do not reintroduce it.

    Args:
        drive:      Single letter, A-P. Looked up in
                    <disks_root>/diskmap.json to find the .unpacked
                    subdirectory.

        user:       CP/M user-area number 0-15. Each user area is a
                    numbered subfolder under the unpacked dir.

        filename:   8.3 form, e.g. "CD.MAC". Auto-uppercased. Must
                    contain exactly one dot (use "FOO." for an
                    extension-less file).

        content:    For text mode: the source text as a Python str.
                    For binary mode: a lowercase hex string (2 chars
                    per byte, no spaces) — same as memory_write.

        text_mode:  None = auto-detect from extension (.MAC/.ASM/.C/
                    .SUB/.TXT/etc. are text; everything else binary).
                    True = force text conversion (CR/LF + Ctrl-Z).
                    False = force binary (content must be hex).

        refresh:    False (default) = trust fdcServer's watcher. Safe
                    on watched drives, no-op on unwatched drives (and
                    the caller should know which is which — see the
                    `warnings` field in the return).
                    True = also POST /reload after the write. Halts
                    a running CP/M with [B1]; only use offline.

    Returns:
        path           — absolute host path written to
        size           — bytes written
        text_mode      — effective mode (after auto-detection)
        refreshed      — True if the refresh sequence ran
        fdc_reloaded   — True if POST /reload returned 2xx
                         (False if web UI was unreachable; the write
                          itself still succeeded)
        warnings       — list of strings; empty when the upload is
                         expected to be visible to CP/M with no
                         further action. Populated when the target
                         drive is unwatched or refresh=True was set.
    """
    drive = drive.upper()
    if not (len(drive) == 1 and "A" <= drive <= "P"):
        raise ValueError(f"drive must be a single letter A-P, got {drive!r}")
    if not (0 <= user <= 15):
        raise ValueError(f"user must be 0-15, got {user}")

    fname_upper = filename.upper()
    m = _FILENAME_RE.match(fname_upper)
    if not m:
        raise ValueError(
            f"filename must be 8.3 (e.g. CD.MAC), got {filename!r}"
        )
    ext = m.group(2)

    # Resolve target path.
    disks_root = await _get_disks_root()
    diskmap = _get_diskmap(disks_root)
    if drive not in diskmap:
        raise ValueError(
            f"drive {drive} not found in diskmap.json "
            f"(available: {sorted(diskmap.keys())})"
        )
    target_dir = os.path.join(disks_root, diskmap[drive], str(user))
    target_path = os.path.join(target_dir, fname_upper)

    # Determine effective text mode and prepare bytes.
    if text_mode is None:
        text_mode = ext in _TEXT_EXTS
    if text_mode:
        data = _normalize_text(content)
    else:
        try:
            data = bytes.fromhex(content)
        except ValueError as e:
            raise ValueError(f"binary content must be a hex string: {e}")

    os.makedirs(target_dir, exist_ok=True)
    with open(target_path, "wb") as f:
        f.write(data)

    fdc_reloaded = False
    if refresh:
        fdc_reloaded = await _fdc_reload()

    warnings: list[str] = []
    if drive in _UNWATCHED_DRIVES:
        warnings.append(
            f"drive {drive}: is not auto-watched by fdcServer 1.3.0; "
            f"CP/M will NOT see this file until fdcServer is reloaded. "
            f"/reload while CP/M is running halts CP/M with [B1], so "
            f"this upload is only useful if CP/M is not yet booted."
        )
    if refresh:
        warnings.append(
            "refresh=True POSTed /reload to fdcServer; this is known "
            "to halt a running CP/M with [B1]. Only safe before CP/M "
            "is booted or after editing diskmap.json offline."
        )

    return {
        "path": target_path,
        "size": len(data),
        "text_mode": text_mode,
        "refreshed": refresh,
        "fdc_reloaded": fdc_reloaded,
        "warnings": warnings,
    }


@mcp.tool()
async def cpm_read_file(
    drive: str,
    user: int,
    filename: str,
    text_mode: Optional[bool] = None,
) -> dict:
    """Read a file from a CP/M drive's host-side .unpacked folder.
    The inverse of cpm_upload_file.

    For text-mode files (.MAC, .ASM, .TXT, etc. — same extension list
    cpm_upload_file uses for auto-detect) the returned `content` is
    decoded as ASCII with CR/LF converted to LF and the trailing
    Ctrl-Z (0x1A) EOF marker stripped. For binary files `content` is
    a lowercase hex string (2 chars per byte) — matches memory_read.

    Args:
        drive:      Single letter, A-P. Looked up in diskmap.json.
        user:       CP/M user-area number 0-15.
        filename:   8.3 form, e.g. "CD.MAC". Auto-uppercased.
        text_mode:  None = auto-detect from extension.
                    True  = force text decode (CR/LF -> LF, strip Ctrl-Z).
                    False = force binary (hex string).

    Returns:
        path        — absolute host path read
        size        — bytes on disk
        text_mode   — effective mode after auto-detection
        content     — string (text) or hex string (binary)
    """
    drive = drive.upper()
    if not (len(drive) == 1 and "A" <= drive <= "P"):
        raise ValueError(f"drive must be a single letter A-P, got {drive!r}")
    if not (0 <= user <= 15):
        raise ValueError(f"user must be 0-15, got {user}")

    fname_upper = filename.upper()
    m = _FILENAME_RE.match(fname_upper)
    if not m:
        raise ValueError(
            f"filename must be 8.3 (e.g. CD.MAC), got {filename!r}"
        )
    ext = m.group(2)

    disks_root = await _get_disks_root()
    diskmap = _get_diskmap(disks_root)
    if drive not in diskmap:
        raise ValueError(
            f"drive {drive} not found in diskmap.json "
            f"(available: {sorted(diskmap.keys())})"
        )
    target_path = os.path.join(disks_root, diskmap[drive],
                               str(user), fname_upper)

    with open(target_path, "rb") as f:
        data = f.read()

    if text_mode is None:
        text_mode = ext in _TEXT_EXTS

    if text_mode:
        # Strip trailing Ctrl-Z(s) then normalize CR/LF -> LF.
        body = data.rstrip(b"\x1a")
        content = body.decode("ascii", errors="replace") \
                      .replace("\r\n", "\n").replace("\r", "\n")
    else:
        content = data.hex()

    return {
        "path": target_path,
        "size": len(data),
        "text_mode": text_mode,
        "content": content,
    }


@mcp.tool()
async def cpm_list_files(drive: str, user: int) -> dict:
    """List files in a CP/M drive's user area (host-side directory
    listing of <disks_root>/<unpacked-dir>/<user>/). Only regular
    files are reported — fdcServer metadata files like $ATTR and
    $BOOT live at the .unpacked root, not inside user folders, so
    they don't appear here.

    Args:
        drive:  Single letter, A-P. Looked up in diskmap.json.
        user:   CP/M user-area number 0-15.

    Returns:
        path    — absolute host path of the user folder
        files   — list of dicts: name (8.3 uppercase), size (bytes),
                  mtime (ISO 8601 local). Sorted by name.
    """
    drive = drive.upper()
    if not (len(drive) == 1 and "A" <= drive <= "P"):
        raise ValueError(f"drive must be a single letter A-P, got {drive!r}")
    if not (0 <= user <= 15):
        raise ValueError(f"user must be 0-15, got {user}")

    disks_root = await _get_disks_root()
    diskmap = _get_diskmap(disks_root)
    if drive not in diskmap:
        raise ValueError(
            f"drive {drive} not found in diskmap.json "
            f"(available: {sorted(diskmap.keys())})"
        )
    target_dir = os.path.join(disks_root, diskmap[drive], str(user))

    files = []
    if os.path.isdir(target_dir):
        for entry in sorted(os.listdir(target_dir)):
            full = os.path.join(target_dir, entry)
            if not os.path.isfile(full):
                continue
            st = os.stat(full)
            mtime = datetime.datetime.fromtimestamp(st.st_mtime).isoformat()
            files.append({
                "name": entry,
                "size": st.st_size,
                "mtime": mtime,
            })
    return {"path": target_dir, "files": files}


@mcp.tool()
async def cpm_mount(
    drive: str,
    image: Optional[str],
    refresh: bool = False,
) -> dict:
    """Change which .unpacked directory or .dsk image is mounted on a
    given drive. Updates <disks_root>/diskmap.json on the host;
    fdcServer's watcher picks up the file change and rebuilds its
    mount table from the new layout.

    **Refresh hazard.** Same as cpm_upload_file: `refresh=True` POSTs
    /reload to fdcServer. /reload while CP/M is running halts the
    system with the `■∙■■∙∙∙■ / [B1]` LED pattern (BDOS sees the
    drives change underneath it). Default is `refresh=False`. Only
    pass `refresh=True` when CP/M is not running, or before booting.

    Args:
        drive:   Single letter, A-P. Case-folded uppercase.
        image:   The .unpacked folder name or .dsk filename to mount
                 (relative to disks_root). Pass null/None to UNMOUNT
                 the drive (removes it from diskmap.json).
        refresh: False (default) trusts fdcServer's watcher to notice
                 the diskmap.json change. True POSTs /reload — only
                 safe before CP/M boots.

    Returns:
        diskmap        — the new diskmap.json contents (post-update)
        previous       — what was mounted on this drive before
                         (or None if the drive was unmounted)
        fdc_reloaded   — True if refresh=True and /reload returned 2xx
        warnings       — list of strings; populated when refresh=True
                         or when the named image doesn't exist on disk.
    """
    drive = drive.upper()
    if not (len(drive) == 1 and "A" <= drive <= "P"):
        raise ValueError(f"drive must be a single letter A-P, got {drive!r}")

    disks_root = await _get_disks_root()
    diskmap_path = os.path.join(disks_root, "diskmap.json")
    with open(diskmap_path, "r", encoding="utf-8") as f:
        diskmap = json.load(f)

    previous = diskmap.get(drive)
    warnings: list[str] = []

    if image is None:
        diskmap.pop(drive, None)
    else:
        candidate = os.path.join(disks_root, image)
        if not (os.path.isdir(candidate) or os.path.isfile(candidate)):
            warnings.append(
                f"image {image!r} not found at {candidate}; mount "
                f"recorded in diskmap.json anyway but fdcServer will "
                f"fail to serve the drive until the file/folder exists."
            )
        diskmap[drive] = image

    with open(diskmap_path, "w", encoding="utf-8") as f:
        json.dump(diskmap, f, indent=2)
        f.write("\n")

    fdc_reloaded = False
    if refresh:
        fdc_reloaded = await _fdc_reload()
        warnings.append(
            "refresh=True POSTed /reload to fdcServer; halts a running "
            "CP/M with [B1]. Only safe before CP/M is booted."
        )

    return {
        "diskmap": diskmap,
        "previous": previous,
        "fdc_reloaded": fdc_reloaded,
        "warnings": warnings,
    }


@mcp.tool()
async def disks_root() -> dict:
    """Return the absolute host path of the .unpacked disk-image tree
    fdcServer is using. Exposed as a top-level tool for diagnostics
    and for callers that want to do their own disk operations.
    Cached after first call; restart the bridge to refresh."""
    return {"path": await _get_disks_root()}


@mcp.tool()
async def disk_timing(on: Optional[bool] = None) -> dict:
    """Real-drive disk timing for the IMSAI FIF (DISK_DISPLAY.md): seeks,
    head load and rotation take as long as on a real 8" drive. With no
    argument, report {available, timing}; with `on`, switch it. Live and
    safe at any moment; the profile file is not changed. Only with
    FIF = internal (fdcServer has its own switch)."""
    await ensure_connected()
    if on is None:
        return await client.rpc("disk.timing.get")
    return await client.rpc("disk.timing.set", {"on": on})


@mcp.tool()
async def disk_activity(n: int = 16) -> dict:
    """The disk activity record: running totals (reads, writes,
    formats, seeks) and the newest n (max 256) sector accesses, oldest
    first, each with cpu cycles, card, unit, op, cyl, head, sec, dma
    (-1 = programmed I/O) and the controller's result code. MON> DISK
    shows the same as text."""
    await ensure_connected()
    return await client.rpc("disk.activity", {"n": n})


@mcp.tool()
async def dazzler_snapshot() -> dict:
    """Return the live DAZZLER register shadow: enable flag, mode
    byte (port 0F), FBBASE (the program's actual 512-byte-aligned
    base, not a guess), the port 0E read byte (mixes enable and
    active-scan flag), and the 2 KB framebuffer at FBBASE as a hex
    string. For a rendered PNG, use dazzler_screenshot instead."""
    await ensure_connected()
    return await client.rpc("dazzler.state")


# DAZZLER 16-color palette as (R, G, B, A) tuples — same dim/bright
# scheme dazzler-display uses, including the "entry 8 is also BLACK"
# Cromemco quirk that the d128b.mac docs mention.
_DZ_PALETTE = [
    (0x00, 0x00, 0x00, 0xFF),  # 0 BLACK
    (0x80, 0x00, 0x00, 0xFF),  # 1 DRED
    (0x00, 0x80, 0x00, 0xFF),  # 2 DGREEN
    (0x80, 0x80, 0x00, 0xFF),  # 3 DYELLOW
    (0x00, 0x00, 0x80, 0xFF),  # 4 DBLUE
    (0x80, 0x00, 0x80, 0xFF),  # 5 DPURPLE
    (0x00, 0x80, 0x80, 0xFF),  # 6 DCYAN
    (0x80, 0x80, 0x80, 0xFF),  # 7 GREY
    (0x00, 0x00, 0x00, 0xFF),  # 8 also BLACK
    (0xFF, 0x00, 0x00, 0xFF),  # 9 BRED
    (0x00, 0xFF, 0x00, 0xFF),  # 10 BGREEN
    (0xFF, 0xFF, 0x00, 0xFF),  # 11 BYELLOW
    (0x00, 0x00, 0xFF, 0xFF),  # 12 BBLUE
    (0xFF, 0x00, 0xFF, 0xFF),  # 13 BPURPLE
    (0x00, 0xFF, 0xFF, 0xFF),  # 14 BCYAN
    (0xFF, 0xFF, 0xFF, 0xFF),  # 15 WHITE
]

# X4 (128x128 mono) bit layout within a 4x2 block byte. Indexed by
# (dzy & 1) * 4 + (dzx & 3). Even line: D0 D1 D4 D5; odd line: D2 D3
# D6 D7. Mirrors dazzler-display's BITMASK_X4.
_BITMASK_X4 = [0x01, 0x02, 0x10, 0x20,
               0x04, 0x08, 0x40, 0x80]


def _dz_mode_index(mode: int) -> int:
    """Mirrors dazzler-display's mode_index_for(): bit 6 (X4) wins
    and forces 128x128 mono; otherwise bits 5+4 select among 32-mono
    (00), 32-color (01), 64-mono (10), 64-color (11)."""
    if mode & 0x40:
        return 4   # 128x128 mono
    return (mode >> 4) & 3


def _decode_dazzler(fb: bytes, mode: int):
    """Decode the 2KB DAZZLER framebuffer into a (width, height,
    pixels) tuple. pixels is a flat bytearray of R,G,B,A bytes in
    row-major top-to-bottom order, suitable for direct PNG IDAT
    after row-prefix filtering."""
    idx = _dz_mode_index(mode)
    if idx == 0:    # 32x32 mono
        w = h = 32
        fg = _DZ_PALETTE[mode & 0x0F]
        bg = _DZ_PALETTE[0]
        pix = bytearray(w * h * 4)
        for y in range(32):
            for x in range(32):
                byte = fb[y * 16 + (x >> 1)]
                nib = (byte >> 4) if (x & 1) else (byte & 0x0F)
                rgba = fg if nib else bg
                o = (y * w + x) * 4
                pix[o:o + 4] = bytes(rgba)
        return w, h, pix, "32x32 mono"
    if idx == 1:    # 32x32 color
        w = h = 32
        pix = bytearray(w * h * 4)
        for y in range(32):
            for x in range(32):
                byte = fb[y * 16 + (x >> 1)]
                color = (byte >> 4) if (x & 1) else (byte & 0x0F)
                o = (y * w + x) * 4
                pix[o:o + 4] = bytes(_DZ_PALETTE[color])
        return w, h, pix, "32x32 color"
    if idx == 2:    # 64x64 mono
        w = h = 64
        fg = _DZ_PALETTE[mode & 0x0F]
        bg = _DZ_PALETTE[0]
        pix = bytearray(w * h * 4)
        for y in range(64):
            yo = 1024 if (y & 32) else 0
            ly = y & 31
            for x in range(64):
                xo = 512 if (x & 32) else 0
                lx = x & 31
                byte = fb[xo + yo + ly * 16 + (lx >> 1)]
                nib = (byte >> 4) if (lx & 1) else (byte & 0x0F)
                rgba = fg if nib else bg
                o = (y * w + x) * 4
                pix[o:o + 4] = bytes(rgba)
        return w, h, pix, "64x64 mono"
    if idx == 3:    # 64x64 color
        w = h = 64
        pix = bytearray(w * h * 4)
        for y in range(64):
            yo = 1024 if (y & 32) else 0
            ly = y & 31
            for x in range(64):
                xo = 512 if (x & 32) else 0
                lx = x & 31
                byte = fb[xo + yo + ly * 16 + (lx >> 1)]
                color = (byte >> 4) if (lx & 1) else (byte & 0x0F)
                o = (y * w + x) * 4
                pix[o:o + 4] = bytes(_DZ_PALETTE[color])
        return w, h, pix, "64x64 color"
    # idx == 4: 128x128 mono X4
    w = h = 128
    fg = _DZ_PALETTE[mode & 0x0F]
    bg = _DZ_PALETTE[0]
    pix = bytearray(w * h * 4)
    for y in range(128):
        yo = 1024 if (y & 64) else 0
        dzy = y & 63
        for x in range(128):
            xo = 512 if (x & 64) else 0
            dzx = x & 63
            byte_off = xo + yo + (dzx >> 2) + ((dzy & 0xFE) << 3)
            bit_idx = ((dzy & 1) << 2) | (dzx & 3)
            on = fb[byte_off] & _BITMASK_X4[bit_idx]
            rgba = fg if on else bg
            o = (y * w + x) * 4
            pix[o:o + 4] = bytes(rgba)
    return w, h, pix, "128x128 mono"


def _encode_png(width: int, height: int, rgba: bytes,
                scale: int = 1) -> bytes:
    """Minimal PNG encoder. RGBA8 (color type 6, bit depth 8). Each
    PNG row is prefixed with a one-byte filter type (0 = None) per
    spec. scale is a nearest-neighbor pixel multiplier so a 32x32
    framebuffer renders at 128x128 / 256x256 / 512x512 — easier to
    look at than the raw 32-pixel grid. zlib with default level for
    IDAT compression. ~30 lines, no Pillow dependency."""
    if scale < 1:
        scale = 1
    out_w = width * scale
    out_h = height * scale

    # Build the raw scanlines for the scaled image.
    raw = bytearray()
    for y in range(height):
        row_in = rgba[y * width * 4: (y + 1) * width * 4]
        # Horizontal scaling: repeat each 4-byte pixel `scale` times.
        if scale == 1:
            row_out = row_in
        else:
            scaled = bytearray(out_w * 4)
            for x in range(width):
                px = row_in[x * 4: x * 4 + 4]
                base = x * scale * 4
                for k in range(scale):
                    scaled[base + k * 4: base + k * 4 + 4] = px
            row_out = bytes(scaled)
        # Vertical scaling: each scanline is repeated `scale` times,
        # each prefixed with the filter byte 0.
        for _ in range(scale):
            raw.append(0)
            raw.extend(row_out)

    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    # PNG signature.
    sig = b"\x89PNG\r\n\x1a\n"
    # IHDR: width, height, bit depth, color type, compression, filter, interlace.
    ihdr = struct.pack(">IIBBBBB", out_w, out_h, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), 9)
    iend = b""
    return sig + chunk(b"IHDR", ihdr) + chunk(b"IDAT", idat) + chunk(b"IEND", iend)


def _bmp_to_png(data: bytes) -> bytes:
    """Convert an uncompressed 32-bpp BMP (what SDL_SaveBMP writes for an
    ARGB8888 surface - bottom-up rows, BGRA) to PNG via _encode_png.
    Reverses rows to top-down, swaps BGRA->RGBA, forces alpha opaque."""
    if data[:2] != b"BM":
        raise ValueError("not a BMP")
    offset = struct.unpack_from("<I", data, 10)[0]
    width = struct.unpack_from("<i", data, 18)[0]
    height = struct.unpack_from("<i", data, 22)[0]
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp != 32:
        raise ValueError(f"expected a 32-bpp BMP, got {bpp}-bpp")
    h = abs(height)
    rowsize = width * 4
    pix = data[offset:offset + rowsize * h]
    if height > 0:                       # bottom-up: reverse row order
        rows = [pix[i * rowsize:(i + 1) * rowsize] for i in range(h)]
        src = b"".join(reversed(rows))
    else:
        src = pix
    rgba = bytearray(len(src))            # BGRA -> RGBA (C-speed strided copy)
    rgba[0::4] = src[2::4]               # R <- B
    rgba[1::4] = src[1::4]               # G
    rgba[2::4] = src[0::4]               # B <- R
    rgba[3::4] = b"\xff" * (len(src) // 4)
    return _encode_png(width, h, bytes(rgba), scale=1)


@mcp.tool()
async def dazzler_screenshot(scale: int = 4) -> Image:
    """Render the current DAZZLER frame as a PNG and return it as
    an image visible in the conversation. The DAZZLER mode register
    selects the resolution (32x32, 64x64, or 128x128) and color vs.
    monochrome; the framebuffer is read from the program's actual
    FBBASE. `scale` (default 4) is a nearest-neighbor multiplier so
    a 32x32 grid renders at 128x128, 64x64 at 256x256, etc — easier
    to inspect than the raw pixel grid. Use scale=1 for the native
    framebuffer dimensions."""
    await ensure_connected()
    state = await client.rpc("dazzler.state")
    fb_hex = state.get("framebuffer", "")
    fb = bytes.fromhex(fb_hex)
    if len(fb) < 2048:
        fb = fb + bytes(2048 - len(fb))
    mode = int(state.get("mode", 0))
    w, h, pix, mode_name = _decode_dazzler(fb, mode)
    png = _encode_png(w, h, bytes(pix), scale=max(1, int(scale)))
    return Image(data=png, format="png")


# ---- IMSAI VIO (VIO_CARD.md) ------------------------------------------
# The screen lives in cpmemu's memory (2K at the card's base, F000), so
# the bridge draws it itself from vio.state, as it does the DAZZLER. The
# character ROM is read from vio-display's own source (one copy only).

_VIO_CHARSET_H = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                              "..", "..", "vio-display", "src", "vio_charset.h")
_vio_cs = None


def _vio_charset():
    """256 glyphs x 10 rows; bit 6 of each row byte is the leftmost dot."""
    global _vio_cs
    if _vio_cs is None:
        rows = re.findall(r"\{ (0x[0-9A-Fa-f]{2}(?:, 0x[0-9A-Fa-f]{2}){9}) \}",
                          open(_VIO_CHARSET_H, encoding="utf-8").read())
        if len(rows) != 256:
            raise RuntimeError(f"{_VIO_CHARSET_H}: found {len(rows)} glyphs, want 256")
        _vio_cs = [[int(v, 16) for v in r.split(", ")] for r in rows]
    return _vio_cs


_VIO_MODES = {0: "blank", 1: "upper 128 + reverse", 2: "lower 128 + reverse",
              3: "all 256"}


def _vio_cells(state: dict):
    """(latch, cols, rows, [(glyph, reversed) per cell]) as the board
    shows them: mode 01 = glyph 80|c, mode 10 = glyph c&7F, bit 7 reverses
    in both; mode 11 = all 256 glyphs, no per-character reverse; VIDREV
    (latch bit 4) reverses the whole screen."""
    latch = int(state.get("latch", 0)) & 0x1F
    ram = bytes.fromhex(state.get("ram", ""))
    ram = ram + bytes(2048 - len(ram))
    cols = 40 if latch & 1 else 80
    rows = 12 if latch & 2 else 24
    mode = (latch >> 2) & 3
    vidrev = (latch >> 4) & 1
    cells = []
    for i in range(cols * rows):
        c = ram[i]
        if mode == 1:
            glyph, rev = 0x80 | (c & 0x7F), c >> 7
        elif mode == 2:
            glyph, rev = c & 0x7F, c >> 7
        else:
            glyph, rev = c, 0
        cells.append((glyph, rev ^ vidrev))
    return latch, cols, rows, cells


@mcp.tool()
async def vio_text() -> dict:
    """Read the IMSAI VIO screen as text: one string per screen row (80 x
    24, or 40 columns / 12 lines as the mode sets), with the mode, whether
    the whole screen is reversed, and the firmware's cursor (row, col;
    meaningful while the VIO firmware drives the screen - CP/M on the
    imsai-vio profile does). Letters and digits come out as themselves;
    a block-graphics or line-drawing glyph is '#', a blank one ' '; a
    blanked screen (mode 00) gives empty rows. 'reversed' lists the
    (row, col) of characters shown reversed (the firmware's cursor is
    one). Needs VIO = on in the running profile. For the picture, use
    vio_screenshot."""
    await ensure_connected()
    state = await client.rpc("vio.state")
    latch, cols, rows, cells = _vio_cells(state)
    mode = (latch >> 2) & 3
    cs = _vio_charset()
    lines, rev_cells = [], []
    for r in range(rows):
        line = []
        for col in range(cols):
            glyph, rev = cells[r * cols + col]
            if mode == 0:
                ch = " "
            elif glyph < 0x80 and 0x20 <= glyph < 0x7F:
                ch = chr(glyph)
            else:
                ch = "#" if any(cs[glyph]) else " "
            if mode in (1, 2) and rev ^ ((latch >> 4) & 1):  # its own bit 7
                rev_cells.append([r, col])
            line.append(ch)
        lines.append("".join(line).rstrip())
    return {
        "mode": _VIO_MODES[mode],
        "columns": cols,
        "lines": rows,
        "screen_reversed": bool((latch >> 4) & 1),
        "latch": f"{latch:02X}",
        "cursor": [int(state.get("cursor_row", 0)), int(state.get("cursor_col", 0))],
        "reversed": rev_cells,
        "text": lines,
    }


@mcp.tool()
async def vio_screenshot(scale: int = 1) -> Image:
    """Render the IMSAI VIO screen as a PNG and return it as an image in
    the conversation. The picture is 560 x 480: 80 x 24 characters of 7 x
    10 dots, each scan line drawn twice so the shape matches the 4:3
    monitor (40-column and 12-line modes double the dots, as the board
    does). White on dark grey, as vio-display's default; a blanked screen
    is black. Drawn from cpmemu's memory, so vio-display need not be
    running. `scale` is a nearest-neighbour multiplier. Needs VIO = on."""
    await ensure_connected()
    state = await client.rpc("vio.state")
    latch, cols, rows, cells = _vio_cells(state)
    mode = (latch >> 2) & 3
    W, H = 560, 480
    fg, bg = b"\xff\xff\xff\xff", b"\x30\x30\x30\xff"
    if mode == 0:
        pix = b"\x00\x00\x00\xff" * (W * H)
    else:
        cs = _vio_charset()
        dw, dh = (2 if cols == 40 else 1), (2 if rows == 12 else 1)
        out = bytearray(W * H * 4)
        for r in range(rows):
            for col in range(cols):
                glyph, rev = cells[r * cols + col]
                for gy in range(10):
                    bits = cs[glyph][gy]
                    for yy in range(dh * 2):           # x2: the scan doubling
                        y = ((r * 10 + gy) * dh) * 2 + yy
                        base = y * W * 4
                        for gx in range(7):
                            lit = ((bits >> (6 - gx)) & 1) ^ rev
                            px = fg if lit else bg
                            for xx in range(dw):
                                x = (col * 7 + gx) * dw + xx
                                out[base + x * 4: base + x * 4 + 4] = px
        pix = bytes(out)
    png = _encode_png(W, H, pix, scale=max(1, int(scale)))
    return Image(data=png, format="png")


# ---- ProcTech VDM-1 (VDM1_CARD.md) -------------------------------------
# Like the VIO: the 1K screen is in cpmemu's memory (CC00 by default), so
# the bridge draws it from vdm.state with vdm-display's own character
# ROMs, by the same rules as vdm-display (and tests/vdm/vdm_picture.py).

_VDM_CHARSET_H = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                              "..", "..", "vdm-display", "src", "vdm_charset.h")
_vdm_cs = None
_VDM_VIDEO = ("normal", "reverse", "off", "off")
_VDM_CURSOR = ("steady", "blink", "off", "off")
_VDM_CONTROL = ("show", "show-crvt", "blank-crvt", "cursor-only")
_VDM_ROM = ("6574", "6575", "6576", "6576")


def _vdm_charset():
    """3 ROMs (6574, 6575, 6576) x 128 glyphs x 12 rows; bit 6 of each
    row byte is the leftmost of the 7 glyph dots."""
    global _vdm_cs
    if _vdm_cs is None:
        rows = re.findall(r"\{ (0x[0-9A-Fa-f]{2}(?:, 0x[0-9A-Fa-f]{2}){11}) \}",
                          open(_VDM_CHARSET_H, encoding="utf-8").read())
        if len(rows) != 384:
            raise RuntimeError(f"{_VDM_CHARSET_H}: found {len(rows)} glyphs, want 384")
        rows = [[int(v, 16) for v in r.split(", ")] for r in rows]
        _vdm_cs = [rows[i * 128:(i + 1) * 128] for i in range(3)]
    return _vdm_cs


def _vdm_screen(state: dict):
    """The 16 screen rows top to bottom. A row under the window shade is
    None; otherwise (memory line, [(code, bit7, glyph shown, blank) x
    64]); a blank cell is dark, bit 7 or not.
    Row y >= F shows memory line (B + y - F) mod 16 (F, B = the port
    byte's high and low nibbles). With the control switch off 'show', a
    CR blanks the rest of its line and a VT the rest of the screen, from
    the next cell; 'blank-crvt' hides every control character's glyph,
    'cursor-only' every glyph."""
    ram = bytes.fromhex(state.get("ram", ""))
    ram = ram + bytes(1024 - len(ram))
    sw = int(state.get("switches", 0))
    ctl = (sw >> 4) & 3
    pb = int(state.get("port_byte", 0)) & 0xFF
    f, b = pb >> 4, pb & 15
    rows, vt_seen = [], False
    for y in range(16):
        if y < f:
            rows.append(None)
            continue
        line = (b + y - f) % 16
        blank, cells = vt_seen, []
        for x in range(64):
            byte = ram[line * 64 + x]
            code = byte & 0x7F
            is_ctrl = (code & 0x60) == 0
            shown = not blank and not (ctl == 3 or (ctl == 2 and is_ctrl))
            cells.append((code, byte >> 7, shown, blank))
            if ctl != 0 and is_ctrl:
                if code == 0x0D:
                    blank = True
                elif code == 0x0B:
                    blank = vt_seen = True
        rows.append((line, cells))
    return rows


@mcp.tool()
async def vdm_text() -> dict:
    """Read the Processor Technology VDM-1 screen as text: 16 strings of
    up to 64 characters, top to bottom as the screen shows them (the
    port byte's start line and window shade applied, so a scrolled
    screen reads in order). Printable characters come out as themselves;
    a control character's glyph is '#' (or ' ' if hidden by the control
    switch); a row under the window shade, or blanked by a CR or VT, is
    empty. 'memory_lines' gives the memory line (0-15) each screen row
    shows (-1 under the shade). 'marked' lists the (row, col) of
    characters with bit 7 set - shown inverted, which is how CUTER and
    most VDM software draw the cursor, unless the cursor switch is off.
    Also returns the port byte and the switches. Needs VDM = on in the
    running profile. For the picture, use vdm_screenshot."""
    await ensure_connected()
    state = await client.rpc("vdm.state")
    sw = int(state.get("switches", 0))
    pb = int(state.get("port_byte", 0)) & 0xFF
    cs = _vdm_charset()[min((sw >> 6) & 3, 2)]
    video = _VDM_VIDEO[sw & 3]
    lines, mem_lines, marked = [], [], []
    for y, row in enumerate(_vdm_screen(state)):
        if row is None:
            lines.append("")
            mem_lines.append(-1)
            continue
        line, cells = row
        mem_lines.append(line)
        out = []
        for x, (code, bit7, shown, _) in enumerate(cells):
            if bit7:
                marked.append([y, x])
            if video == "off" or not shown:
                out.append(" ")
            elif 0x20 <= code < 0x7F:
                out.append(chr(code))
            else:
                out.append("#" if any(cs[code]) else " ")
        lines.append("".join(out).rstrip())
    return {
        "port_byte": f"{pb:02X}",
        "start_line": pb & 15,
        "shade_rows": pb >> 4,
        "video": video,
        "cursor": _VDM_CURSOR[(sw >> 2) & 3],
        "control": _VDM_CONTROL[(sw >> 4) & 3],
        "charset": _VDM_ROM[(sw >> 6) & 3],
        "memory_lines": mem_lines,
        "marked": marked,
        "text": lines,
    }


@mcp.tool()
async def vdm_screenshot(scale: int = 1) -> Image:
    """Render the Processor Technology VDM-1 screen as a PNG and return it
    as an image in the conversation. The picture is 576 x 416: 64 x 16
    cells of 9 x 13 dots (7 x 12 glyph dots), each scan line drawn twice
    so the shape is near the TV's 4:3. White on dark grey, as
    vdm-display's default; the switches apply (reverse video, video off
    = black, the bit-7 cursor inverted in its on phase, CR/VT blanking).
    Rows under the window shade are blank (background colour). Drawn from cpmemu's memory, so
    vdm-display need not be running. `scale` is a nearest-neighbour
    multiplier. Needs VDM = on."""
    await ensure_connected()
    state = await client.rpc("vdm.state")
    sw = int(state.get("switches", 0))
    W, H = 576, 416
    fg, bg = b"\xff\xff\xff\xff", b"\x30\x30\x30\xff"
    if _VDM_VIDEO[sw & 3] == "reverse":
        fg, bg = bg, fg
    if _VDM_VIDEO[sw & 3] == "off":
        out = bytearray(b"\x00\x00\x00\xff" * (W * H))
    else:
        out = bytearray(bg * (W * H))
        cs = _vdm_charset()[min((sw >> 6) & 3, 2)]
        inv_on = _VDM_CURSOR[(sw >> 2) & 3] != "off"
        for y, row in enumerate(_vdm_screen(state)):
            if row is None:
                continue
            for x, (code, bit7, shown, blank) in enumerate(row[1]):
                inv = bit7 and inv_on and not blank
                for sy in range(13):
                    bits = cs[code][sy - 1] if (shown and sy) else 0
                    line = bytearray()
                    for sx in range(9):
                        d = sx < 7 and (bits >> (6 - sx)) & 1 == 1
                        line += fg if (d ^ inv) else bg
                    for yy in range(2):
                        pos = ((y * 13 + sy) * 2 + yy) * W * 4 + x * 9 * 4
                        out[pos:pos + 36] = line
    png = _encode_png(W, H, bytes(out), scale=max(1, int(scale)))
    return Image(data=png, format="png")


@mcp.tool()
async def tek_screenshot(timeout_s: float = 8.0) -> Image:
    """Capture the current tek-display storage-tube screen as a PNG and
    return it as an image in the conversation - the Tek equivalent of
    dazzler_screenshot.

    The Tek pixels live in tek-display (a separate process), not in
    cpmemu, so this works out-of-band: it drops a 'tek-shot.req' trigger
    file next to tek-display.exe; a capture-capable tek-display notices
    it (polls a few times a second), saves the storage tube (plot only,
    no HUD) to 'tek-shot.bmp', and touches 'tek-shot.ok' when done. We
    wait for the marker, then decode the BMP to PNG.

    Requires: a running tek-display window built with the external-
    capture trigger. tek-display.exe is assumed to live one level up
    from the disks tree. Returns the active canvas (1024x780 default, or
    1024x1024 in --TEK1024/--square mode)."""
    tek_dir = os.path.dirname(await _get_disks_root())
    req = os.path.join(tek_dir, "tek-shot.req")
    okf = os.path.join(tek_dir, "tek-shot.ok")
    bmp = os.path.join(tek_dir, "tek-shot.bmp")
    for p in (req, okf, bmp):
        try:
            os.remove(p)
        except FileNotFoundError:
            pass
    with open(req, "wb"):                # fire the trigger
        pass
    deadline = time.time() + max(1.0, float(timeout_s))
    while time.time() < deadline:
        if os.path.exists(okf):
            break
        await asyncio.sleep(0.1)
    else:
        raise RuntimeError(
            "tek-display did not produce tek-shot.ok within "
            f"{timeout_s}s - is a capture-capable tek-display window "
            "running? (rebuild tek-display if it predates the trigger.)")
    with open(bmp, "rb") as f:
        png = _bmp_to_png(f.read())
    return Image(data=png, format="png")


@mcp.tool()
async def monitor_state() -> dict:
    """Report whether the emulator is currently parked at the MON>
    prompt. Returns {in_monitor (bool), halted (bool), pc (int)}.

    Use this before sending monitor commands: if in_monitor is false,
    call monitor_break() first to drop the CPU into MON>. If true,
    you can start sending commands via monitor_command() directly."""
    await ensure_connected()
    return await client.rpc("monitor.state")


# Bytes that mark the MON> prompt is ready to accept input. The monitor
# always prints "MON> " (5 chars, trailing space) at the start of a new
# input cycle. The bridge waits for this to know a command's output is
# complete and the monitor is ready for the next one.
_MON_PROMPT = "MON> "


async def _drain_monitor_output() -> None:
    """Best-effort: discard any monitor.output events buffered before
    we're about to start a fresh capture. Same trick console_read uses
    to avoid leaking earlier commands' tails into this command's text."""
    client.event_queues.pop("monitor.output", None)
    client.event_queues.pop("monitor.entered", None)
    client.event_queues.pop("monitor.exited", None)


async def _collect_monitor_text(
    deadline: float,
    stop_on_prompt: bool = True,
    stop_on_exit: bool = True,
) -> tuple[str, str, bool]:
    """Pump monitor.output / monitor.exited events into a string until
    either the MON> prompt re-appears at end of buffer (stop_on_prompt),
    the monitor exits (stop_on_exit — e.g. GO was issued), or the
    deadline fires. Returns (text, stop_reason, returned_to_prompt).

    stop_reason ∈ {'prompt', 'exited', 'timeout'}."""
    buf = bytearray()
    while True:
        remaining = deadline - time.time()
        if remaining <= 0:
            return (buf.decode("ascii", errors="replace"),
                    "timeout", False)
        # Race monitor.output and monitor.exited — whichever arrives
        # first wins this iteration. The exit event is rare (one per
        # GO/QUIT); output is high-frequency, so poll exit cheaply.
        if stop_on_exit and client.event_queues.get("monitor.exited"):
            client.event_queues["monitor.exited"].pop(0)
            return (buf.decode("ascii", errors="replace"),
                    "exited", True)
        ev = await client.next_event("monitor.output",
                                     timeout=min(0.2, remaining))
        if ev is not None:
            buf.append(ev.get("byte", 0))
        text = buf.decode("ascii", errors="replace")
        if stop_on_prompt and text.endswith(_MON_PROMPT):
            return (text, "prompt", True)


@mcp.tool()
async def monitor_break(timeout_s: float = 5.0) -> dict:
    """Drop the CPU into the MON> prompt — programmatic equivalent of
    pressing Ctrl-\\ at the local CMD window. Pauses the running CP/M
    session at the next instruction boundary, prints the monitor banner,
    and returns when MON> is ready for input.

    If the CPU is already in MON> (halt, breakpoint, prior break), this
    is a no-op — returns immediately with banner="" and the existing
    state.

    Args:
        timeout_s: max wait for the MON> prompt after the break is
                   armed. Default 5s; bump if the CPU is in a slow
                   I/O wait that takes longer to reach a batch
                   boundary.

    Returns:
        already_in_monitor — True if the CPU was already paused at MON>
        banner             — captured monitor banner text ("" if already in)
        state              — {in_monitor, halted, pc} after the call
    """
    await ensure_connected()
    # Subscribe up front so we don't miss the entered/output events.
    await client.rpc("events.subscribe",
                     {"topics": ["monitor.output", "monitor.entered",
                                 "monitor.exited"]})

    state = await client.rpc("monitor.state")
    if state.get("in_monitor"):
        return {"already_in_monitor": True, "banner": "", "state": state}

    await _drain_monitor_output()
    await client.rpc("monitor.break")

    # Wait for monitor.entered as the positive signal that the break
    # took effect, then keep collecting bytes until the MON> prompt.
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        ev = await client.next_event("monitor.entered", timeout=0.2)
        if ev is not None:
            break
    else:
        return {"already_in_monitor": False,
                "banner": "",
                "state": await client.rpc("monitor.state"),
                "error": "timeout waiting for monitor.entered"}

    text, _why, _ok = await _collect_monitor_text(deadline)
    return {"already_in_monitor": False,
            "banner": text,
            "state": await client.rpc("monitor.state")}


@mcp.tool()
async def monitor_command(command: str, timeout_s: float = 30.0) -> dict:
    """Send one command line to the MON> prompt and capture its output.

    The CPU must already be at MON> (call monitor_break first if it's
    running CP/M, or check with monitor_state). Commands use the
    monitor's prefix-match scheme — `RE`, `REG`, `REGISTER`, `EX 0100`,
    `DI F800 +6`, `LOGIO 19 19_H.TXT`, etc. See MONITOR.md for the full
    set.

    Two ways this returns:
      - The command kept us in MON> (most commands). Output is captured
        up to and including the next MON> prompt; stop_reason='prompt'.
      - The command exited MON> back to running CP/M (GO, Q). Output is
        captured up to monitor.exited; stop_reason='exited'.

    Args:
        command:    the command line to send (no trailing CR — added).
        timeout_s:  max wait. Some MON> commands (TRACE on a slow file,
                    SEARCH over 64K) take a while. Default 30s.

    Returns:
        text                — captured output
        stop_reason         — 'prompt' | 'exited' | 'timeout'
        returned_to_prompt  — True if stop_reason in ('prompt','exited')
        state               — {in_monitor, halted, pc} after the call
        elapsed_s           — wall-time taken
    """
    await ensure_connected()
    await client.rpc("events.subscribe",
                     {"topics": ["monitor.output", "monitor.exited"]})

    await _drain_monitor_output()
    # Inject the command + CR. tty_inject feeds the same rx_buf the
    # local keyboard does, so MON's mon_readline echo will mirror the
    # bytes back via monitor.output — that's how we see the user's
    # typing in the captured text.
    line = command + "\r"
    hex_str = "".join(f"{ord(c):02x}" for c in line)
    await client.rpc("console.input", {"bytes": hex_str})

    started = time.time()
    deadline = started + timeout_s
    text, stop_reason, returned = await _collect_monitor_text(deadline)
    state = await client.rpc("monitor.state")
    return {
        "text": text,
        "stop_reason": stop_reason,
        "returned_to_prompt": returned,
        "state": state,
        "elapsed_s": round(time.time() - started, 3),
    }


@mcp.tool()
async def monitor_exit(timeout_s: float = 5.0) -> dict:
    """Resume the CPU from MON> by issuing GO. Returns when the monitor
    has exited (monitor.exited event fires) or the timeout expires.

    No-op (returns immediately) if the CPU isn't currently at MON>.

    Args:
        timeout_s: max wait for monitor.exited.

    Returns:
        was_in_monitor — True if a GO was actually sent
        text           — captured output between GO submission and exit
        state          — {in_monitor, halted, pc} after the call
    """
    await ensure_connected()
    state = await client.rpc("monitor.state")
    if not state.get("in_monitor"):
        return {"was_in_monitor": False, "text": "", "state": state}
    result = await monitor_command("GO", timeout_s=timeout_s)
    return {"was_in_monitor": True,
            "text": result.get("text", ""),
            "state": result.get("state", {})}


# ------------------------------------------------------------ entry

if __name__ == "__main__":
    mcp.run()
