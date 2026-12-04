#include "cromemco_wdi_card.h"
#include "s100.h"
#include "config.h"
#include "memory.h"      /* mem_read / mem_write - the WDI's DMA target */
#include "cpu.h"         /* cpu.cycles - drives the WDI's T-state clock */
#include "disk_activity.h"

/* sim.h before cromemco-wdi.h: the upstream header uses BYTE/WORD in
 * its prototypes but doesn't include sim.h itself. simcore.h declares
 * the framework hooks (dma_read/write, start_bus_request) we define
 * below; simglb.h declares the shared T counter. */
#include "cromemco_wdi/sim.h"
#include "cromemco_wdi/simdefs.h"
#include "cromemco_wdi/simcore.h"
#include "cromemco_wdi/simglb.h"
#include "cromemco_wdi/cromemco-wdi.h"

#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------------------
 * Host hooks the vendored WDI reaches into (were no-op stubs in C8.1).
 * ------------------------------------------------------------------- */

/* T-state counter the WDI reads for CTC index-pulse timing. cpmemu keeps
 * the real running total in cpu.cycles; we snapshot it into T on every
 * WDI port access (below) so the CTC sees current time when polled. */
Tstates_t T = 0;

/* The WDI's on-board DMA moves data between a hard-disk sector buffer
 * and host RAM. Route it through cpmemu's canonical memory accessors so
 * bank-switched (MMU) memory is honored exactly as the CPU would see it. */
BYTE dma_read(WORD addr)             { return mem_read(addr); }
void dma_write(WORD addr, BYTE data) { mem_write(addr, (uint8_t)data); }

/* DMA bus arbitration. cpmemu runs DMA synchronously: each WDI transfer
 * callback (wdi_dma_read / wdi_dma_write / wdi_dma_mem_to_mem) moves the
 * whole sector buffer in a single invocation, then returns. So granting
 * the bus once (bus_ack = 1) completes the transfer; there is no CPU to
 * interleave with and the WDI raises no interrupts, so no loop is needed. */
void start_bus_request(BusDMA_t mode, BusDMAFunc_t *bus_master)
{
    UNUSED(mode);
    if (bus_master)
        (void)bus_master(1);
}

/* ---------------------------------------------------------------------
 * Port dispatch. Order matches z80pack cromemcosim simio.c ports 224-239:
 *   E0 pio0a-data  E1 pio0b-data  E2 pio0a-cmd  E3 pio0b-cmd
 *   E4 pio1a-data  E5 pio1b-data  E6 pio1a-cmd  E7 pio1b-cmd
 *   E8..EB dma0..3   EC..EF ctc0..3
 * ------------------------------------------------------------------- */

static uint8_t wdi_port_in(uint8_t port)
{
    T = (Tstates_t)cpu.cycles;
    switch (port) {
        case 0xE0: return cromemco_wdi_pio0a_data_in();
        case 0xE1: return cromemco_wdi_pio0b_data_in();
        case 0xE2: return cromemco_wdi_pio0a_cmd_in();
        case 0xE3: return cromemco_wdi_pio0b_cmd_in();
        case 0xE4: return cromemco_wdi_pio1a_data_in();
        case 0xE5: return cromemco_wdi_pio1b_data_in();
        case 0xE6: return cromemco_wdi_pio1a_cmd_in();
        case 0xE7: return cromemco_wdi_pio1b_cmd_in();
        case 0xE8: return cromemco_wdi_dma0_in();
        case 0xE9: return cromemco_wdi_dma1_in();
        case 0xEA: return cromemco_wdi_dma2_in();
        case 0xEB: return cromemco_wdi_dma3_in();
        case 0xEC: return cromemco_wdi_ctc0_in();
        case 0xED: return cromemco_wdi_ctc1_in();
        case 0xEE: return cromemco_wdi_ctc2_in();
        case 0xEF: return cromemco_wdi_ctc3_in();
        default:   return 0xFF;
    }
}

static void wdi_port_out(uint8_t port, uint8_t val)
{
    T = (Tstates_t)cpu.cycles;
    switch (port) {
        case 0xE0: cromemco_wdi_pio0a_data_out(val); break;
        case 0xE1: cromemco_wdi_pio0b_data_out(val); break;
        case 0xE2: cromemco_wdi_pio0a_cmd_out (val); break;
        case 0xE3: cromemco_wdi_pio0b_cmd_out (val); break;
        case 0xE4: cromemco_wdi_pio1a_data_out(val); break;
        case 0xE5: cromemco_wdi_pio1b_data_out(val); break;
        case 0xE6: cromemco_wdi_pio1a_cmd_out (val); break;
        case 0xE7: cromemco_wdi_pio1b_cmd_out (val); break;
        case 0xE8: cromemco_wdi_dma0_out(val); break;
        case 0xE9: cromemco_wdi_dma1_out(val); break;
        case 0xEA: cromemco_wdi_dma2_out(val); break;
        case 0xEB: cromemco_wdi_dma3_out(val); break;
        case 0xEC: cromemco_wdi_ctc0_out(val); break;
        case 0xED: cromemco_wdi_ctc1_out(val); break;
        case 0xEE: cromemco_wdi_ctc2_out(val); break;
        case 0xEF: cromemco_wdi_ctc3_out(val); break;
        default: break;
    }
}

static s100_card_t cromemco_wdi_card = {
    .name     = "Cromemco WDI-II",
    .port_in  = wdi_port_in,
    .port_out = wdi_port_out,
    /* No reset hook: the WDI is reset through its PIO/CTC command
     * registers by the boot ROM, and we don't want a CP/M warm boot
     * to close and reopen the .hdd files. */
};

static const uint8_t cromemco_wdi_ports[] = {
    0xE0, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7,
    0xE8, 0xE9, 0xEA, 0xEB, 0xEC, 0xED, 0xEE, 0xEF,
};

/* diskd / diskdir live in the FDC's stubs (cromemco-fdc-stubs.c) and are
 * read by the shared dsk_path(). We set them here too so the WDI works
 * even when the FDC card is disabled; if both cards are on and point at
 * the same directory, this is idempotent. */
extern char *diskdir;
extern char  diskd[];

/* Drive list for the disk activity view (DISK_DISPLAY.md section 5). */
static int wdi_da_list(da_drive_t *out, int max)
{
    int n = 0;
    for (int u = 0; u < 3 && n < max; u++) {
        int online, cyls, heads, spt, wp;
        const char *fn;
        if (cromemco_wdi_unit_info(u, &online, &cyls, &heads, &spt, &wp, &fn) != 0)
            continue;
        da_drive_t *o = &out[n++];
        memset(o, 0, sizeof *o);
        snprintf(o->label, sizeof o->label, "hd%d", u);
        o->unit    = u;
        o->kind    = DA_KIND_HARD;
        o->cyls    = cyls;
        o->heads   = heads;
        o->spt     = spt;
        o->secsize = 512;
        o->mounted = online;
        o->ro      = wp;
        snprintf(o->name, sizeof o->name, "%s", fn ? fn : "");
    }
    return n;
}

void cromemco_wdi_card_init(const char *disks_dir)
{
    if (disks_dir && *disks_dir) {
        size_t n = strlen(disks_dir);
        if (n >= MAX_LFN) n = MAX_LFN - 1;
        memcpy(diskd, disks_dir, n);
        while (n > 0 && (diskd[n - 1] == '/' || diskd[n - 1] == '\\')) n--;
        diskd[n] = 0;
        diskdir = diskd;   /* take dsk_path()'s "user-supplied dir" branch */
    }

    /* Opens hd0.hdd..hd2.hdd from dsk_path(). A missing image logs an
     * "OFFLINE - NO FILE" warning and leaves that unit offline; the card
     * still installs so an image dropped in later works after a reboot. */
    wdi_init();

    s100_register(&cromemco_wdi_card,
                  cromemco_wdi_ports, sizeof cromemco_wdi_ports,
                  0, 0);
    da_register(DA_WDI, "Cromemco WDI-II", wdi_da_list);

    log_status("wdi: disks_dir=%s (hd0.hdd..hd2.hdd)\n",
               (diskd[0] ? diskd : "(none)"));
}
