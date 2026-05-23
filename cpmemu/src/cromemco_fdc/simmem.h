/* simmem.h shim. Upstream sim memory API; the FDC's translation
 * unit only includes it transitively - none of the cromemco-fdc.c
 * paths we care about call memwrt() / getmem() etc. directly (the
 * BIOS does the byte-by-byte DMA through the FDC data register).
 * Empty stub is fine. */

#ifndef CPMEMU_CROMEMCO_FDC_SIMMEM_H
#define CPMEMU_CROMEMCO_FDC_SIMMEM_H

#endif
