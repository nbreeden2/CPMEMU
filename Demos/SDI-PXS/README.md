# SDI-PXS - PXSHOW, Cromemco SDI pictures under CP/M

`PXSHOW.COM` shows Cromemco SDI pictures (`.PXS` files) under CP/M,
one picture or a slide show. It does the job of Cromemco's PIXLOAD and
PRESENT, which only run under CDOS and Cromix. `.PXS` files come from Cromemco's own disks, or from ordinary
pictures by way of [pxsconv](../../pxsconv/README.md). The plan and the
file format are in [PXS_TOOLS.md](../../PXS_TOOLS.md).

It needs a Z80, the SDI and a 48KTP board (two for page 1). In cpmemu:
`SDI = on` and `SDI_48KTP = 2` in the profile.

```
PXSHOW [d:]NAME[.PXS] [/options]     one picture
PXSHOW [d:]*.PXS [/options]          slide show: every match
PXSHOW [d:]NAME.LST [/options]       slide show: the pictures a list names

  /0  page 0 only (the default for one picture)
  /1  page 1 only (the second 48KTP board)
  /K  keep the Colour Map now loaded
  /G  grey Colour Map
  /Q  quiet
  /Dn slide show: the next picture every n seconds (/D alone: 5)
  /L  slide show: start again after the last
```

`.PXS` is assumed when the name has no extension. Options may follow
the name with or without a space (`PXSHOW NORMAN/1`). The picture
stays on the screen when PXSHOW returns to CP/M.

```
B>PXSHOW NORMAN
NORMAN.PXS: shown on page 0
```

PXSHOW also runs under CDOS.

## Slide shows

A wildcard shows every matching picture in name order (`PXSHOW *`,
`PXSHOW C:G*.PXS`). A `.LST` file names the pictures, one a line, in
Cromemco PRESENT's format, so Cromemco's own lists work:

```
NORMAN
GULFBOWL
b:landscap.pxs
```

A name may have a drive and `.PXS` or not; one with no drive is on the
list's drive. Blank lines, spaces and tabs are fine. Up to 160
pictures.

| Key | Does |
|---|---|
| SPACE or RETURN | next picture (after the last: the show ends) |
| BACKSPACE or DELETE | the one before |
| ESC (or Ctrl-C) | stop; the picture on screen stays up |

```
B>PXSHOW SHOW.LST /D5
Slide show keys: SPACE or RETURN next, BACKSPACE back, ESC stop
1/4  NORMAN.PXS
2/4  GULFBOWL.PXS
...
PXSHOW: end of the show
```

With two 48KTP boards (`SDI_48KTP = 2`) PXSHOW loads the next picture
into the page that is not on screen while you look at the current one;
SPACE then just switches pages in vertical blank, so the change is
instant. With one board (or `/0` / `/1`) each picture loads straight
into the page on screen, as PRESENT does, and you watch it arrive.

`/Dn` counts from the moment a picture appears, so with two boards the
next one comes after n seconds; with one board its loading time is
added. The clock is the SDI itself: the ODD bit of port 82h flips every
field, 60 times a second.

A picture that won't load (not there, not a PXS, cut short) is reported
as `NAME.PXS: file not found, skipped` and the show moves on to the
next one. PRESENT's arrow keys and Kodak remote are not supported: an
ANSI terminal's arrow keys start with ESC, which stops the show.

## How it works

The 48KTP page sits at 4000h-FFFFh. While it is switched in (OUT 40h:
20h = page 0, 40h = page 1), CP/M's BDOS is switched out with the rest
of main memory above 4000h; only the low 16K stays (SDI manual
pp. 34, 57-58). So everything PXSHOW uses lives below 4000h:

| Address | What |
|---|---|
| 0100h-0FFFh | the program (build.bat fails if it grows past 0FFFh) |
| 1000h-14FFh | decode tables, one 256-byte page each |
| 1500h-15FFh | stack |
| 1800h-37FFh | file buffer, 64 records |
| 3880h-3FFFh | slide list, 12 bytes a picture (drive, name, type) |

It reads the header and first block, builds the Huffman tables, then
switches the page in and decodes. When the buffer runs dry it saves
every register, switches main memory back (OUT 40h,01h), reads the next
64 records through the BDOS, and switches the page in again. At the
end it copies the picture's control bytes down, switches main memory
back, and in vertical blank loads the Colour Map and sets 82h and 83h
(83h's PI bit picks the page shown).

Before decoding it checks that the page is really there: it marks
4000h in main memory, writes something else with the page switched in,
and looks again. With no 48KTP board (or no page 1) the mark would be
overwritten, and decoding would have written over CP/M, so PXSHOW
stops with "no 48KTP page".

Keys are read with BDOS 11 (is there one?) and BDOS 1 (read it), which
CP/M 2.2 and CDOS both have. BDOS 1 echoes SPACE, RETURN and
BACKSPACE, so each slide's line starts with a carriage return. BDOS 6
is not used: CP/M 2.2's BDOS 11 keeps the key it saw for BDOS 1, and
BDOS 6 would then never get it.

Runs are at least 2 bytes long; a run of 1 is refused as bad data, as
Cromemco's PIXLOAD would copy 64K for it.

## Pictures and disks

`pictures/makepics.py` draws nine pictures of our own, from nothing, so
they are free to share: XMASTREE, MANDEL, JULIA, PLASMA,
HILLS and COLOURS in 16 colours, SPIRO, MOIRE and SNOWFLAK in bit mode
(756x482). Each is drawn at the SDI's size in its own Colour Map and
made into a `.PXS` with pxsconv (`--stretch --dither none --palette`),
then checked: decoded and drawn again it must be exactly what was
drawn. They go to `pictures/out/` (not in git).

`pictures/makexmas.py` converts the vintage Christmas cards in
`pictures/Christmas/` (52 JPEGs, public domain, from
[Public Domain Pictures](https://www.publicdomainpictures.net/en/hledej.php?hleda=christmas);
not in git) to `XMAS01.PXS` ... `XMAS52.PXS` in their own folder,
`pictures/xmas/`, with pxsconv's defaults (whole card, 16 colours,
Floyd-Steinberg); `xmas/XMAS.TXT` says which card is which. One card is
a progressive JPEG that pxsconv's reader (stb_image) refuses; the
script reads such files with Pillow and hands pxsconv a PNG.

`make_disks.py` (after `build.bat`, `makepics.py` and `makexmas.py`) puts it all on the
shipped disks, in `dist\Disks` and `cpmemu\build\disks`:

| Disk | Profile | What |
|---|---|---|
| `FIF\hd-SDI.unpacked` | imsai-sdi, drive I: | user 0: PXSHOW.COM, PXSHOW.DOC, Cromemco's four pictures and our nine, SHOW.LST (those 13), CROMEMCO.LST, OURS.LST; user 1: PXSHOW.MAC, M80.COM, L80.COM; users 2-7: Cromemco's CDOS SDI software with CDOSX and our CP/M PIXLOAD, from Demos/SDI-CDOS/cdos_users.py (each user has a READ.ME); user 15: the 52 Christmas cards, XMAS.LST and a PXSHOW.COM (CP/M 2.2 runs only the current user's programs) |
| `FIF\diskmap-sdi.json` | imsai-sdi | A: CP/M, B: SDI-Tetris, D: SDI-Mandel, I: hd-SDI |
| `CFDC\sdi_pxs_cpm_8.dsk` | cromemco-sdi, drive B: | user 0 of the above, on an 8" disk |
| `CFDC\sdi_tools_cdos_8.dsk` | cdos-sdi, drive C: | Cromemco's tools disk gains PXSHOW.COM |

## Building

```
build.bat
```

Assembles and links `PXSHOW.MAC` with M80/L80 inside CPMEMUTK (from
`cpmemu\build-tk`) and copies `PXSHOW.COM` here. The CP/M system disk
(`tk\qpm22d01.unpacked`) and `M80.COM` / `L80.COM` (in
`tk\src.unpacked\0`) are local copies, not in git; copy them from
`Demos\SDI-Mandel\tk`.

## Testing

```
python cpmemu\tests\sdi\pxshow_check.py
```

Runs PXSHOW in cpmemu under IMSAI CP/M (two 48KTP boards, then one)
and under CDOS, and checks the SDI's pages, Colour Map and 82h/83h
against the reference decoder `cpmemu\tests\sdi\pxs.py`, plus the
options, the error messages and the slide shows: wildcard order,
loading ahead into the other page, skipping bad entries in a list,
BACKSPACE and ESC, `/D1 /L`, `/0`, and Cromemco's own `SHOW.LST` under
CDOS (see cpmemu\tests\sdi\README.md).
