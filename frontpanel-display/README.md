# frontpanel-display

The graphical front panel for cpmemu: an IMSAI 8080, Altair 8800 or
Cromemco Z-1 panel whose lights follow the emulated bus and whose
switches operate the machine. It is a separate SDL3 + OpenGL program,
like `dazzler-display` and `sdi-display`; cpmemu connects to it over TCP
(127.0.0.1:13785). See [`FRONT_PANEL.md`](../FRONT_PANEL.md) for the
design.

## Status

**Phase 1 (standalone).** The panel library is ported to SDL3, all three
panels load (2D, and 3D for the IMSAI and Z-1), and `--demo` animates the
lights and runs the switches against a pretend machine. Without `--demo`
the panel waits dark: the cpmemu connection arrives in Phase 2.

## Build

Requires an SDL3 dev package. By default the build reuses the sibling
`dazzler-display\SDL3-3.4.4` copy; override `SDL2_DIR` to point
elsewhere.

```
build.bat
```

Produces `build\frontpanel-display.exe`, with `build\SDL3.dll` and the
`build\panels\` tree copied beside it. The exe loads
`panels\<model>\<2d|3d>\panel.conf` from its own folder.

## Run

```
frontpanel-display.exe [--port N] [--size W] [--3d] [--no-sound]
                       [--demo [--model imsai|altair|cromemco]]
```

| Option | Meaning |
|---|---|
| `--port N` | TCP port cpmemu connects to (default 13785). |
| `--size W` | Window width in pixels (default 800). The window can also be resized. |
| `--3d` | The 3D model, where the panel has one (IMSAI, Cromemco). Drag to orbit. |
| `--no-sound` | No switch clicks. |
| `--demo` | Animate the lights locally and log every switch to the console; no cpmemu needed. |
| `--model M` | The panel for `--demo` (default imsai). With cpmemu, the profile's `FRONTPANEL_MODEL` chooses. |

In `--demo`, the pretend machine answers the switches: RUN/STOP, EXAMINE
and EXAMINE NEXT (from the address toggles), DEPOSIT and DEPOSIT NEXT,
SINGLE STEP, RESET, and POWER (off darkens the panel).

Keys from the panel library: `S` shows frame statistics, `V` switches
between flat and perspective projection, arrows (and Shift+arrows) turn
and move the view, `Z` / Shift+`Z` zoom.

### Testing without the mouse

`--test-script FILE` drives the panel for automated checks without
touching the real mouse or screen. Clicks are handed to the panel as
internal events and screenshots are read back from its own frame. One
command per line:

```
wait MS            let frames run
click X Y [MS]     left button down at window pixel X,Y, up MS later (150)
shot FILE.bmp      save the next frame
quit               exit (also at end of file)
```

## Layout

| Path | What |
|---|---|
| `src/main.c` | Options, model table, light bindings, `--demo`, `--test-script`. |
| `src/fp/` | z80pack's FrontPanel library (John Kichury; SDL2 port by Thomas Eberhardt), ported to SDL3. cpmemu changes are marked `cpmemu:`. |
| `src/compat/` | `SDL.h`, `SDL_opengl.h`, `SDL_image.h`, `SDL_mixer.h` stand-ins so the library's SDL2-style includes reach SDL3. |
| `src/fp_compat.c` | `IMG_Load` via stb_image; the library's `Mix_*` calls on SDL3 audio streams. |
| `src/stb_image.h` | stb_image v2.30 (public domain). |
| `panels/` | Panel layouts, textures and sounds from z80pack. See `panels/CREDITS.txt`. |

## Licences

- `src/fp/`: John Kichury's FrontPanel notice (free redistribution, keep
  the notice; see `src/fp/COPYING`), z80pack MIT (`src/fp/z80pack-LICENSE`).
- `panels/`: see `panels/CREDITS.txt`. The Altair photographs are
  DigiBarn Computer Museum images under CC BY-NC 3.0 (non-commercial).
- `src/stb_image.h`: public domain.
- cpmemu's own code (`main.c`, `fp_compat.c`, `compat/`): public domain.
