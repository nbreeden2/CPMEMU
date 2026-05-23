/* sim.h shim for the vendored Cromemco TU-ART code.
 *
 * Z80pack defines BYTE / WORD / etc. in its own sim.h alongside a
 * pile of simulator-globals declarations we don't need. We just
 * need BYTE for the upstream public function signatures and the
 * CPU-stop constants used by a couple of "lpt write failed" error
 * paths in the upstream code.
 *
 * Phase C1: minimal stubs so the vendored .c compiles. Phase C2+
 * may grow this if the integration path needs more upstream types. */

#ifndef CPMEMU_CROMEMCO_TUART_SIM_H
#define CPMEMU_CROMEMCO_TUART_SIM_H

#include <stdint.h>

typedef uint8_t  BYTE;
typedef uint16_t WORD;

/* Upstream uses `cpu_state = STOPPED; cpu_error = IOERROR;` to halt
 * the CPU on a few unrecoverable error paths (lpt write failures).
 * We don't want a TU-ART "can't write lpt" error to take down the
 * whole emulator; the simplest bridge is to expose writable int
 * aliases so the assignments compile but have no effect.
 * cromemco_hal.c provides the storage. */
#define STOPPED 1
#define IOERROR 1
extern int cpu_state;
extern int cpu_error;

/* UNUSED() marks an intentionally-unused function parameter to
 * suppress warnings. Z80pack defines it in sim.h. */
#define UNUSED(x) ((void)(x))

#endif
