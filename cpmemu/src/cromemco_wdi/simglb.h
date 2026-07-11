/* simglb.h shim for the vendored Cromemco WDI-II code.
 *
 * The WDI reaches into one Z80pack global: T, the running T-state
 * counter (it uses it for CTC index-timing math). Storage lives in
 * cromemco-wdi-stubs.c; C8.2 can map it to cpmemu's cpu cycle count.
 */

#ifndef CPMEMU_CROMEMCO_WDI_SIMGLB_H
#define CPMEMU_CROMEMCO_WDI_SIMGLB_H

#include "simdefs.h"    /* Tstates_t */

/* Longest host path the WDI builds for a hard-disk image filename. */
#define MAX_LFN 260

extern Tstates_t T;

#endif
