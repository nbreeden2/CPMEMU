# mcp-bridge

MCP (Model Context Protocol) server that exposes CPMEMU as tools to
Claude Code. Connects to `cpmemu`'s control port (default
127.0.0.1:13760, JSON-RPC 2.0) and maps tool calls to control-protocol
requests.

The wire protocol (method dispatch, event topics, error codes) lives
in `../cpmemu/src/control.c` and `control.h` as the source of truth.

---

## What Claude gets

Once this is registered with Claude Code, tools like these show up as
first-class function calls:

| Tool | What it does |
|---|---|
| `cpu_state`, `cpu_set_register` | structured CPU inspection / poke |
| `cpu_step`, `cpu_run`, `cpu_run_until_stopped`, `cpu_pause`, `cpu_reset` | execution control |
| `memory_read`, `memory_write`, `memory_fill` | structured memory access |
| `breakpoint_set`, `breakpoint_clear`, `breakpoint_list` | debugger control |
| `console_send`, `console_read` | drive CP/M programs interactively |
| `cpm_run_program` | one-shot: type a command, capture output until CP/M prompts again |
| `cpm_compile_m80` | run M80, parse fatal-error count and flagged source lines |
| `cpm_link_l80` | run L80, parse `?`-prefixed errors and the data-range / bytes-free summary |
| `cpm_compile_bdsc` | run CC (BDS C), parse Error/Warning diagnostics |
| `cpm_upload_file` | write a host file into a CP/M drive (CR/LF + Ctrl-Z for text). Trusts fdcServer's file watcher on A:/B:/C:/D:; warns when uploading to I: (not watched in fdcServer 1.3.0) or when `refresh=True` is used (halts running CP/M with [B1]) |
| `disks_root` | return the host path of the .unpacked disk tree |
| `disk_timing` | show, or switch, the FIF's real-drive disk timing |
| `disk_activity` | disk access totals and the newest n sector accesses |
| `dazzler_snapshot`, `dazzler_screenshot` | grab a framebuffer (raw or rendered PNG) for visual tests |
| `vio_text`, `vio_screenshot` | the IMSAI VIO screen as text (rows, mode, firmware cursor, reversed cells) or as a PNG; drawn from cpmemu's memory, so vio-display need not run |
| `vdm_text`, `vdm_screenshot` | the ProcTech VDM-1 screen as text (16 rows in screen order with the scroll and window shade applied, the switches, the bit-7 cursor cells) or as a PNG; drawn from cpmemu's memory, so vdm-display need not run |
| `tek_screenshot` | the tek-display storage tube as a PNG |
| `monitor_state`, `monitor_break`, `monitor_command`, `monitor_exit` | streaming MON> session — see [MON> sessions](#mon-sessions) below |
| `emulator_version` | meta / health check |

Claude can now, for example:

- Write a block of 8080 machine code directly into RAM via
  `memory_write`, point PC at it via `cpu_set_register`, and step
  through with `cpu_step` — no typing into the interactive monitor.
- Send `DIR\r` to the CP/M console via `console_send`, collect the
  output via `console_read`, and parse it.
- Run a program to completion via `cpu_run_until_stopped(pc=0x0100,
  timeout_s=5)` and get a structured reason (halt / breakpoint /
  timeout) plus final register state.

---

## MON> sessions

`cpmemu` has a front-panel debug monitor (`MON>`) that's normally
entered by pressing **Ctrl-\\** at the local CMD window. While at MON>
the CPU is paused; commands like `REG`, `EX`, `DI`, `BR`, `LOGIO`, etc.
inspect and modify emulator state. Full reference: see
[`MONITOR.md`](../MONITOR.md) at the repo root.

The bridge exposes the same prompt over four MCP tools. **Both the
local CMD window and the bridge can drive the prompt simultaneously**
— input and output multiplex byte-for-byte. A human at the keyboard
and Claude on the socket share the same MON> the same way two terminals
on a multiplexer would.

### The four tools

| Tool | Purpose |
|---|---|
| `monitor_state()` | report `{in_monitor, halted, pc}`. Always cheap. Use this to decide whether you need to break in first. |
| `monitor_break()` | programmatic Ctrl-\\. Pauses the CPU and returns the MON> banner. No-op if already at MON>. |
| `monitor_command(cmd)` | send one command line, capture its output up to the next `MON> ` prompt (or until the monitor exits, for `GO` / `Q`). |
| `monitor_exit()` | send `GO`, resume the CPU. |

### Typical workflow

```python
# Pause whatever CP/M is doing and drop into MON>.
monitor_break()
# Run debug commands. Each returns captured output as a string.
monitor_command("REG")             # full register dump
monitor_command("EX 0100 +20")     # 32 bytes from 0100h
monitor_command("BR F800")         # set a breakpoint
monitor_command("LOGIO 19 19_H.TXT")  # start logging port 19h
# Resume CP/M.
monitor_exit()
```

### What works, what doesn't

- **Every MON> command is callable** by name through
  `monitor_command(...)`. Prefix-matching works (`RE` → REGISTER,
  `DI 100` → disassemble at 0x100). See `MONITOR.md` for the full
  command set.
- **Interactive commands** like `NEXT` (which reads SPACE / K / ESC
  keys mid-output) aren't ergonomic through `monitor_command` since
  one call expects one command. For step-debugging, use the structured
  `cpu_step` / `breakpoint_set` + `cpu_run_until_stopped` tools
  instead.
- **Don't call `monitor_command` while CP/M is running** — your bytes
  get fed to CP/M's SIO as keystrokes, not to MON>. Always call
  `monitor_state()` first if you're not sure, and `monitor_break()` if
  `in_monitor` is false.

### Events under the hood

Subscribe to topics directly via the protocol if you want to mirror
the prompt as it scrolls:

- `monitor.output` — one event per byte the monitor prints.
- `monitor.entered` — `{reason, pc}`, fires when MON> opens. Reason
  is `halt` / `breakpoint` / `break` / `power-on`.
- `monitor.exited` — `{pc}`, fires when GO / QUIT exits MON>.

`console.output` and `console.input` continue to track CP/M's SIO —
the two streams are cleanly separated.

---

## Prerequisites

- **Python 3.10+** (the `mcp` package requires it)
- **cpmemu.exe** running with `CONTROL_PORT` enabled (default)
- **Claude Code** (or another MCP client)

Install Python from python.org if you don't have it. `python --version`
should print 3.10 or later.

---

## Install

From a cmd prompt in this directory:

```
> python -m venv .venv
> .venv\Scripts\activate
> pip install -r requirements.txt
```

Or without a venv (simpler, slightly messier):

```
> pip install mcp
```

No compiling needed. The bridge is pure Python.

---

## Register with Claude Code

Edit Claude Code's MCP server config. Location varies by install —
common paths:

- `%APPDATA%\Claude\claude_desktop_config.json` (Claude Desktop)
- `~/.claude/mcp_servers.json` or equivalent (Claude Code CLI)

Add an entry:

```json
{
  "mcpServers": {
    "cpmemu": {
      "command": "python",
      "args": [
        "D:\\VisualStudio\\CPMEMU\\mcp-bridge\\src\\bridge.py"
      ],
      "env": {
        "CPMEMU_HOST": "127.0.0.1",
        "CPMEMU_PORT": "13760"
      }
    }
  }
}
```

If you used a venv, point `command` at that Python:

```json
"command": "D:\\VisualStudio\\CPMEMU\\mcp-bridge\\.venv\\Scripts\\python.exe"
```

Restart Claude Code. The `cpmemu_*` tools should now appear in its
tool list.

---

## Quick test (without Claude)

You can exercise the bridge directly with any MCP client, or manually
with the JSON-RPC endpoint in cpmemu:

```
> python
>>> import socket, json
>>> s = socket.socket(); s.connect(("127.0.0.1", 13760))
>>> f = s.makefile('rwb', 0)
>>> f.readline()           # hello notification
>>> f.write(b'{"jsonrpc":"2.0","id":1,"method":"cpu.state","params":{}}\n')
>>> print(f.readline())    # response
```

If that round-trips cleanly, the bridge will work once Claude Code is
configured to launch it.

---

## Environment variables

| Variable | Default | Meaning |
|---|---|---|
| `CPMEMU_HOST` | `127.0.0.1` | TCP host for cpmemu's control port |
| `CPMEMU_PORT` | `13760` | TCP port for cpmemu's control port |
| `FDCSERVER_URL` | `http://localhost:8000` | fdcServer's web UI base URL — only used by `cpm_upload_file` when called with the (off-by-default) `refresh=True`, which POSTs `/reload`. Hitting `/reload` while CP/M is running halts CP/M with [B1], so the default path skips it and trusts fdcServer's file watcher (A:/B:/C:/D: only). |

Set these in the MCP config `env` block (above) if your cpmemu is
running on a non-default port.

---

## Troubleshooting

**Tool calls return "Cannot connect to cpmemu..."**
- cpmemu.exe isn't running, or started with `CONTROL_PORT = 0`
- Check your CPMEMU.CNF next to cpmemu.exe — the key should be
  uncommented or present with a non-zero value.
- Verify the port is listening: `netstat -an | find "13760"`.

**Bridge starts but tools don't appear in Claude Code**
- The MCP config path might be wrong — check Claude Code's docs for
  the right location on your OS/setup.
- Restart Claude Code completely after editing the config.
- Look for errors in Claude Code's MCP server logs.

**Python says `No module named 'mcp'`**
- `pip install mcp` in the Python interpreter that Claude Code is
  launching (i.e. if you used a venv, make sure the MCP config
  `command` points at the venv's python.exe, not system Python).

---

## License

Same as the surrounding CPMEMU project.
