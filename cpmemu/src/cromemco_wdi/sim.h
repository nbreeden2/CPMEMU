/* sim.h shim for the vendored Cromemco WDI-II code.
 *
 * Like the FDC shim, we supply only the small set of types the upstream
 * WDI signatures use (BYTE/WORD/bool/UNUSED) plus <inttypes.h> for the
 * PRIu64 the WDI's LOG() format strings reference. The heavier Z80pack
 * core types (Tstates_t, the BusDMA enums) live in simdefs.h; the DMA /
 * disk host hooks are declared in simcore.h.
 */

#ifndef CPMEMU_CROMEMCO_WDI_SIM_H
#define CPMEMU_CROMEMCO_WDI_SIM_H

#include <stdint.h>
#include <stdbool.h>
#include <inttypes.h>   /* PRIu64 in the WDI's LOG format strings */
#include <sys/stat.h>

typedef uint8_t  BYTE;
typedef uint16_t WORD;

#define UNUSED(x) ((void)(x))

/* MSVC ships the underscore-prefixed POSIX stat names but not the bare
 * ones the upstream code uses. */
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_IWUSR
#define S_IWUSR _S_IWRITE
#endif

#endif
