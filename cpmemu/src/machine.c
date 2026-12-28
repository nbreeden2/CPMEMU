/* machine.c - reset and power-on for the whole machine (FRONT_PANEL.md
 * section 10). Used by MON> RESET, the control port's cpu.reset and the
 * front panel's RESET / EXT CLR / POWER switches, so they all agree. */

#include "machine.h"
#include "cpu.h"
#include "memory.h"
#include "hex.h"
#include "s100.h"
#include "config.h"
#include "cromemco_sdi.h"
#include "imsai_vio.h"
#include "tarbell.h"
#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"

static char *g_rom_path = NULL;

void machine_set_rom(const char *path) {
    free(g_rom_path);
    g_rom_path = path ? _strdup(path) : NULL;
}

uint16_t machine_poweron_pc(void) {
    return g_config.has_autostart ? g_config.autostart : 0x0000;
}

/* Where a reset (not power-on) starts. A Tarbell boot ROM takes the
 * reset: its PROM answers at 0000, so the power-on jump (AUTOSTART)
 * applies at power-on only, as in z80pack with -R (VDM1_CARD.md
 * section 3). */
uint16_t machine_reset_pc(void) {
    return tarbell_rom_fitted() ? 0x0000 : machine_poweron_pc();
}

void machine_reset(int ext_clear) {
    tarbell_rom_arm();              /* reset shows the boot ROM again */
    cpu_reset(machine_reset_pc());
    if (ext_clear) s100_reset_all();
    trace_printf("MACHINE: reset%s, PC=%04X", ext_clear ? " + cards" : "", cpu.pc);
}

uint32_t machine_power_on(void) {
    uint32_t seed = mem_power_on(1, g_config.ram_seed_set, g_config.ram_seed);
    if (g_config.sdi_enabled) cromemco_sdi_power_on(1);
    if (g_rom_path) {
        hex_result_t r;
        if (hex_load(g_rom_path, HEX_MODE_ROM, NULL, &r) != 0 || !r.any_loaded)
            fprintf(stderr, "power-on: ROM %s could not be reloaded\n", g_rom_path);
    }
    imsai_vio_power_on();               /* its firmware lost its ROM marks too */
    s100_reset_all();
    cpu_reset(machine_poweron_pc());
    trace_printf("MACHINE: power on, RAM seed %u, PC=%04X", (unsigned)seed, cpu.pc);
    return seed;
}
