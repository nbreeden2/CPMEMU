/* cromemco_wdi_card.h - s100 wrapper for the vendored Cromemco WDI-II
 * hard-disk controller (ports E0-EF).
 *
 * The WDI shares the Cromemco FDC's disks directory: both build their
 * own filenames from dsk_path(). The FDC uses cpm22.dsk-style floppy
 * images; the WDI opens hd0.hdd / hd1.hdd / hd2.hdd from the same dir.
 */

#ifndef CPMEMU_CROMEMCO_WDI_CARD_H
#define CPMEMU_CROMEMCO_WDI_CARD_H

/* Install the WDI-II at ports E0-EF and open its hard-disk images.
 * disks_dir is the host directory holding hd0.hdd..hd2.hdd (shared
 * with the FDC's diskd). A drive whose image file is missing simply
 * comes up offline; the card still installs. */
void cromemco_wdi_card_init(const char *disks_dir);

#endif /* CPMEMU_CROMEMCO_WDI_CARD_H */
