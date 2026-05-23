/* simcfg.h shim. Provides the DISKSDIR fallback the FDC's dsk_path()
 * uses when neither -d nor ./disks resolves. Upstream defines this
 * in the Makefile; we pick a sensible Windows-friendly default. */

#ifndef CPMEMU_CROMEMCO_FDC_SIMCFG_H
#define CPMEMU_CROMEMCO_FDC_SIMCFG_H

#define DISKSDIR "./disks"

#endif
