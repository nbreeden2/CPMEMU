# SDI-PXS - PXSHOW, Cromemco SDI pictures under CP/M

`PXSHOW.COM` shows a Cromemco SDI picture (a `.PXS` file) under CP/M.
It does the job of Cromemco's PIXLOAD, which only runs under CDOS and
Cromix. `.PXS` files come from Cromemco's own disks, or from ordinary
pictures by way of [pxsconv](../../pxsconv/README.md). The plan and the
file format are in [PXS_TOOLS.md](../../PXS_TOOLS.md).

It needs a Z80, the SDI and a 48KTP board (two for page 1). In cpmemu:
`SDI = on` and `SDI_48KTP = 2` in the profile.

```
PXSHOW [d:]NAME[.PXS] [/options]

  /0  load into page 0 (the default)
  /1  load into page 1 (the second 48KTP board)
  /K  keep the Colour Map now loaded
  /G  grey Colour Map
  /Q  quiet
```

`.PXS` is assumed when the name has no extension. Options may follow
the name with or without a space (`PXSHOW NORMAN/1`). The picture
stays on the screen when PXSHOW returns to CP/M.

```
B>PXSHOW NORMAN
NORMAN.PXS: shown on page 0
```

PXSHOW also runs under CDOS.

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

Runs are at least 2 bytes long; a run of 1 is refused as bad data, as
Cromemco's PIXLOAD would copy 64K for it.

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
options and the error messages (see cpmemu\tests\sdi\README.md).
