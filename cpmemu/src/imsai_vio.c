/* imsai_vio.c - IMSAI VIO video board, card core (VIO_CARD.md phase 1).
 *
 * The board is a 4K block of memory and nothing else: 2K of screen RAM
 * whose top byte doubles as the command port, then 2K of firmware ROM.
 * Screen reads are plain RAM reads (the CPU path is not slowed); the
 * card watches writes to the RAM half so it can latch the command byte.
 * Streaming the screen to vio-display comes in phase 2. */

#include "imsai_vio.h"
#include "s100.h"
#include "memory.h"
#include "hex.h"
#include "config.h"
#include "trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

#define VIO_SNAPSHOT_VERSION 1

#define VIO_RAM_SIZE  0x0800
#define VIO_ROM_OFF   0x0800
#define VIO_ROM_SIZE  0x0800
#define VIO_CMD_OFF   0x07FF
#define VIO_LATCH_MASK 0x1F    /* D0-D4 reach the 74LS374 (U41) */

static struct {
    int      installed;
    uint16_t base;
    uint8_t  latch;
    char    *rom_path;         /* NULL = empty socket */
} vio;

uint8_t  imsai_vio_latch(void) { return vio.latch; }
uint16_t imsai_vio_base(void)  { return vio.base; }

/* <folder of cpmemu.exe>/rom/viofm1.hex: where the package keeps it. */
static char *default_rom_path(void) {
    char buf[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, buf, sizeof buf);
    if (n == 0 || n >= sizeof buf) return NULL;
    char *sep = NULL;
    for (char *p = buf; *p; p++) if (*p == '\\' || *p == '/') sep = p;
    if (!sep) return NULL;
    char s = *sep;
    sep[1] = 0;
    size_t need = strlen(buf) + 32;
    char *out = (char *)malloc(need);
    if (out) snprintf(out, need, "%srom%cviofm1.hex", buf, s);
    return out;
}

static const char *mode_name(uint8_t l) {
    switch ((l >> 2) & 3) {
    case 0:  return "blank";
    case 1:  return "upper 128";
    case 2:  return "lower 128";
    default: return "256 graphics";
    }
}

/* ---------------------------------------------------------- bus hooks */

static void vio_mem_write(uint16_t addr, uint8_t val) {
    /* The RAM byte is already stored; the command port also latches. */
    if ((uint16_t)(addr - vio.base) == VIO_CMD_OFF) {
        uint8_t l = (uint8_t)(val & VIO_LATCH_MASK);
        if (l != vio.latch)
            trace_printf("VIO: command %02X (%d cols, %d lines, %s%s)", l,
                         (l & 1) ? 40 : 80, (l & 2) ? 12 : 24, mode_name(l),
                         (l & 0x10) ? ", reverse" : "");
        vio.latch = l;
    }
}

/* RESET clears the latch (screen blank) [VERIFY: U41's reset wiring];
 * the static 2102s keep the screen. The firmware's INIT sets 08h. */
static void vio_reset(void) {
    vio.latch = 0;
}

static const char *vio_status_line(void) {
    static char buf[160];
    uint8_t l = vio.latch;
    snprintf(buf, sizeof buf,
             "%04X-%04X screen, %04X-%04X %s  cmd=%02X (%dx%d, %s%s)",
             vio.base, vio.base + VIO_RAM_SIZE - 1,
             vio.base + VIO_ROM_OFF, vio.base + VIO_ROM_OFF + VIO_ROM_SIZE - 1,
             vio.rom_path ? "firmware" : "empty socket",
             l, (l & 1) ? 40 : 80, (l & 2) ? 12 : 24, mode_name(l),
             (l & 0x10) ? ", reverse" : "");
    return buf;
}

static void vio_serialize(FILE *f) {
    fputc(VIO_SNAPSHOT_VERSION & 0xFF, f);
    fputc((VIO_SNAPSHOT_VERSION >> 8) & 0xFF, f);
    fputc(vio.latch, f);
}

static void vio_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    int version = lo | (hi << 8);
    if (version != VIO_SNAPSHOT_VERSION) {
        fprintf(stderr, "vio: snapshot version %d unsupported; state unchanged\n",
                version);
        return;
    }
    int l = fgetc(f);
    if (l < 0) return;
    vio.latch = (uint8_t)(l & VIO_LATCH_MASK);
}

static s100_card_t vio_card = {
    .name        = "IMSAI VIO",
    .reset       = vio_reset,
    .mem_write   = vio_mem_write,
    .status      = vio_status_line,
    .serialize   = vio_serialize,
    .deserialize = vio_deserialize,
};

/* --------------------------------------------------------------- init */

static int load_rom(char *err, size_t errlen) {
    hex_result_t r;
    if (hex_load(vio.rom_path, HEX_MODE_ROM, NULL, &r) != 0 || !r.any_loaded) {
        snprintf(err, errlen,
                 "VIO firmware load FAILED - cannot load '%s'.\n"
                 "Check VIO_ROM in your .cnf (resolved relative to that .cnf's\n"
                 "folder; unset = rom\\viofm1.hex beside cpmemu), or set\n"
                 "VIO_ROM = none for an empty socket.\n", vio.rom_path);
        return -1;
    }
    uint16_t lo = (uint16_t)(vio.base + VIO_ROM_OFF);
    uint16_t hi = (uint16_t)(lo + VIO_ROM_SIZE - 1);
    if (r.first_addr < lo || r.last_addr > hi) {
        snprintf(err, errlen,
                 "VIO firmware '%s' loads at %04X-%04X,\n"
                 "outside the board's ROM window %04X-%04X (VIO_BASE = %04X).\n"
                 "The stock firmware is assembled for VIO_BASE = F000.\n",
                 vio.rom_path, r.first_addr, r.last_addr, lo, hi, vio.base);
        return -1;
    }
    return 0;
}

int imsai_vio_init(char *err, size_t errlen) {
    memset(&vio, 0, sizeof vio);
    vio.base = g_config.vio_base;

    /* Two boards answering the same addresses is a dead machine with no
     * visible cause, so refuse (VIO_CARD.md section 5). Only ROM= has
     * marked ROM at this point. */
    for (uint32_t a = vio.base; a < (uint32_t)vio.base + 0x1000; a++) {
        if (mem_is_rom((uint16_t)a)) {
            snprintf(err, errlen,
                     "VIO clash - the boot ROM (ROM = %s)\n"
                     "occupies %04X, inside the VIO's block %04X-%04X.\n"
                     "The VIO firmware sits where MEMON/80 does (F800). A VIO\n"
                     "machine boots from the MPU-A ROM instead:\n"
                     "    ROM       = ../rom/mpu-a-rom.hex\n"
                     "    AUTOSTART = D800\n",
                     g_config.rom_path ? g_config.rom_path : "?",
                     (unsigned)a, vio.base, vio.base + 0x0FFF);
            return -1;
        }
    }

    const char *cfg = g_config.vio_rom_path;
    if (cfg && _stricmp(cfg, "none") == 0) {
        vio.rom_path = NULL;
    } else if (cfg) {
        vio.rom_path = _strdup(cfg);
    } else {
        vio.rom_path = default_rom_path();
        if (!vio.rom_path) {
            snprintf(err, errlen, "VIO: cannot find cpmemu's folder for "
                     "rom\\viofm1.hex; set VIO_ROM.\n");
            return -1;
        }
    }
    if (vio.rom_path && load_rom(err, errlen) != 0) return -1;

    s100_register(&vio_card, NULL, 0, vio.base, VIO_RAM_SIZE);
    vio.installed = 1;
    vio.latch = 0;
    log_status("vio: screen %04X-%04X, firmware %s\n",
               vio.base, vio.base + VIO_RAM_SIZE - 1,
               vio.rom_path ? vio.rom_path : "none (empty socket)");
    return 0;
}

void imsai_vio_power_on(void) {
    if (!vio.installed || !vio.rom_path) return;
    char err[256];
    if (load_rom(err, sizeof err) != 0)
        fprintf(stderr, "power-on: %s", err);
}
