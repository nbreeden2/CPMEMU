#ifndef CPMEMU_CONFIG_H
#define CPMEMU_CONFIG_H

#include <stdint.h>

/* The one place the version is set: the banner, the control protocol's
 * emulator.version and packaging\make-dist.ps1 (package/zip name) all
 * read it from here. Add a matching entry to packaging\CHANGELOG.md. */
#define CPMEMU_VERSION "2.02"
#define CPMEMU_AUTHOR  "RetroTechReboot@gmail.com"

/* Stderr print gated by g_config.verbose >= 1. Use for status /
 * initialization messages that are nice but not load-bearing — they
 * scroll past at boot and can be silenced by VERBOSE = 0 in CPMEMU.CNF.
 * Errors and warnings should still use plain fprintf(stderr, ...) so
 * they survive a VERBOSE = 0 run. Banner output (the program identity
 * line printed before config loads) is also plain fprintf because
 * VERBOSE hasn't been parsed yet at that point. */
void log_status(const char *fmt, ...);

/* FIF disk-controller backend, selected by the CNF's FIF= key. */
enum { FIF_BACKEND_INTERNAL = 0, FIF_BACKEND_FDCSERVER = 1 };

/* One instance of a two-channel serial card (SIO-2 or 88-2SIO). The
 * instance names and default bases come from the card's descriptor
 * (card_desc.c): SIO2, SIO2B, SIO2C, SIO2D / SIO88 .. SIO88D. */
#define CFG_UART_INSTANCES 4

/* What is plugged into a serial channel (COMPANIONS.md section 4.1): the
 * <channel>_DEVICE key. It only describes the wiring - the emulator runs
 * the same either way - so cpmemu knows which companion program goes with
 * the channel. CFG_DEV_NONE (0) is the default. */
enum {
    CFG_DEV_NONE = 0, CFG_DEV_TEK, CFG_DEV_TERMINAL, CFG_DEV_PLOTTER,
    CFG_DEV_PRINTER, CFG_DEV_MIDI, CFG_DEV_SERIAL
};
/* "none", "tek", ... for a CFG_DEV_ value. */
const char *config_device_name(int dev);

/* A serial channel's attachment: <channel>_DEVICE and _AUTOSTART. */
typedef struct {
    int       device;           /* CFG_DEV_*                               */
    int       autostart;        /* start the device's companion program    */
} cfg_chan_att_t;

typedef struct {
    int       enabled;          /* <name> = on/off                         */
    int       base_set;         /* <name>_BASE given                       */
    uint8_t   base;             /* jumpered base (SIO-2: the 16-port block) */
    char     *cha_spec;         /* <name>_CHA backend, NULL = absent       */
    char     *chb_spec;
    int       cha_baud;         /* <name>_CHA_BAUD TX throttle, 0 = off    */
    int       chb_baud;
    cfg_chan_att_t cha_att;     /* <name>_CHA_DEVICE / _CHA_AUTOSTART      */
    cfg_chan_att_t chb_att;
} cfg_uart_card_t;

/* Parsed CPMEMU.CNF. Fields are populated by config_load; consumers read
 * them directly. rom_path is non-NULL iff the CNF supplied a ROM= entry.
 * rom_path is an absolute path when the CNF value was relative, resolved
 * against the CNF file's own directory. has_autostart distinguishes
 * "AUTOSTART=0000" from "no AUTOSTART key". */
typedef struct {
    char     *rom_path;
    int       has_autostart;
    uint16_t  autostart;
    /* Preset CP-A DATA switches (port FF input) at startup. RDOS reads
     * these as boot options (e.g. switch 4 = fixed baud). Without this
     * the only way to set them is the interactive MON KEY command. */
    int       has_startup_switches;
    uint8_t   startup_switches;
    /* Power-on memory (FRONT_PANEL.md section 10.1). ram_poweron_random:
     * fill RAM with random data at start-up (the panel's POWER switch
     * always does). ram_seed_set: use ram_seed so the pattern repeats. */
    int       ram_poweron_random;
    int       ram_seed_set;
    uint32_t  ram_seed;
    /* DAZZLER display program location. dazzler_host is non-NULL iff the
     * CNF had a DAZZLER_DISPLAY = host:port entry. The DAZZLER card is
     * registered unconditionally; this only controls whether the card
     * tries to stream frames to an external display. */
    char     *dazzler_host;
    uint16_t  dazzler_port;
    /* DAZZLER_BASE: the strapped port pair (default 0E/0F). */
    int       dazzler_base_set;
    uint8_t   dazzler_base;
    /* Emulated CPU clock speed in MHz. 0 = unlimited (run at host
     * speed). main.c throttles the run loop to this rate via Sleep
     * when non-zero. Runtime-adjustable via the monitor's CLOCK command. */
    int       cpu_speed_mhz;
    /* Cap on how far behind wall clock the throttle will let cpu.cycles
     * fall before resetting the session instead of sprinting to catch
     * up. Sprinting after a host-side stall (audio init, scheduler
     * preemption) shows up as visible "fast-forward" bursts on rendered
     * output. Default 100 ms; 0 disables the cap (always catch up).
     * CNF key CATCHUP_MS, CLI override --catchup-ms N. */
    uint32_t  catchup_cap_ms;
    /* Startup chatter level. 0 = banner + errors only. 1 = default
     * (banner, ROM/CPU info, card init lines). 2 = reserved for future
     * extra detail. Async network announces (bind/connect/disconnect)
     * always go to trace.log regardless of this setting. */
    int       verbose;
    /* CPU personality and 8080-mode trap behavior. Defaults: Z80, NOP.
     *   "Z80"        → cpu_pers = Z80
     *   "8080"       → cpu_pers = 8080, trap_mode = NOP
     *   "8080-NOP"   → same as 8080
     *   "8080-TRAP"  → cpu_pers = 8080, trap_mode = TRAP
     * Runtime-adjustable via the monitor's MODE command. */
    int       cpu_personality;       /* 0=Z80, 1=8080 (matches enum) */
    int       cpu_trap_mode;         /* 0=NOP, 1=TRAP */
    /* Control protocol TCP listener port. 0 = disabled. Default 13760
     * set by config_load when key absent. */
    uint16_t  control_port;
    /* SIO_BACKEND — the placeholder SIO card. NULL = key absent
     * (io_init treats as "cmd"). Known forms: cmd, tcp:HOST:PORT,
     * tcp-listen:PORT, com:COMn:baud,DPS, file:PATH,
     * modem:[opts]. io.c owns the parsing.
     * The placeholder is suppressed when any of the SIO2_xxx /
     * SIO88_xxx keys below are present — proper-card path takes over. */
    char     *sio_backend_spec;
    /* CON_AUX — VT100/VT132 AUX-port relay target. Same spec syntax as
     * SIO_BACKEND. When set (and the console is on the CMD backend),
     * console TX bracketed by the VT132 AUX escapes ESC[?38h .. ESC<ETX>
     * is diverted here instead of the host console — typically
     * tcp-listen:PORT for a tek-display Tek 4010. NULL = key absent, no
     * relay (ESC[?38h just passes through to conhost, which ignores it). */
    char     *con_aux_spec;
    /* The proper IMSAI SIO-2 (2x 8251) and MITS 88-2SIO (2x 6850) cards,
     * up to four of each, indexed like their descriptor instances
     * (sio2[1] = SIO2B). A card installs when enabled AND at least one
     * channel spec is not off; installing any suppresses the SIO_BACKEND
     * placeholder. Each channel takes the SIO_BACKEND-style spec.
     *
     * The *_BAUD throttle: 0 (default) means TxRDY is always set - bytes
     * go out as fast as the CPU writes them, which on an unlimited host
     * CPU can overrun a downstream decoder (the Tek display at 19200 saw
     * this with 200KB plot files). Non-zero clears TxRDY for 10 bit-times
     * at that baud after each byte (8N1 assumed). Range 1..1000000. */
    cfg_uart_card_t sio2[CFG_UART_INSTANCES];
    cfg_uart_card_t sio88[CFG_UART_INSTANCES];
    /* Cromemco TU-ART. Up to three independent cards, each at its
     * own port base. 0a is the master (with five timers) at ports
     * 0x00-0x09; 1a at 0x20-0x24; 1b at 0x50-0x54. TUARTxx = on/off
     * fits the card; TUARTxx_CHA is its backend (same syntax as
     * SIO2_CHA; NULL = fitted with nothing attached). The older form
     * TUARTxx = <backend> still works: it sets the backend and fits the
     * card. Baud throttle is informational only - the HAL doesn't gate
     * TBE on it yet. */
    int       tuart0a_enabled;
    char     *tuart0a_spec;
    int       tuart0a_baud;
    int       tuart1a_enabled;
    char     *tuart1a_spec;
    int       tuart1a_baud;
    int       tuart1b_enabled;
    char     *tuart1b_spec;
    int       tuart1b_baud;
    /* TUARTxx_CHA_DEVICE / _CHA_AUTOSTART: [0] 0A, [1] 1A, [2] 1B. */
    cfg_chan_att_t tuart_att[3];
    /* Cromemco 4FDC/16FDC. CFDC=on/off card-level enable (default on
     * but only installed if at least one drive path is set).
     * CFDC_DISKS_DIR is the host directory holding disk images;
     * CFDC_DRIVE_A..D are filenames inside it (no path; the upstream
     * FDC concatenates dir + '/' + filename). NULL drive entries
     * mean "drive not installed." */
    int       cfdc_enabled;
    char     *cfdc_disks_dir;
    char     *cfdc_drive_path[4];
    /* Tarbell 1011D floppy controller (tarbell.c). TARBELL = on fits it
     * at tarbell_base (F8-FC); TARBELL_ROM its boot ROM at 0000. Images
     * are TARBELL_DRIVE_A..D, bare names inside TARBELL_DISKS_DIR. One of
     * the disk controllers only one of which may be on. */
    int       tarbell_enabled;
    uint8_t   tarbell_base;
    int       tarbell_rom;
    char     *tarbell_disks_dir;
    char     *tarbell_drive_path[4];
    char     *tarbell_state_file;  /* the TARBELL.disks.cnf MON> TARBELL rewrites */
    /* Cromemco WDI-II hard-disk controller (ports E0-EF). WDI=on
     * installs it; the images are hd0.hdd..hd2.hdd inside WDI_DISKS_DIR,
     * which defaults to the FDC's CFDC_DISKS_DIR when unset (a real
     * Cromemco system keeps floppies and hard-disk images together). */
    int       wdi_enabled;
    char     *wdi_disks_dir;
    /* Cromemco RDOS-3 / CDOS memory banking on port 0x40: ONE-HOT bank
     * select + a C000-DFFF boot-ROM overlay that drops on the first
     * OUT 40h. Distinct from (and mutually exclusive with) the binary
     * Z80pack MMU. Off by default; opt-in via CROMEMCO_BANK=on. */
    int       cromemco_bank_enabled;
    /* Cromemco D+7A I/O. Default off; flip to on to install at the
     * configured port base (default 0x18: 18 digital + 19-1F analog).
     * Talks to d7a-player via TCP (default 127.0.0.1:13753). See
     * D7A_CARD.md for the full design + wire protocol. */
    int       d7a_enabled;
    uint8_t   d7a_port_base;
    char     *d7a_host;            /* NULL ⇒ default 127.0.0.1 */
    int       d7a_port_tcp;        /* 0    ⇒ default 13753     */
    uint8_t   d7a_dig_in_default;  /* digital-in value when player offline */
    /* Cromemco SDI colour-graphics card (ports 80h-83h). Off by
     * default; opt-in via SDI=on. sdi_host non-NULL iff SDI_HOST is
     * set; the external sdi-display process is contacted at
     * sdi_host:sdi_port_tcp (default port 13752). See SDI_CARD.md. */
    /* Graphical front panel (FRONT_PANEL.md): cpmemu connects to
     * frontpanel-display at frontpanel_host:frontpanel_port and streams
     * light frames. Off by default. Model: 0 imsai, 1 altair, 2 cromemco. */
    int       frontpanel_enabled;
    int       frontpanel_model;
    char     *frontpanel_host;     /* NULL ⇒ 127.0.0.1 */
    uint16_t  frontpanel_port;     /* 0    ⇒ 13785     */
    int       frontpanel_fps;      /* 10..60, default 30 */
    /* Disk activity display (DISK_DISPLAY.md): cpmemu connects to
     * disk-display at diskview_host:diskview_port. Off by default, and
     * only with a disk controller whose disk work is inside cpmemu
     * (config_diskview_blocked). */
    int       diskview_enabled;
    char     *diskview_host;       /* NULL => 127.0.0.1 */
    uint16_t  diskview_port;       /* 0    => 13795     */
    /* Real-drive disk timing (DISK_DISPLAY.md section 9), off by default.
     * The IMSAI FIF only, with FIF = internal. disk_timing.c applies it. */
    int       fif_timing;
    int       sdi_enabled;
    char     *sdi_host;            /* NULL ⇒ no external display */
    uint16_t  sdi_port_tcp;        /* 0    ⇒ default 13752       */
    /* Number of Cromemco 48KTP dual-port video-RAM boards (0/1/2). Each
     * board is a 48K page the SDI can scan without touching main memory,
     * banked into 0x4000-0xFFFF via OUT 40h (bank 5=page 0, bank 6=page
     * 1); the low 16K stays common. 0 = SDI scans main memory (default,
     * the pre-48KTP behaviour). Lets the 48K modes run under CP/M. */
    int       sdi_48ktp;
    /* IMSAI VIO video board (VIO_CARD.md): a 4K memory block, screen RAM
     * at vio_base, firmware ROM at vio_base + 800h. Off by default.
     * vio_rom_path NULL = <exe_dir>/rom/viofm1.hex; "none" = empty socket. */
    int       vio_enabled;
    uint16_t  vio_base;            /* 4K boundary, default F000 */
    char     *vio_rom_path;
    char     *vio_host;            /* NULL => no vio-display */
    uint16_t  vio_port_tcp;        /* 0    => default 13758  */
    /* Processor Technology VDM-1 video board (VDM1_CARD.md): 1K screen
     * RAM at vdm_base, one port (four, partly decoded) at vdm_port. The
     * four switch keys use the MODE-message codes (proctec_vdm.h). */
    int       vdm_enabled;
    uint16_t  vdm_base;            /* 1K boundary, default CC00 */
    uint8_t   vdm_port;            /* multiple of 4, default C8 */
    int       vdm_video;           /* 0 normal, 1 reverse, 2 off */
    int       vdm_cursor;          /* 0 steady, 1 blink, 2 off */
    int       vdm_control;         /* 0 show, 1 show-crvt, 2 blank-crvt, 3 cursor-only */
    int       vdm_charset;         /* 0 6574, 1 6575, 2 6576 */
    int       vdm_kbd;             /* parallel keyboard on the card, default on */
    uint8_t   vdm_kbd_port;        /* its status port, even; data = +1 */
    int       vdm_kbd_bs_del;      /* VDM_KBD_BACKSPACE = del: 08 reads as 7F */
    char     *vdm_host;            /* NULL => no vdm-display */
    uint16_t  vdm_port_tcp;        /* 0    => default 13759  */
    /* Processor Technology CUTS cassette interface (VDM1_CARD.md
     * section 5): status / control at cuts_port, data at +1. Tapes are
     * Solace .SVT files; a bare name is looked for in cuts_tapes_dir. */
    int       cuts_enabled;
    uint8_t   cuts_port;           /* even, factory FA */
    int       cuts_fast;           /* CUTS_SPEED = fast */
    char     *cuts_tape[2];        /* CUTS_TAPE1/2 at start (NULL = none) */
    char     *cuts_tapes_dir;      /* NULL => <exe_dir>/tapes */
    /* Absolute host path to the .unpacked disk-image tree the running
     * fdcServer is using. Set from DISKS_ROOT in the CNF; defaults to
     * <exe_dir>/disks when the key is absent (matches the standard
     * build/disks layout). Surfaced via the disk.disks_root control
     * verb so the bridge can write source files directly without
     * hard-coding a path. Always non-NULL after config_load. */
    char     *disks_root;
    /* PTR-300 line printer card. PTR300_BACKEND uses the same spec
     * syntax as SIO_BACKEND — file:PATH for capture, tcp:HOST:PORT
     * for a JetDirect-style network printer, etc. NULL = key absent,
     * card not installed (port stays unmapped, BIOS sees "no printer"
     * via the bus pull-up 0xFF). PTR300_PORT defaults to 0xF6 (matches
     * the IMSAI cpm2260k BIOS); override only if your BIOS uses a
     * different port. */
    char     *ptr300_backend_spec;
    uint8_t   ptr300_port;          /* 0 ⇒ use default 0xF6 */
    /* PTR300 = on/off fits the card (a printer that isn't attached
     * reads FF). -1 = no PTR300 key: then, as before, a PTR300_BACKEND
     * that isn't off fits it. */
    int       ptr300_enabled;
    /* Auto-FF idle timeout in milliseconds. 0 (default, key absent) =
     * disabled, bytes pass through verbatim. Non-zero arms an idle
     * timer per LST byte; when the timer expires without further
     * traffic, the card emits a single 0x0C to flush the network
     * printer's page buffer. */
    int       ptr300_idle_ms;
    /* Sound card I/O port. Set from SOUND_PORT in the CNF;
     * defaults to 0xB0 if the key is absent. The card is always
     * registered; this only chooses where it sits on the bus. */
    uint8_t   sound_port;
    /* Sound-player TCP target. SOUND_HOST defaults to "127.0.0.1",
     * SOUND_PORT_TCP defaults to 13751. cpmemu connects out (client);
     * sound-player listens. Failure to reach the player at startup is
     * non-fatal — the card silently drops audio frames, and reconnect
     * is attempted on the next bus write. (13751 chosen to avoid the
     * DAZZLER display's 13750.) */
    char     *sound_host;       /* NULL ⇒ use default 127.0.0.1 */
    uint16_t  sound_port_tcp;   /* 0    ⇒ use default 13751     */
    /* On-board MIDI UART sub-device of the sound card (a single 6850
     * ACIA). Opt-in and off by default - period sound boards often left
     * the MIDI section unstuffed to save cost. Installed only when SOUND
     * is on AND SOUND_MIDI is on. Defaults: port 0xB2 (B2=control/status,
     * B3=data), backend "midi:" (the Windows default synth), 31250 baud. */
    int       sound_midi_enabled;      /* SOUND_MIDI, default off (0) */
    uint8_t   sound_midi_port;         /* SOUND_MIDI_PORT, default 0xB2 */
    char     *sound_midi_backend_spec; /* SOUND_MIDI_BACKEND, NULL ⇒ "midi:" */
    int       sound_midi_baud;         /* SOUND_MIDI_BAUD, default 31250; 0=off */
    /* DCDD card (Altair 88-DCDD / FDC+ floppy controller).
     * Per-drive image paths, drive letters A-D. NULL ⇒ no disk on
     * that slot. The card auto-registers regardless (ports 08/09/0A
     * always claimed) so unused slots return "no disk" rather than
     * "no card". dcdd_readonly is a bitmap: bit 0 = drive A r/o,
     * bit 1 = B, etc.
     *
     * dcdd_path_prefix is the [DCDD] PATH= value (a directory).
     * When a DRIVE_X value is a bare filename (no slash, backslash,
     * or drive letter), it gets prefixed with PATH before being
     * stored in dcdd_drive_path[]. PATH must be set before DRIVE_X
     * entries in the same CNF for bare names to resolve. */
    char     *dcdd_drive_path[4];
    char     *dcdd_path_prefix;
    uint8_t   dcdd_readonly_mask;
    /* Resolved host path of the CNF file (last) seen with any
     * [DCDD] section content. MON> DCDD MOUNT/UNMOUNT rewrites
     * this file on every change, so the user's mount state
     * survives cpmemu restarts. NULL if no [DCDD] keys were
     * ever parsed - in that case MON> commands work in memory
     * only and warn that changes won't persist. */
    char     *dcdd_state_file;
    /* Resolved host path of the CFDC-pure CNF file (only CFDC_DISKS_DIR /
     * CFDC_DRIVE_* keys, no other config) - the persist target for
     * MON> CFDC MOUNT/UNMOUNT. NULL if CFDC keys were only ever seen
     * mixed into a larger profile (then CFDC mounts are in-memory only,
     * with a warning). Mirrors dcdd_state_file. */
    char     *cfdc_state_file;
    /* Per-card enable flags. 1 = card is installed (default for
     * backward compatibility), 0 = card is not registered and
     * its ports stay unmapped (bus pull-up 0xFF). CNF keys:
     * FIF, MMU, RTC, DCDD, DAZZLER, SOUND, CPA, APU - each accepts
     * on/off/yes/no/true/false/1/0. SIO and PTR-300 stay gated
     * on their existing spec keys; nothing changed there. */
    int       fif_enabled;
    /* Set once any FIF= key is parsed. A loaded config MUST select a backend
     * (internal/fdcserver/off) - main.c errors and exits if this stays 0
     * (unless --no-config, which runs RAM-only with FIF off). */
    int       fif_specified;
    /* FIF disk-controller backend (CNF key FIF=). The standard cpmemu.exe
     * links the in-process disk core AND the TCP transport; this selects
     * which one serves the drives at runtime. Default = internal so the
     * system boots with no server process. */
    int       fif_backend;          /* FIF_BACKEND_INTERNAL / _FDCSERVER */
    /* internal backend: the diskmap.json served in-process by the C disk
     * core (no fdcServer, no socket). Resolved against the CNF dir. CNF key
     * FIF_DISKMAP (alias FIF_LOCAL). */
    char     *fif_local_diskmap;
    /* fdcserver backend: TCP host/port of David McNaughton's fdcServer.
     * NULL host / 0 port = built-in defaults (127.0.0.1 : 13740). A CLI
     * --host/--port takes precedence over these. */
    char     *fif_host;
    int       fif_port;
    int       mmu_enabled;
    int       rtc_enabled;
    int       dcdd_enabled;
    int       dazzler_enabled;
    int       sound_enabled;
    int       cpa_enabled;
    int       apu_enabled;
    /* Companion programs (COMPANIONS.md): <CARD>_AUTOSTART asks cpmemu to
     * start the card's companion itself. SOUND_CART is the cartridge the
     * sound player loads, resolved against the CNF's folder; NULL = unset. */
    int       dazzler_autostart;
    int       sdi_autostart;
    int       vio_autostart;
    int       vdm_autostart;
    int       d7a_autostart;
    int       sound_autostart;
    int       frontpanel_autostart;
    int       diskview_autostart;
    char     *sound_cart;
    /* Welcome text: the profile's "#:" lines (INCLUDEd files too), joined
     * with CRLF, each line ending in CRLF. NULL when there are none.
     * Shown before the first MON> prompt (or before an AUTOSTART run)
     * and by MON> WELCOME. */
    char     *welcome;
} cpmemu_config_t;

extern cpmemu_config_t g_config;

/* Return values:
 *    0 — config file loaded and parsed.
 *    1 — config file not present at path (defaults remain in effect).
 *   -1 — config file present but a line failed to parse (message on stderr).
 * On success or not-found, g_config is left populated as zero/NULL except
 * for any fields the file actually set. */
int config_load(const char *path);

/* Fill absolute path to CPMEMU.CNF next to the running exe. Returns 0 on
 * success, non-zero if the exe path could not be determined or the buffer
 * is too small. */
int config_path_next_to_exe(char *buf, unsigned bufsz);

/* Fill absolute path to <exe_dir>/profiles/<name>.cnf for the given
 * profile name. Returns 0 on success, non-zero if the exe path could
 * not be determined or the buffer is too small. The file does not need
 * to exist; config_load() reports missing-file separately. */
int config_path_for_profile(const char *name, char *buf, unsigned bufsz);

void config_free(void);

/* Observers for cpmemu --dry-run. on_key sees every key as parsed (after
 * its [SECTION] prefix is applied; `section` is that prefix, "" outside
 * one). on_diag sees every parser message: is_error, the file (NULL if
 * not tied to one), the line (0 if none) and the text. NULL = off. */
typedef void (*config_key_fn)(const char *key, const char *val,
                              const char *file, int line, const char *section);
typedef void (*config_diag_fn)(int is_error, const char *file, int line,
                               const char *msg);
void config_set_observers(config_key_fn on_key, config_diag_fn on_diag);

/* The base a profile set for card instance `name` ("SIO2B", "D7A",
 * "DAZZLER", ...) via <name>_BASE or a legacy alias; -1 if it didn't set
 * one (the descriptor default then applies - see card_desc.h). */
int config_instance_base(const char *name);

/* Why the disk activity display can't be used with the loaded config
 * (FIF = fdcserver, or no disk controller), or NULL when it can. */
const char *config_diskview_blocked(void);

/* Why FIF_TIMING can't act (FIF = fdcserver, or no FIF), or NULL. */
const char *config_fif_timing_blocked(void);

#endif
