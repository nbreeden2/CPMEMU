#ifndef CPMEMU_DCDD_H
#define CPMEMU_DCDD_H

/* Altair 88-DCDD / FDC+ floppy disk controller card.
 *
 * Claims ports 08h, 09h, 0Ah. From the CP/M BIOS's perspective,
 * indistinguishable from a real 88-DCDD: streaming-style read,
 * sector-position polling, head-load and step commands. See
 * ALTAIR_FDC.md for the full spec.
 *
 * v1 (this file): skeleton only. Card registers, ports claimed,
 * all reads return 0xFF, all writes are no-ops. Subsequent steps
 * fill in real behavior per ALTAIR_FDC.md §10.
 */
void dcdd_init(void);

#endif
