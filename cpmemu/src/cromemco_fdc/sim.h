/* sim.h shim for the vendored Cromemco 4FDC/16FDC code.
 *
 * Z80pack's own sim.h pulls in a wall of simulator-globals
 * declarations. We just need a small set of types the upstream
 * function signatures use:
 *   BYTE/WORD     - integer aliases
 *   bool          - the FDC's motoron / fdc_rom_active flags
 *   UNUSED(x)     - "intentionally-unused parameter" macro
 *
 * cpu_state / cpu_error / lpt1 / lpt2 are NOT needed here -
 * cromemco-fdc.c never references them (it's a disk controller,
 * not the serial code that had the lpt write-failure halt paths). */

#ifndef CPMEMU_CROMEMCO_FDC_SIM_H
#define CPMEMU_CROMEMCO_FDC_SIM_H

#include <stdint.h>
#include <stdbool.h>
#include <sys/stat.h>

typedef uint8_t  BYTE;
typedef uint16_t WORD;

#define UNUSED(x) ((void)(x))

/* MSVC's <sys/stat.h> ships the underscore-prefixed POSIX names but
 * not the bare ones the upstream Cromemco FDC code uses. Forward
 * the few it touches. sim.h pulls in <sys/stat.h> above for these
 * to be visible. */
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_IWUSR
#define S_IWUSR _S_IWRITE
#endif

#endif
