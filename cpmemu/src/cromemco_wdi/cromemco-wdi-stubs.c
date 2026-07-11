/* Storage + stubs for the framework symbols cromemco-wdi.c reaches into.
 *
 * Phase C8.1: everything is no-op / zeroed so the WDI translation unit
 * compiles and links standalone, with no behavior wired to cpmemu yet.
 * Phase C8.2 replaces these:
 *   - dma_read / dma_write  -> cpmemu host memory (mem_read / mem_write)
 *   - start_bus_request     -> actually run the DMA transfer callback
 *   - dsk_path              -> the CNF-configured hard-disk image dir
 *   - T                     -> cpmemu's running cpu cycle counter
 */

#include "sim.h"
#include "simdefs.h"
#include "simcore.h"
#include "simglb.h"

/* Global T-state counter the WDI reads for CTC index timing. */
Tstates_t T = 0;

/* Host-memory access performed by the WDI's on-board DMA. C8.1 stub. */
BYTE dma_read(WORD addr)          { UNUSED(addr); return 0; }
void dma_write(WORD addr, BYTE d) { UNUSED(addr); UNUSED(d); }

/* DMA bus-master arbitration. C8.1 stub: does not run the transfer. */
void start_bus_request(BusDMA_t mode, BusDMAFunc_t *bus_master)
{
    UNUSED(mode);
    UNUSED(bus_master);
}

/* dsk_path() is intentionally NOT defined here: the Cromemco FDC card
 * (cromemco-fdc.c) already provides it, and in Z80pack's cromemcosim the
 * FDC and WDI share one disks directory - each builds its own filenames
 * (cpm22.dsk vs hd0.hdd) from it. The WDI links against the FDC's copy. */
