# tek-display

SDL3 display program for the Tektronix 4010/4014 storage-tube terminal
emulated by `cpmemu`. Port of [rricharz/Tek4010](https://github.com/rricharz/Tek4010)
(GTK3 + Cairo) to native Windows + SDL3.

Listens on a TCP port (default `13770`). When `cpmemu`'s `tcp-listen`
serial backend has a client connected, every byte the 8080 sends to
that channel arrives here as Tek 4010/4014 escape-stream input — the
decoder parses it and the storage-tube renderer paints vectors,
characters, and the fading drawing spot to an SDL3 window.

See [TEK_DISPLAY.md](../TEK_DISPLAY.md) for the full design and
implementation order.

## Status

**Step 1 — scaffold only.** The SDL3 window opens with a dim-green
"flood gun" background, takes ESC / Ctrl-Q / window-close to exit,
and otherwise does nothing. Subsequent steps:

| Step | Adds | Done |
|---|---|---|
| 1 | SDL3 window scaffold + build | ✅ |
| 2 | Tek 4010/4014 decoder lifted from rricharz | — |
| 3 | Storage-tube rendering on SDL3 (two-texture model + fade) | — |
| 4 | TCP client → cpmemu's `tcp-listen` SIO backend | — |
| 5 | End-to-end demo with `.plt` files from the plotv1 disk | — |
| 6 | Polish (CLI flags, README expansion) | — |

## Build

Reuses the SDL3 install dazzler-display already has. From this
directory:

```
build.bat
```

Output lands at `build\tek-display.exe` plus a copy of `SDL3.dll`
alongside.

If you need a different SDL3 location, edit `SDL2_DIR` at the top of
`build.bat`.

## Run

```
build\tek-display.exe
```

Step 1 just opens an empty Tek-coloured window. Press ESC or Ctrl-Q
to close.
