#include "cpu.h"
#include "memory.h"
#include "hex.h"
#include "tty.h"
#include "fif.h"
#include "trace.h"
#include "monitor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const char *rom_path   = NULL;  /* resolved below: tries a few standard locations */
static const char *trace_path = NULL;     /* --trace FILE; unused in phase 1 */
static const char *fdc_host   = "127.0.0.1";
static int         fdc_port   = 13740;    /* unused in phase 1 */

static volatile int stop_flag = 0;

static BOOL WINAPI console_ctrl(DWORD ctrl) {
    /* Ctrl-Break/close: ask the run loop to exit. (Ctrl-C is disabled at
     * console level while in raw mode and is passed through to CP/M.)
     * Restored console mode happens via tty_shutdown registered with atexit. */
    if (ctrl == CTRL_BREAK_EVENT || ctrl == CTRL_CLOSE_EVENT ||
        ctrl == CTRL_C_EVENT) {
        stop_flag = 1;
        tty_request_stop();
        return TRUE;
    }
    return FALSE;
}

static void usage(const char *argv0) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "  --rom PATH     Intel HEX file to load into F800-FFFF\n"
        "                 (default: rom/memon80.hex)\n"
        "  --trace FILE   write opcode + FIF trace to FILE (phase 3)\n"
        "  --host H       fdcServer host (default 127.0.0.1; phase 2)\n"
        "  --port N       fdcServer port (default 13740; phase 2)\n"
        "  --help         this message\n"
        "\n"
        "Runtime keys:\n"
        "  Ctrl-\\         break into front-panel monitor\n"
        "  Ctrl-Break     exit emulator\n"
        "Monitor commands: G xxxx (run at hex addr), G (resume), R (reset)\n",
        argv0);
}

static int parse_args(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--rom") == 0 && i + 1 < argc) {
            rom_path = argv[++i];
        } else if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
            trace_path = argv[++i];
        } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            fdc_host = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            fdc_port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            usage(argv[0]);
            return 1;
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            usage(argv[0]);
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (parse_args(argc, argv)) return 1;

    /* Load ROM into memory before touching the console so error messages
     * go to a normal CMD window. */
    uint16_t start_pc = 0xF800;
    const char *resolved = NULL;
    if (rom_path) {
        FILE *f = fopen(rom_path, "r");
        if (!f) {
            fprintf(stderr, "ROM load failed: cannot open '%s'\n", rom_path);
            return 2;
        }
        fclose(f);
        resolved = rom_path;
    } else {
        const char *fallbacks[] = {
            "rom/memon80.hex",
            "../rom/memon80.hex",
            "../../rom/memon80.hex",
            NULL
        };
        for (int i = 0; fallbacks[i]; i++) {
            FILE *f = fopen(fallbacks[i], "r");
            if (f) { fclose(f); resolved = fallbacks[i]; break; }
        }
    }
    if (!resolved) {
        fprintf(stderr, "ROM load failed: no memon80.hex found in rom/, ../rom/, or ../../rom/\n");
        fprintf(stderr, "Pass --rom PATH to specify an explicit location.\n");
        return 2;
    }
    if (hex_load(resolved, g_mem, &start_pc) != 0) {
        fprintf(stderr, "ROM load failed: %s\n", resolved);
        return 2;
    }

    /* Sanity check: at least some byte in F800-FFFF must be populated. */
    int any_rom = 0;
    for (int a = 0xF800; a <= 0xFFFF; a++) if (g_mem[a] != 0) { any_rom = 1; break; }
    if (!any_rom) {
        fprintf(stderr, "ROM empty: %s has no data in F800-FFFF\n", rom_path);
        return 2;
    }

    if (trace_path) {
        if (trace_open(trace_path) != 0) return 4;
        trace_printf("cpmemu starting; rom=%s fdc=%s:%d", resolved, fdc_host, fdc_port);
    }

    if (tty_init() != 0) return 3;
    SetConsoleCtrlHandler(console_ctrl, TRUE);

    /* fdcServer may not be up yet — connect attempt is best-effort; the
     * FIF module will lazily retry on the next disk access. */
    (void)fif_init(fdc_host, fdc_port);

    cpu_reset(start_pc);

    /* Main loop — step until Ctrl-Break. Large batch amortizes the stop_flag
     * and monitor-request checks. HALT short-circuits cpu_step (returns 4
     * cycles without fetching), so a halted CPU burns no real work while
     * waiting for the batch boundary. Ctrl-\ asks the monitor to take over. */
    const int batch = 4096;
    while (!stop_flag) {
        for (int i = 0; i < batch; i++) cpu_step();
        if (cpu.halted || tty_monitor_requested()) {
            tty_clear_monitor_request();
            monitor_enter();
        }
    }

    fif_shutdown();
    trace_close();
    /* tty_shutdown runs via atexit */
    return 0;
}
