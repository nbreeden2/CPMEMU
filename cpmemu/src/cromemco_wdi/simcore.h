/* simcore.h shim for the vendored Cromemco WDI-II code.
 *
 * Declares the framework hooks the WDI reaches into that the embedder
 * (cpmemu) must supply. Implementations live in cromemco-wdi-stubs.c:
 *   - start_bus_request: DMA bus-master arbitration (z80pack signature).
 *   - dma_read / dma_write: host-memory access performed by the WDI's DMA.
 *   - dsk_path: directory holding the hard-disk image(s).
 */

#ifndef CPMEMU_CROMEMCO_WDI_SIMCORE_H
#define CPMEMU_CROMEMCO_WDI_SIMCORE_H

#include "sim.h"
#include "simdefs.h"

extern void start_bus_request(BusDMA_t mode, BusDMAFunc_t *bus_master);

extern BYTE dma_read(WORD addr);
extern void dma_write(WORD addr, BYTE data);

extern char *dsk_path(void);

#endif
