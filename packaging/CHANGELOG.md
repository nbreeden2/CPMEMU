CPMEMU changelog
================

Newest first.

## 1.1 - 2026-10-07

Z80 CPU
  - The Z80 now passes ZEXALL (all 67 groups; 62 before) as well as ZEXDOC.
    Block instructions (LDI/LDIR, CPI/CPIR, INI/INIR, OUTI/OTIR and the
    decrementing forms) set every flag like a real Z80, including the
    undocumented ones.
  - EI now delays interrupts by one instruction, as on the real chip, so an
    interrupt handler ending in EI / RETI can no longer nest a pending
    interrupt before it returns.
  - An NMI no longer overwrites IFF2, so RETN restores the right interrupt
    state after nested NMIs.
  - An index prefix (DD/FD) that does not apply to the next opcode now runs as
    one instruction with it: no interrupt can land between them.
  - The R register counts like a real Z80 for DD CB instructions and when an
    interrupt or NMI is taken.
  - Fixes ported from the MSXEMU project's Z80 core. Instruction timing is
    unchanged.

Cromix
  - The second and third WDI hard disks (hd1.hdd, hd2.hdd) now ship with empty
    Cromix filesystems, mounted at /hd1 and /hd2 on every boot (about 10 MB
    each). The hd1/hd2 "HDD FILE DOES NOT EXIST" messages at start-up are gone.
  - docs\GUIDE.md: leave Cromix with "shutdown" before closing the window, and
    do not run "flush" by hand (it is a background daemon).

## 1.0 - 2026-10-04

  - First runtime (unzip-and-run) package.
  - Disks served in-process by the built-in FIF core (no server, no Python).
  - VC++ runtime DLLs bundled; nothing to install.
