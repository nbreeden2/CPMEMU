/* simdefs.h shim for the vendored Cromemco WDI-II code.
 *
 * The WDI is a DMA device, so it needs the Z80pack core T-state /
 * bus-DMA types. These are copied verbatim from z80pack's z80core/
 * simdefs.h so the upstream function signatures match exactly.
 */

#ifndef CPMEMU_CROMEMCO_WDI_SIMDEFS_H
#define CPMEMU_CROMEMCO_WDI_SIMDEFS_H

#include <stdint.h>
#include "sim.h"        /* BYTE, for BusDMAFunc_t below */

typedef uint64_t Tstates_t;                     /* counts T-states */

typedef enum { BUS_DMA_NONE, BUS_DMA_BYTE,
               BUS_DMA_BURST, BUS_DMA_CONTINUOUS } BusDMA_t;

typedef Tstates_t (BusDMAFunc_t)(const BYTE bus_ack);

#endif
