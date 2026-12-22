# pxsconv - pictures to Cromemco SDI .PXS files

`pxsconv` turns an ordinary picture (PNG, JPG, BMP, GIF, TGA) into a
`.PXS` file for the Cromemco SDI, and a `.PXS` file back into a PNG.

A `.PXS` file is Cromemco's compressed SDI picture (their PIXSAVE,
PIXLOAD and PRESENT programs, 1980-82). It holds the whole 48K picture
page, with its Colour Map and mode. Files from pxsconv load with
Cromemco's own PIXLOAD and PRESENT under CDOS, and with PXSHOW under
CP/M. The format is described in [`PXS_TOOLS.md`](../PXS_TOOLS.md).

## Making a picture

```
pxsconv photo.jpg PHOTO.PXS
```

That gives the SDI's 16-colour picture: 378 x 241 pixels, the best 16
colours for this picture (each 4 bits of red, green and blue), and
Floyd-Steinberg dithering. Give the output a CP/M name: up to 8
letters, a dot, up to 3 (pxsconv warns otherwise).

To see what you'll get before copying it to a CP/M disk:

```
pxsconv --preview look.png photo.jpg PHOTO.PXS
```

`look.png` is the picture as the SDI shows it.

| Option | What it does |
|---|---|
| `-m nybble` | 378 x 241, 16 colours (the default) |
| `-m bit` | 756 x 482, 2 colours: Colour Map slot 0 for a clear bit, slot 15 for a set one (black and white unless `--palette` says otherwise) |
| `--fit` | the whole picture, with borders where its shape differs from the screen's (the default) |
| `--fill` | fill the screen; what doesn't fit is cut off |
| `--stretch` | fill the screen by changing the picture's shape |
| `--border RRGGBB` | the border colour for `--fit`, e.g. `000080`; default black |
| `--dither fs` | Floyd-Steinberg (the default); best for photos |
| `--dither ordered` | a regular pattern; steadier on flat areas and drawings |
| `--dither none` | nearest colour only; best for drawings with few colours |
| `--grey` | 16 greys instead of the best 16 colours |
| `--palette FILE` | use this Colour Map |
| `--save-palette FILE` | write the Colour Map pxsconv chose |
| `--preview FILE.PNG` | also write the picture as the SDI will show it |

The SDI's pixels are not square: its picture fills a 4:3 screen with
378 x 241 of them, so each is about 0.85 as wide as it is tall. pxsconv
scales for that, so circles stay round.

Some progressive JPEGs are refused ("Corrupt JPEG"): open them in any
picture program, save them as PNG and convert the PNG.

### Colour Maps

A palette file has 16 lines, slot 0 first, each three hex digits for
red, green and blue (0-F each). `#` starts a comment:

```
# warm
000
310
...
FFF
```

The SDI shows only one Colour Map at a time. For a slide show where
the pictures should share one, make the first picture, save its map,
and use it for the rest:

```
pxsconv --save-palette show.pal first.jpg FIRST.PXS
pxsconv --palette show.pal second.jpg SECOND.PXS
```

## Looking at a .PXS file

```
pxsconv -d NORMAN.PXS norman.png      the picture, as the SDI shows it
pxsconv -i NORMAN.PXS                 size, mode, Colour Map
```

## Building

Windows: `pxsconv\build.bat` (Visual Studio C tools) makes
`pxsconv\build\pxsconv.exe`. Linux: the top-level CMake build makes
`pxsconv/build/pxsconv` (LINUX_PORT.md). Plain C with no libraries:
pictures are read by stb_image and PNGs written by stb_image_write
(Sean Barrett, public domain), both compiled in from `src/`.

Tests: `python cpmemu/tests/sdi/pxsconv_check.py` (also run by ctest)
checks that pxsconv writes the same files, byte for byte, as the
reference code `cpmemu/tests/sdi/pxs.py`, whose files Cromemco's own
PIXLOAD loads (`pxs_check.py`), and that every option does what it
says.
