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
#include "bpio.h"
#include "s100.h"
#include "card_desc.h"
#include "tooling.h"
#include "bglog.h"
#include "autostart.h"
#include "dazzler.h"
#include "panel.h"
#include "diskview.h"
#include "disk_timing.h"
#include "machine.h"
#include "cromemco_sdi.h"
#include "imsai_vio.h"
#include "control.h"
#include "speed_meter.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>   /* timeBeginPeriod for ms-precision Sleep */
#endif
#include "plat.h"
#include <stdarg.h>

static const char *rom_path_cli   = NULL;   /* --rom overrides CNF ROM= */
static const char *trace_path_cli = NULL;   /* --trace FILE from the CLI */
static const char *fdc_host       = "127.0.0.1";
static int         fdc_port     = 13740;
static int         host_from_cli  = 0;      /* --host given: overrides CNF FIF_HOST */
static int         port_from_cli  = 0;      /* --port given: overrides CNF FIF_PORT */
static int         no_config    = 0;
static int         no_autostart = 0;   /* --no-autostart (COMPANIONS.md 6) */
static const char *profile_cli  = NULL;     /* --profile NAME loads profiles/NAME.cnf */
/* Profile tooling (tooling.c): print and exit, nothing starts. */
static int         dump_schema  = 0;        /* --dump-schema */
static int         dump_default = 0;        /* --dump-default-cnf */
static int         dry_run      = 0;        /* --dry-run [FILE] */
static const char *dry_run_file = NULL;
static int         show_comp    = 0;        /* --show-companions [FILE] */
static int         show_json    = 0;        /* --json (with --show-companions) */
static int         catchup_cap_cli = -1;    /* --catchup-ms; -1 = not set */

static volatile int stop_flag = 0;

/* Idle callback registered with tty — keeps periodic subsystems alive
 * while the CPU is parked in monitor input or a CP/M console read. */
static void idle_hook(void) {
    s100_tick_all();
    control_tick();
}

/* Called by the monitor's QUIT command. Sets the main-loop exit flag; the
 * monitor returns normally and the outer loop tears down on next check. */
void emulator_request_exit(void) {
    stop_flag = 1;
    tty_request_stop();     /* also wakes a MON> prompt waiting for a key */
}

/* --- CPU speed throttling --------------------------------------------------
 *
 * When g_config.cpu_speed_mhz is nonzero, we pace the run loop to match
 * that emulated clock rate. The measurement window is a "session" that
 * starts fresh whenever the monitor yields control back — otherwise
 * time spent at the MON> prompt would count as "CPU ran nothing while
 * wall time passed" and the emulator would catch up at full speed when
 * execution resumed.
 *
 * speed_session_reset() marks the next throttle call as the start of a
 * new window. The monitor's CLOCK command and monitor_enter both trigger it.
 */
static DWORD    speed_start_ms     = 0;
static uint64_t speed_start_cycles = 0;
static int      speed_session_start_pending = 1;

void speed_session_reset(void) {
    speed_session_start_pending = 1;
    speed_meter_gap();              /* the stop is not counted as running */
}

static void speed_throttle(void) {
    if (g_config.cpu_speed_mhz <= 0) return;
    if (speed_session_start_pending) {
        speed_start_ms     = GetTickCount();
        speed_start_cycles = cpu.cycles;
        speed_session_start_pending = 0;
        return;
    }
    uint64_t elapsed_cycles = cpu.cycles - speed_start_cycles;
    uint64_t expected_ms = elapsed_cycles /
                           ((uint64_t)g_config.cpu_speed_mhz * 1000u);
    DWORD    actual_ms   = GetTickCount() - speed_start_ms;
    if (expected_ms <= (uint64_t)actual_ms) {
        /* CPU is behind wall clock. Running flat-out would catch up
         * (host typically emulates well above the throttled rate),
         * but a long stall produces visible compressed-playback
         * bursts on the DAZZLER and other rendered output. Cap the
         * catch-up: small lags absorb as before, large lags reset
         * the session and accept the lost wall time. */
        if (g_config.catchup_cap_ms > 0) {
            uint64_t lag_ms = (uint64_t)actual_ms - expected_ms;
            if (lag_ms > (uint64_t)g_config.catchup_cap_ms) {
                speed_session_start_pending = 1;
            }
        }
        return;
    }
    DWORD behind_ms = (DWORD)(expected_ms - (uint64_t)actual_ms);
    /* If we're absurdly far ahead (clock jumped, or the system hibernated,
     * or a bug) just restart the window rather than sleeping for minutes. */
    if (behind_ms > 2000) {
        speed_session_start_pending = 1;
        return;
    }
    Sleep(behind_ms);
}

#ifdef _WIN32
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
#else
/* Linux (LINUX_PORT.md decision D1): there is no Ctrl-Break. The terminal
 * is in raw mode, so Ctrl-C reaches CP/M; QUIT at MON> exits. SIGTERM and
 * SIGHUP (the terminal window closed) stop the emulator cleanly, as the
 * Windows close event does. */
static void console_signal(int sig) {
    (void)sig;
    stop_flag = 1;
    tty_request_stop();
}
#endif

static void usage(const char *argv0) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "  --rom PATH     Intel HEX file to load as ROM (overrides CNF ROM=)\n"
        "  --no-config    ignore CPMEMU.CNF; start with 64K RAM, no autostart\n"
        "  --profile NAME load profiles/NAME.cnf (next to the exe) instead of CPMEMU.CNF\n"
        "  --no-autostart don't start the profile's _AUTOSTART companion programs\n"
        "  --trace FILE   write opcode + FIF trace to FILE\n"
        "  --host H       fdcServer host (default 127.0.0.1)\n"
        "  --port N       fdcServer port (default 13740)\n"
        "  --catchup-ms N max wall-clock ms behind real-time before the\n"
        "                 throttle resets instead of sprinting to catch up\n"
        "                 (default 100; 0 = always catch up; overrides\n"
        "                 CATCHUP_MS in the CNF)\n"
        "  --dump-schema  print every card, key and rule as JSON, then exit\n"
        "  --dump-default-cnf\n"
        "                 print the generated default profile, then exit\n"
        "  --dry-run [FILE]\n"
        "                 check a config without starting anything: keys with\n"
        "                 file/line, port map, memory map, errors, and the exit\n"
        "                 code a real start would give (JSON). FILE, or the\n"
        "                 --profile, or CPMEMU.CNF next to the exe\n"
        "  --show-companions [FILE] [--json]\n"
        "                 list the companion programs a config uses (displays,\n"
        "                 players) with the command line that starts each, then\n"
        "                 exit. FILE as for --dry-run\n"
        "  --help         this message\n"
        "\n"
        "Runtime keys:\n"
        "  Ctrl-\\         break into front-panel monitor\n"
        "  Ctrl-Break     exit emulator\n"
        "Monitor commands: GO xxxx (run at hex addr), GO (resume),\n"
        "                  RESET, LOAD <file> (load HEX into RAM), HELP\n",
        argv0);
}

/* Loud, asterisk-bannered stderr message so a fatal error or an important
 * warning stands out from the wall of startup text. */
static void banner_msg(const char *fmt, ...) {
    static const char bar[] =
        "****************************************************\n";
    va_list ap;
    fputc('\n', stderr);
    fputs(bar, stderr);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputs(bar, stderr);
    fputc('\n', stderr);
    fflush(stderr);
}

static int parse_args(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--rom") == 0 && i + 1 < argc) {
            rom_path_cli = argv[++i];
        } else if (strcmp(argv[i], "--no-config") == 0) {
            no_config = 1;
        } else if (strcmp(argv[i], "--no-autostart") == 0) {
            no_autostart = 1;
        } else if (strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
            profile_cli = argv[++i];
        } else if (strcmp(argv[i], "--trace") == 0 && i + 1 < argc) {
            trace_path_cli = argv[++i];
        } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            fdc_host = argv[++i]; host_from_cli = 1;
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            fdc_port = atoi(argv[++i]); port_from_cli = 1;
        } else if (strcmp(argv[i], "--catchup-ms") == 0 && i + 1 < argc) {
            int v = atoi(argv[++i]);
            if (v < 0 || v > 60000) {
                fprintf(stderr, "--catchup-ms must be 0..60000\n");
                return 1;
            }
            catchup_cap_cli = v;
        } else if (strcmp(argv[i], "--dump-schema") == 0) {
            dump_schema = 1;
        } else if (strcmp(argv[i], "--dump-default-cnf") == 0) {
            dump_default = 1;
        } else if (strcmp(argv[i], "--dry-run") == 0) {
            dry_run = 1;
            if (i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0)
                dry_run_file = argv[++i];
        } else if (strcmp(argv[i], "--show-companions") == 0) {
            show_comp = 1;
            if (i + 1 < argc && strncmp(argv[i + 1], "--", 2) != 0)
                dry_run_file = argv[++i];
        } else if (strcmp(argv[i], "--json") == 0) {
            show_json = 1;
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

    /* Profile tooling: print to stdout and exit before anything starts. */
    if (dump_schema)  return tooling_dump_schema();
    if (dump_default) return tooling_dump_default_cnf();
    if (show_json && !show_comp) {
        fprintf(stderr, "--json goes with --show-companions\n");
        return 1;
    }
    if (dry_run || show_comp) {
        mem_rom_clear();
        g_config.control_port   = 13760;
        g_config.catchup_cap_ms = 100;
        g_config.verbose        = 0;
        char cnf_path[MAX_PATH];
        if (dry_run_file) {
            snprintf(cnf_path, sizeof cnf_path, "%s", dry_run_file);
        } else if ((profile_cli ? config_path_for_profile(profile_cli, cnf_path,
                                                          sizeof cnf_path)
                                : config_path_next_to_exe(cnf_path,
                                                          sizeof cnf_path)) != 0) {
            fprintf(stderr, "%s: cannot locate the config\n",
                    dry_run ? "--dry-run" : "--show-companions");
            return 2;
        }
        if (dry_run) return tooling_dry_run(cnf_path, dry_run_file || profile_cli);
        return tooling_show_companions(cnf_path, dry_run_file || profile_cli, show_json);
    }

    fprintf(stderr, "CPMEMU by " CPMEMU_AUTHOR " Version " CPMEMU_VERSION "\n");

    mem_rom_clear();

    /* Config defaults — in effect for both --no-config runs and CNF
     * files that don't set the corresponding keys. */
    g_config.control_port    = 13760;
    g_config.catchup_cap_ms  = 100;
    g_config.verbose         = 1;

    /* Locate and load the config next to the exe, unless --no-config.
     * --profile NAME redirects to profiles/NAME.cnf; otherwise the
     * default CPMEMU.CNF loads. */
    char cnf_path[MAX_PATH] = "";
    if (!no_config) {
        int got;
        if (profile_cli) {
            got = config_path_for_profile(profile_cli, cnf_path, sizeof cnf_path);
        } else {
            got = config_path_next_to_exe(cnf_path, sizeof cnf_path);
        }
        if (got == 0) {
            int rc = config_load(cnf_path);
            if (rc == 0) {
                log_status("config: loaded %s\n", cnf_path);
            } else if (rc < 0) {
                fprintf(stderr, "config: errors in %s\n", cnf_path);
                return 2;
            } else if (rc == 1 && profile_cli) {
                /* Missing profile file is fatal; missing default CPMEMU.CNF
                 * is fine (defaults apply). */
                fprintf(stderr, "config: profile not found: %s\n", cnf_path);
                return 2;
            }
        }
        /* No FIF = line means no FIF disk controller, like any other
         * card (all cards default off). */
    }

    /* Background messages (displays connecting, modem rings, ...) are
     * logged to logs\cpmemu.log from here on (COMPANIONS.md 8.3). */
    bglog_open(cnf_path[0] ? cnf_path : NULL);

    /* CLI --catchup-ms overrides any CATCHUP_MS in the CNF. */
    if (catchup_cap_cli >= 0) {
        g_config.catchup_cap_ms = (uint32_t)catchup_cap_cli;
    }
    if (g_config.cpu_speed_mhz > 0) {
        if (g_config.catchup_cap_ms > 0) {
            log_status("CPU speed: %d MHz, catchup cap: %u ms\n",
                    g_config.cpu_speed_mhz,
                    (unsigned)g_config.catchup_cap_ms);
        } else {
            log_status("CPU speed: %d MHz, catchup cap: disabled\n",
                    g_config.cpu_speed_mhz);
        }
    } else {
        log_status("CPU speed: unlimited (catchup cap n/a)\n");
    }

    /* RAM_POWERON = random: RAM wakes up holding random data, as on the
     * real machine (FRONT_PANEL.md 10.1). Before the ROM load, which
     * writes over its part. Zero (the default) leaves memory as it is. */
    if (g_config.ram_poweron_random) {
        uint32_t seed = mem_power_on(1, g_config.ram_seed_set, g_config.ram_seed);
        log_status("RAM: random at power-on (seed %u)\n", (unsigned)seed);
    }

    /* CLI --rom overrides any ROM= in the CNF. */
    const char *rom_path = rom_path_cli ? rom_path_cli : g_config.rom_path;
    machine_set_rom(rom_path);          /* the panel's POWER reloads it */

    if (rom_path) {
        hex_result_t r;
        if (hex_load(rom_path, HEX_MODE_ROM, NULL, &r) != 0) {
            banner_msg("ROM load FAILED - cannot load '%s'.\n"
                       "The system boots CP/M through this ROM and will not run\n"
                       "without it. Check the ROM = path in your .cnf (it is\n"
                       "resolved relative to that .cnf file's own folder).\n",
                       rom_path);
            return 2;
        }
        if (!r.any_loaded) {
            banner_msg("ROM load FAILED - no data in '%s'.\n", rom_path);
            return 2;
        }
        log_status("ROM: %s  %04X-%04X (%u bytes)\n",
                rom_path, r.first_addr, r.last_addr, (unsigned)r.bytes_loaded);
    } else {
        banner_msg("WARNING: no ROM loaded (64K RAM).\n"
                   "This machine boots CP/M via a boot ROM (e.g. MEMON/80 at\n"
                   "F800). With no ROM, \"GO F800\" just executes RAM/NOPs and\n"
                   "appears to hang. Set \"ROM =\" in your .cnf (or pass --rom)\n"
                   "if you meant to boot CP/M.\n");
    }

    if (trace_path_cli) {
        if (trace_open(trace_path_cli) != 0) return 4;
        trace_printf("cpmemu starting; rom=%s fdc=%s:%d",
                     rom_path ? rom_path : "(none)", fdc_host, fdc_port);
    }

    if (tty_init() != 0) return 3;
#ifdef _WIN32
    SetConsoleCtrlHandler(console_ctrl, TRUE);
#else
    signal(SIGTERM, console_signal);
    signal(SIGHUP,  console_signal);
    signal(SIGINT,  console_signal);
#endif

    /* Bring Sleep up to 1 ms resolution so CPU_SPEED throttling is
     * accurate. Without this, Sleep(1) can take ~15 ms on Windows,
     * which limits the achievable emulated MHz badly. Matched with
     * timeEndPeriod on the way out. Harmless when throttling is off. */
#ifdef _WIN32
    timeBeginPeriod(1);
#endif

    /* S-100 card registry: set up the dispatch tables, then register
     * the emulator's built-in cards (SIO, FIF, CP-A). Card-specific
     * backends that need their own setup (e.g. FIF's socket connect)
     * are still called separately below. */
    s100_init();
    io_init();
    /* IMSAI VIO: after ROM= so it can refuse a boot ROM in its block. */
    if (g_config.vio_enabled) {
        char err[512];
        if (imsai_vio_init(err, sizeof err) != 0) {
            banner_msg("%s", err);
            return 2;
        }
    }
    if (g_config.ram_poweron_random && g_config.sdi_enabled)
        cromemco_sdi_power_on(1);       /* 48KTP pages wake up random too */

    /* Preset the CP-A DATA switches if the CNF asked (RDOS boot options). */
    if (g_config.has_startup_switches) {
        io_set_switches(g_config.startup_switches);
        log_status("switches: preset to %02X\n", g_config.startup_switches);
    }

    /* Keep card ticks (DAZZLER reconnect, frame emit) and the control
     * protocol listener firing even when tty_rx is blocked waiting
     * for user input at the MON> prompt or for a CP/M console read.
     * Without this, the initial power-on monitor would hold forever
     * and the control port wouldn't even accept connections. */
    tty_set_idle_hook(idle_hook);

    /* DAZZLER graphics card. Default-installed so ports 0E/0F respond
     * to CP/M programs; external display streaming is gated on a
     * DAZZLER_DISPLAY = host:port entry in CPMEMU.CNF. Suppressed
     * entirely by DAZZLER = off in CPMEMU.CNF. */
    /* Graphical front panel (FRONT_PANEL.md): a port-less card whose
     * tick keeps the link to frontpanel-display. */
    if (g_config.frontpanel_enabled) panel_init();
    /* Disk activity display (DISK_DISPLAY.md): same pattern, and only with
     * a disk controller whose disk work is inside cpmemu (config.c warned
     * at load time otherwise). */
    if (g_config.diskview_enabled && !config_diskview_blocked()) diskview_init();

    if (g_config.dazzler_enabled) {
        dazzler_init(g_config.dazzler_host, g_config.dazzler_port,
                     (uint8_t)card_desc_effective_base(card_desc_find("DAZZLER"), 0));
    } else {
        log_status("dazzler: disabled by config\n");
    }

    /* Every card is registered now: report any port two or more cards
     * decode outside a share-by-design group. The machine still runs
     * (period-correct: real S-100 let you strap two boards onto one
     * port) - reads wire-AND, writes reach every card. */
    (void)s100_check_overlaps();
    (void)card_desc_check_registered();   /* descriptor vs bus (dev check) */

    /* Control protocol — TCP listener for programmatic access (MCP
     * bridge, test scripts). Disabled if CONTROL_PORT = 0. */
    (void)control_init(g_config.control_port);

    /* FIF disk controller. One exe links both backends; the CNF's FIF= key
     * picks one at runtime (default = internal, so no server is needed):
     *   internal  - the built-in in-process C disk core, served from a
     *               diskmap.json (FIF_DISKMAP=). No fdcServer, no socket.
     *   fdcserver - David McNaughton's fdcServer over TCP (FIF_HOST/_PORT,
     *               or --host/--port). Best-effort connect; the FIF module
     *               lazily retries on the next disk access. */
    if (g_config.fif_enabled) {
        if (g_config.fif_backend == FIF_BACKEND_FDCSERVER) {
            const char *h = fdc_host;
            int         p = fdc_port;
            if (!host_from_cli && g_config.fif_host) h = g_config.fif_host;
            if (!port_from_cli && g_config.fif_port) p = g_config.fif_port;
            fdc_host = h; fdc_port = p;   /* reflected in the boot banner */
            (void)fif_init(h, p);
            log_status("FIF: fdcserver backend - %s:%d\n", h, p);
        } else {
            const char *dm = g_config.fif_local_diskmap
                             ? g_config.fif_local_diskmap : "diskmap.json";
            int nm = fif_local_enable(dm);
            if (nm < 0) {
                banner_msg("FIF (internal) FAILED: cannot load diskmap\n"
                           "  %s\n"
                           "Set FIF_DISKMAP in CPMEMU.CNF, or use FIF = fdcserver.",
                           dm);
                return 2;
            }
            log_status("FIF: internal disk core - %d drive(s) from %s\n", nm, dm);
        }
    }

    /* Disk timing (DISK_DISPLAY.md 8-9): the *_TIMING keys of the fitted
     * controllers, now that each (the FIF just above) has registered with
     * disk_activity. */
    dt_init();

    /* Apply CPU personality from config — drives the disassembler,
     * register display, and 8080-mode opcode trap. Runtime-overridable
     * via the monitor's MODE command (and the override survives RESET / GO). */
    cpu_personality = (g_config.cpu_personality == 1) ? PERS_8080 : PERS_Z80;
    cpu_trap_mode   = (g_config.cpu_trap_mode == 1)   ? TRAP_TRAP : TRAP_NOP;
    if (cpu_personality == PERS_8080) {
        log_status("CPU: 8080 %s\n",
                cpu_trap_mode == TRAP_TRAP ? "TRAP" : "NOP");
    } else {
        log_status("CPU: Z80\n");
    }

    /* Companion programs marked _AUTOSTART (COMPANIONS.md section 6).
     * After every card and serial backend is set up; before going live,
     * so what it reports prints with the rest of start-up. */
    if (no_autostart) log_status("autostart: off (--no-autostart)\n");
    else              autostart_companions();

    /* Start-up is over: the console now belongs to MON> or the emulated
     * program, so background messages stop printing at random (bglog.h). */
    bglog_go_live();

    /* Power-on: CPU in reset state at 0000. If AUTOSTART was requested
     * we jump straight to that address and begin running; otherwise we
     * drop into the front-panel monitor the way a real turnkey system
     * powers up with RUN off. */
    if (g_config.has_autostart) {
        cpu_reset(g_config.autostart);
        log_status("AUTOSTART at %04X\n", g_config.autostart);
        monitor_welcome_once();
    } else {
        cpu_reset(0x0000);
        control_event_monitor_entered("power-on");
        monitor_enter();
        control_event_monitor_exited();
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
        int pause_request = 0;

        /* STOPPED (FRONT_PANEL.md section 9): the CPU holds with no MON>
         * prompt, the real machine's WAIT state. Cards, the control port
         * and the console keep running. Ctrl-\ still opens MON>, and
         * leaving MON> runs the CPU again, as GO does. The front panel
         * also holds the CPU here while its POWER is off or RESET is held,
         * and runs a SINGLE STEP from here, between batches. */
        if (control_cpu_stopped() || panel_cpu_held()) {
            if (tty_monitor_requested()) {
                tty_clear_monitor_request();
                control_event_monitor_entered("break");
                monitor_enter();
                control_event_monitor_exited();
                control_set_stopped(0);
                skip_bp_once = 1;
            } else {
                if (!panel_cpu_held()) panel_run_step();
                s100_tick_all();
                control_tick();
                tty_pump_stdin();
                Sleep(5);
            }
            speed_session_reset();
            continue;
        }
        speed_meter_batch(cpu.cycles);
        for (int i = 0; i < batch; i++) {
            int should_check = (g_bp_count > 0) && !skip_bp_once;
            skip_bp_once = 0;
            if (should_check && bp_is_set(cpu.pc)) { hit_bp = 1; break; }
            cpu_step();
            /* BPIO trips inside io_in/io_out (called from cpu_step).
             * The I/O has already executed when we see the flag — the
             * "next instr after I/O" PC is what got captured. No
             * skip-once logic needed: resume executes the next
             * instruction, only re-trips on the next matching I/O. */
            if (g_bpio_hit) break;
            /* With a front panel connected, HALT is what it is on the real
             * machine: the CPU sits in HLTA (lit on the panel) until an
             * interrupt or RESET, without opening MON> (FRONT_PANEL D6). */
            if (cpu.halted && !panel_halt_runs()) break;
            if (control_pause_requested()) { pause_request = 1; break; }
        }
        int halt_stop = cpu.halted && !panel_halt_runs();
        if (cpu.halted && !halt_stop && g_config.cpu_speed_mhz == 0)
            Sleep(1);                       /* halted, unthrottled: don't spin */
        if (pause_request) {
            control_clear_pause_request();
            control_set_stopped(1);
            control_event_cpu_stopped("pause");
        }
        if (hit_bp || g_bpio_hit) {
            control_event_cpu_stopped("breakpoint");
        } else if (halt_stop) {
            control_event_cpu_stopped("halt");
        }
        if (hit_bp || g_bpio_hit || halt_stop || tty_monitor_requested() || pause_request) {
            int monitor_was_requested = tty_monitor_requested();
            tty_clear_monitor_request();
            /* Pause from control protocol does NOT enter the interactive
             * monitor — the CPU just stops and waits for the next
             * cpu.run. Halt/bp/Ctrl-\ still open the MON> prompt. */
            if (!pause_request) {
                /* Tell subscribed control clients we're entering MON> so
                 * they can begin driving the prompt over the socket. The
                 * reason mirrors why we stopped, in priority order. */
                const char *reason = "unknown";
                if (halt_stop)             reason = "halt";
                else if (hit_bp || g_bpio_hit) reason = "breakpoint";
                else if (monitor_was_requested) reason = "break";
                control_event_monitor_entered(reason);
                monitor_enter();
                control_event_monitor_exited();
            }
            hit_bp = 0;
            skip_bp_once = 1;
            /* Wall time passed in the monitor while cpu.cycles didn't
             * advance — forget that window so the throttle doesn't try
             * to sprint to catch up when execution resumes. */
            speed_session_reset();
        }
        /* Cards that pace themselves (DAZZLER frames, reconnect timers)
         * tick once per batch. Intentionally not called while the monitor
         * owns the foreground — display stays on its last frame, matching
         * the user-visible "CPU paused" state. */
        s100_tick_all();
        control_tick();
        /* Pump host stdin every batch so the break key (Ctrl-\) is
         * caught regardless of which SIO backend is active. With the
         * CMD backend, tty_rx pumps as a side effect; with TCP/USB-COM
         * backends, nothing else would ever read stdin and the break
         * key would silently pile up in the OS console queue. */
        tty_pump_stdin();
        speed_throttle();
    }

    control_shutdown();
    s100_shutdown_all();
    autostart_shutdown();               /* after the cards drop their links */
    fif_shutdown();
    trace_close();
    config_free();
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    /* tty_shutdown runs via atexit */
    return 0;
}
