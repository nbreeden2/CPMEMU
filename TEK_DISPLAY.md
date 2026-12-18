# CPMEMU Tek 4010/4014 Display

`tek-display.exe` is a Tektronix 4010/4014 storage-tube terminal for
cpmemu. A CP/M program writes a Tek escape stream (vectors, points,
text) to a serial channel; cpmemu passes the bytes over a local TCP
connection; tek-display draws them as green vectors on a storage tube,
with the bright drawing spot that fades as each vector lands and the
green flash of a full-screen erase.

It is a port of [rricharz/Tek4010](https://github.com/rricharz/Tek4010)
(GPL-3) from GTK3 + Cairo to native Windows + SDL3. The escape-stream
decoder (`tek4010.c`) is upstream's, unchanged, so anything rricharz
draws, tek-display draws the same way.

New to the Tek display? Start with the [Quick start](#quick-start). The
numbered sections after it are the reference.

---

## Quick start

### Plot a picture

1. Start the `GameNight` profile. Its second serial channel is the Tek
   wire, and cpmemu opens the Tek window for you:

   ```
   cpmemu --profile GameNight
   ```

2. The `.plt` picture files and the `PLOT2` program are on the
   `hd-tek-1.unpacked` hard disk in `disks\FIF\`. It isn't mounted by
   default; put it on drive I: at `MON>`, then boot CP/M:

   ```
   MON> FIF MOUNT I hd-tek-1.unpacked
   MON> GO F800
   >BO
   ```

   `FIF MOUNT` saves the change to `diskmap.json`, so I: stays the Tek
   disk until you mount the original back
   (`FIF MOUNT I hd-MBASIC.unpacked`).

3. Plot a file, or all of them:

   ```
   A>I:
   I>PLOT2 BOSTON.PLT
   I>PLOT2 *.PLT -C -L -M -D 40
   ```

   `-C` clears the screen between plots, `-L` loops, `-M` prints
   messages on the console, `-D n` waits between plots (40 is about
   2 seconds at 4 MHz). PLOT2 writes straight to the Tek channel (ports
   04/05), so the console keeps working normally. Run `PLOT2` alone for
   its help. The C source is `PLOT2.C` in user area 1 of the same disk.

### The window

| Action | Effect |
|---|---|
| Typing | Sent to CP/M over the same channel, as from a real terminal |
| Home, Page Up, Page Down | Erase the screen (local only; nothing is sent) |
| Esc, or Ctrl-Q | Close tek-display (cpmemu keeps running) |
| Power rocker (bottom strip), click OFF | Close tek-display |
| Intensity thumbwheel (bottom strip) | Top half brighter, bottom half dimmer (5..100) |
| HARDCOPY button (bottom strip) | Save the screen as `tek-cap-YYYYMMDD-HHMMSS.bmp` next to `tek-display.exe` |

In GIN (graphic input) mode, which a program starts with ESC SUB, a
crosshair follows the mouse. A left click reports the position as a
space key, a right click as `R`, and any typed key reports that key
with the position. One report ends GIN, as on a real 4010.

The window reopens where you last left it.

---

## 1. Wiring a Tek channel

Any serial channel can be the Tek wire: give it a `tcp-listen:PORT`
backend and set its `_DEVICE` to `tek`. This is how `GameNight` does it
(SIO-2 card 1: console on channel A, Tek on channel B at ports 04/05):

```
SIO2    = on

[SIO2]
CHA           = cmd
CHA_BAUD      = 9600
CHB           = tcp-listen:13770
CHB_BAUD      = 1200
CHB_DEVICE    = tek
CHB_AUTOSTART = on
```

- `SIO2 = on` fits the card. Setting `CHB` alone does nothing, because
  every card is off unless the profile turns it on.
- `CHB_DEVICE = tek` tells cpmemu a Tek display belongs on this channel.
  With `CHB_AUTOSTART = on`, cpmemu starts
  `tek-display.exe --connect 13770` itself. See
  [COMPANIONS.md](COMPANIONS.md).
- `CHB_BAUD` paces the channel as a real serial line would. 1200 baud
  gives the period feel of a plot drawing itself; raise it for faster
  plots.
- The same `_CHA` / `_CHB` / `_DEVICE` / `_AUTOSTART` keys work on the
  88-2SIO (`SIO88`) and on the other SIO-2 instances (`SIO2B` ...).

To check what a profile will start:

```
cpmemu --profile GameNight --show-companions
```

The Tek line shows `tek-display.exe --connect 13770`, marked
`autostart` and `(SIO2 CHB)`.

### 1.1 Tek on the console's AUX port (`CON_AUX`)

Some period software expects the Tek terminal to hang off a VT100's
AUX port and sends its graphics down the console line, wrapped in the
VT132 AUX-redirect escapes (ESC[?38h on, ESC ETX off). `PLOT.COM` on
the same disk works this way. `CON_AUX` makes cpmemu's console do the
same: console output between those escapes goes to the named backend,
and everything else stays in the console window.

```
CON_AUX = tcp-listen:13771
```

`CON_AUX` is a global key: put it above the profile's first
`[SECTION]` header. Nothing starts a display for it automatically;
start one yourself:

```
tek-display.exe --connect 13771
```

## 2. tek-display.exe options

```
tek-display.exe [--connect [HOST:]PORT | --serial COMx[:BAUD] | --input FILE] [options]
```

Pick one source:

| Option | Meaning |
|---|---|
| `--connect [HOST:]PORT` | Connect to cpmemu's `tcp-listen` channel. Host defaults to 127.0.0.1; `--connect` with no target means 127.0.0.1:13770. Retries every second until cpmemu is listening, and reconnects if the link drops. |
| `--serial COMx[:BAUD]` | Use a host serial port instead, to be the Tek terminal of a real machine (for example a physical IMSAI). 8N1, no flow control, 9600 baud unless given. Reopens the port until it is present. Above about 19200 baud add `--baud 0`. On Linux name the device: `--serial /dev/ttyUSB0:9600` (you need to be in the `dialout` group). |
| `--input FILE` | Offline: draw a `.plt` file (or any raw Tek stream) from disk. |

Other options:

| Option | Meaning |
|---|---|
| `--baud N` | Pace the decoder at N baud. Default 19200, as upstream; `0` turns pacing off. Above 19200 the drawing-spot fade is skipped to keep up. |
| `--fast` | Skip the drawing-spot fade. For slow hosts; turned on by itself at high baud. |
| `--keepsize` | Keep the character size after a screen erase. Some old plot files don't send the size again after clearing. |
| `--TEK1024`, `--square` | A 1024 x 1024 square canvas instead of the 4:3 tube (1024 x 780), showing the band above the normal tube area. |
| `--TEK780` | The default 4:3 canvas. |
| `--user-intensity N` | Start the intensity wheel at N (5..100, default 50). Helps with dim historical plot files. |
| `-h`, `--help` | Print the options. |

## 3. What the tube does

The display copies the storage tube's behaviour from upstream:

- **Stored image.** Vectors, points and characters stay on the tube
  until it is erased. They don't fade.
- **Drawing spot.** Everything drawn also lands, brighter, on a
  second layer that fades away within a fraction of a second. That is the glow
  that follows the beam.
- **Erase.** A full-screen erase (ESC FF, or Home / Page Up / Page Down
  in the window) clears the tube to a dim green background and flashes
  the whole screen bright green, which then fades.
- **Write-through** vectors show only on the fading layer and don't
  stay.
- **Characters** come from a built-in 8 x 16 font, scaled to the Tek
  character sizes.

Not included from upstream: the APL keyboard map, ARDS mode and the
full-screen window.

## 4. Building

From `tek-display\` in the source tree, run `build.bat`. It uses the
same SDL3 package as `dazzler-display`, and the result is
`build\tek-display.exe` plus `SDL3.dll`.

## 5. References

- Upstream emulator: <https://github.com/rricharz/Tek4010>
- TekWiki, 4010 and 4014: <https://w140.com/tekwiki/wiki/4010>
- [COMPANIONS.md](COMPANIONS.md): how cpmemu starts the display.
- [GUIDE.md](GUIDE.md): serial channel backends (`tcp-listen`, `com:`
  and the others).
