/* simglb.h shim. Declares the Z80pack global flags / paths the FDC
 * reaches into:
 *   F_flag          - "frontpanel enabled" flag. We set it 0 in
 *                     the stub C file so the FDC uses the fp_port
 *                     path for its boot-switch read instead.
 *   address_switch  - frontpanel address-LED switches (uint16-ish).
 *                     We set 0.
 *   fp_port         - frontpanel port (low byte of switches). We
 *                     set 0; later phase can wire this to the
 *                     CP-A card if we want disk-select via the
 *                     front panel.
 *   R_flag          - "reset ROM map" flag. We set 0 so the FDC
 *                     skips the reset_fdc_rom_map() call (a Z80pack
 *                     subsystem we don't have).
 *   diskdir / diskd / MAX_LFN
 *                   - upstream's disk-image directory machinery.
 *                     diskdir = NULL means "no -d <path> override";
 *                     dsk_path() will then fall through to DISKSDIR.
 *                     MAX_LFN is sized for a Windows long path.
 *
 * All storage lives in cromemco-fdc-stubs.c. */

#ifndef CPMEMU_CROMEMCO_FDC_SIMGLB_H
#define CPMEMU_CROMEMCO_FDC_SIMGLB_H

#define MAX_LFN 260

extern int   F_flag;
extern int   address_switch;
extern int   fp_port;
extern int   R_flag;
extern char *diskdir;
extern char  diskd[MAX_LFN];

#endif
