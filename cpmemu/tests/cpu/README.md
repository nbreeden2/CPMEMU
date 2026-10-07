# Z80 CPU regression test

Runs Frank Cringle's instruction exercisers from the `hd-sutil` disk
(user 15) under CPMEMUTK, headless and unthrottled:

- **ZEXDOC** checks the documented flags.
- **ZEXALL** also checks the undocumented X/Y flag bits.

Each test group runs a long sequence of instructions over many operand
values and compares a CRC of the results against a real Z80. Both programs
must report every group `OK`.

```
build-tk.bat
tests\cpu\run-zex.bat        ZEXDOC + ZEXALL (about 3 minutes)
tests\cpu\run-zex.bat doc    ZEXDOC only (about 1 minute)
```

Output: `zex.log` (the CP/M console session) and `zex.xml` (JUnit).
Exit 0 = pass. A failed group prints `ERROR **** crc expected:... found:...`.

Run it after any change to `src/cpu.c`.

## History

| Date       | ZEXDOC | ZEXALL | Note |
|------------|--------|--------|------|
| 2026-10-07 | 67/67  | 62/67  | before: block ops (`cpi/cpd/ldi/ldd<r>`) lacked undocumented X/Y flags |
| 2026-10-07 | 67/67  | 67/67  | after porting the fixes from the MSXEMU Z80 core |

The tests do not use interrupts, so they do not cover the EI delay, NMI
or interrupt-acknowledge behaviour.
