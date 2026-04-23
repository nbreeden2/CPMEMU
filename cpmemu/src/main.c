#include "cpu.h"
#include "memory.h"
#include "hex.h"
#include "tty.h"
#include "fif.h"
#include "io.h"
#include "trace.h"
#include "monitor.h"
#include "config.h"
#include "bp.h"
#include "s100.h"
#include "dazzler.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static const char *rom_path_cli   = NULL;   /* --rom overrides CNF ROM= */
static const char *trace_path_cli = NULL;   /* --trace FILE from the CLI */
static const char *fdc_host       = "127.0.0.1";
static int         fdc_port     = 13740;
static int         no_config    = 0;

static volatile int stop_flag = 0;

/* Called by the monitor's Q command. Sets the main-loop exit flag; the
 * monitor returns normally and the outer loop tears down on next check. */
void emulator_request_exit(void) {
    stop_flag = 1;
}

static BOOL WINAPI console_ctrl(DWORD ctrl) {
    /* Ctrl-Break/close: exit the emulator. Ctrl-C is disabled at console
     * level while in raw mode and is passed through to CP/M. Monitor
     * break is handled in tty.c (Ctrl-\ sets a flag), not here. */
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
        "  --rom PATH     Intel HEX file to load as ROM (overrides CNF ROM=)\n"
        "  --no-config    ignore CPMEMU.CNF; start with 64K RAM, no autostart\n"
        "  --trace FILE   write opcode + FIF trace to FILE\n"
        "  --host H       fdcServer host (default 127.0.0.1)\n"
        "  --port N       fdcServer port (default 13740)\n"
        "  --help         this message\n"
        "\n"
        "Runtime keys:\n"
        "  Ctrl-\\         break into front-panel monitor\n"
        "  Ctrl-Break     exit emulator\n"
        "Monitor commands: G xxxx (run at hex addr), G (resume),\n"
        "                  R (reset), L <file> (load HEX into RAM)\n",
        argv0);
}

static int parse_args(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--rom") == 0 && i + 1 < argc) {
            rom_path_cli = argv[++i];
        } else if (strcmp(argv[i], "--no-config") == 0) {
            no_config = 1;
        } else if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
            trace_path_cli = argv[++i];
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

    mem_rom_clear();

    /* Locate and load CPMEMU.CNF next to the exe, unless --no-config. */
    if (!no_config) {
        char cnf_path[MAX_PATH];
        if (config_path_next_to_exe(cnf_path, sizeof cnf_path) == 0) {
            int rc = config_load(cnf_path);
            if (rc == 0) {
                fprintf(stderr, "config: loaded %s\n", cnf_path);
            } else if (rc < 0) {
                fprintf(stderr, "config: errors in %s\n", cnf_path);
                return 2;
            }
            /* rc == 1 (not present) is fine — defaults apply. */
        }
    }

    /* CLI --rom overrides any ROM= in the CNF. */
    const char *rom_path = rom_path_cli ? rom_path_cli : g_config.rom_path;

    if (rom_path) {
        hex_result_t r;
        if (hex_load(rom_path, HEX_MODE_ROM, NULL, &r) != 0) {
            fprintf(stderr, "ROM load failed: %s\n", rom_path);
            return 2;
        }
        if (!r.any_loaded) {
            fprintf(stderr, "ROM load: no data in %s\n", rom_path);
            return 2;
        }
        fprintf(stderr, "ROM: %s  %04X-%04X (%u bytes)\n",
                rom_path, r.first_addr, r.last_addr, (unsigned)r.bytes_loaded);
    } else {
        fprintf(stderr, "ROM: (none) — 64K RAM\n");
    }

    if (trace_path_cli) {
        if (trace_open(trace_path_cli) != 0) return 4;
        trace_printf("cpmemu starting; rom=%s fdc=%s:%d",
                     rom_path ? rom_path : "(none)", fdc_host, fdc_port);
    }

    if (tty_init() != 0) return 3;
    SetConsoleCtrlHandler(console_ctrl, TRUE);

    /* S-100 card registry: set up the dispatch tables, then register
     * the emulator's built-in cards (SIO, FIF, CP-A). Card-specific
     * backends that need their own setup (e.g. FIF's socket connect)
     * are still called separately below. */
    s100_init();
    io_init();

    /* Keep card ticks (DAZZLER reconnect, frame emit) firing even when
     * tty_rx is blocked waiting for user input at the MON> prompt or
     * for a CP/M console read. Without this hook the initial power-on
     * monitor would hold forever and DAZZLER would never get to
     * connect to its display. */
    tty_set_idle_hook(s100_tick_all);

    /* DAZZLER graphics card. Always registered so ports 0E/0F respond
     * to CP/M programs; external display streaming is gated on a
     * DAZZLER_DISPLAY = host:port entry in CPMEMU.CNF. */
    dazzler_init(g_config.dazzler_host, g_config.dazzler_port);

    /* fdcServer may not be up yet — connect attempt is best-effort; the
     * FIF module will lazily retry on the next disk access. */
    (void)fif_init(fdc_host, fdc_port);

    /* Power-on: CPU in reset state at 0000. If AUTOSTART was requested
     * we jump straight to that address and begin running; otherwise we
     * drop into the front-panel monitor the way a real turnkey system
     * powers up with RUN off. */
    if (g_config.has_autostart) {
        cpu_reset(g_config.autostart);
        fprintf(stderr, "AUTOSTART at %04X\n", g_config.autostart);
    } else {
        cpu_reset(0x0000);
        monitor_enter();
    }

    /* Main loop — step until Ctrl-Break. Large batch amortizes the stop_flag
     * and monitor-request checks. HALT short-circuits cpu_step (returns 4
     * cycles without fetching), so a halted CPU burns no real work while
     * waiting for the batch boundary. Ctrl-\ asks the monitor to take over.
     *
     * Breakpoints are checked before each cpu_step. skip_bp_once is set
     * whenever the monitor returns control so G from a BP'd address can
     * step past the instruction without immediately re-triggering. */
    const int batch = 4096;
    int hit_bp = 0;
    int skip_bp_once = 0;
    while (!stop_flag) {
        for (int i = 0; i < batch; i++) {
            int should_check = (g_bp_count > 0) && !skip_bp_once;
            skip_bp_once = 0;
            if (should_check && bp_is_set(cpu.pc)) { hit_bp = 1; break; }
            cpu_step();
            if (cpu.halted) break;
        }
        if (hit_bp || cpu.halted || tty_monitor_requested()) {
            tty_clear_monitor_request();
            monitor_enter();
            hit_bp = 0;
            skip_bp_once = 1;
        }
        /* Cards that pace themselves (DAZZLER frames, reconnect timers)
         * tick once per batch. Intentionally not called while the monitor
         * owns the foreground — display stays on its last frame, matching
         * the user-visible "CPU paused" state. */
        s100_tick_all();
    }

    s100_shutdown_all();
    fif_shutdown();
    trace_close();
    config_free();
    /* tty_shutdown runs via atexit */
    return 0;
}
