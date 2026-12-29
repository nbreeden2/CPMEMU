/* card_desc.c - descriptors for every card cpmemu can install.
 *
 * See card_desc.h and PROFILE_EDITOR.md §5/§6. The hardware facts here
 * (decode width, strap granularity) are the seed table from §6: anything
 * Neil hasn't confirmed is noted in `verified` / `notes`. Correct the data
 * here; nothing else needs to change.
 *
 * Fixed-address cards use base 00 with absolute offsets. Cards whose base
 * is strappable use the real base, so offsets are relative to it. */

#include "card_desc.h"
#include "s100.h"
#include "config.h"

#include <stdio.h>
#include <string.h>
#include "plat.h"

#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define CARD_ARRAYS(i, p, k) i, N(i), p, N(p), k, N(k)

/* Shorthand for key rows. */
#define KBOOL(k, def, fl, help)        { k, KT_BOOL,  def, NULL, 0, 0, fl, NULL, help }
#define KINT(k, def, lo, hi, help)     { k, KT_INT,   def, NULL, lo, hi, 0, NULL, help }
#define KHEX8(k, def, lo, hi, help)    { k, KT_HEX8,  def, NULL, lo, hi, 0, NULL, help }
#define KSTR(k, t, def, fl, help)      { k, t,        def, NULL, 0, 0, fl, NULL, help }
#define KALIAS(k, t, of, fl)           { k, t,        NULL, NULL, 0, 0, (fl) | KF_ALIAS, of, "Legacy spelling of " of "." }

#define BAUD_HELP "TX throttle in baud (0 = unthrottled)."
#define TUART_BAUD_HELP "Baud rate, for information only: TU-ART output is not throttled."

/* What is plugged into a serial channel, and whether cpmemu starts its
 * companion program (COMPANIONS.md section 4). */
#define DEVICE_CHOICES "none|tek|terminal|plotter|printer|midi|serial"
#define KDEVICE(k) { k, KT_ENUM, "none", DEVICE_CHOICES, 0, 0, 0, NULL, \
    "What is plugged into the channel. Only describes the wiring; tek has a " \
    "companion program (tek-display, needs a tcp-listen:PORT backend)." }
#define KCHANAUTO(k) KBOOL(k, "off", 0, \
    "Start the channel's companion program with cpmemu (tek: tek-display).")
#define AUTOSTART_HELP(prog) "Start " prog " with cpmemu (only when its host is this machine)."

/* ---- SYSTEM (global keys, no ports) ---------------------------------- */
static const card_inst_t sys_inst[] = { { "SYSTEM", 0x00, NULL } };
static const key_desc_t sys_keys[] = {
    KSTR("ROM", KT_PATH, NULL, KF_REL_CNF,
         "Boot ROM image (Intel HEX); the rest of memory is RAM. A missing file stops cpmemu (exit 2). --rom overrides it."),
    { "AUTOSTART", KT_HEX16, NULL, NULL, 0, 0xFFFF, 0, NULL,
         "The power-on jump: every reset (start-up, the panel's POWER and RESET, MON> RESET) "
         "starts the CPU here. Unset = PC 0000, and start-up stops at MON>." },
    { "RAM_POWERON", KT_ENUM, "zero", "zero|random", 0, 0, 0, NULL,
      "What RAM holds when cpmemu starts. A front panel's POWER switch always gives random, "
      "as real RAM wakes up." },
    KINT("RAM_SEED", NULL, 0, 2147483647,
         "Make random power-on RAM repeatable (tests). Unset = a new pattern each time."),
    KINT("VERBOSE", "1", 0, 2, "Startup message level: 0 quiet, 1 default, 2 extra."),
    KINT("CONTROL_PORT", "13760", 0, 65535,
         "JSON-RPC control port on 127.0.0.1 (0 = off)."),
    { "CPU", KT_ENUM, "Z80", "Z80|8080|8080-NOP|8080-TRAP", 0, 0, 0, NULL,
         "CPU personality. 8080-TRAP stops at Z80-only opcodes; 8080-NOP runs them as NOPs." },
    KINT("CPU_SPEED", "0", 0, 1000, "Emulated clock in MHz; 0 = unlimited."),
    KINT("CATCHUP_MS", "100", 0, 60000,
         "Throttle catch-up cap after a host stall, ms (0 = always catch up)."),
    KSTR("DISKS_ROOT", KT_PATH, NULL, KF_REL_CNF,
         "Root of the .unpacked disk tree shown to the control port (default <exe>\\disks)."),
    KSTR("CON_AUX", KT_BACKEND, NULL, KF_GLOBAL,
         "VT100/VT132 AUX-port relay: console ESC[?38h..ESC<ETX> runs go to this backend."),
};

/* ---- Legacy console placeholder ------------------------------------- */
static const card_inst_t sio_inst[] = { { "SIO", 0x00, NULL } };
static const port_role_t sio_ports[] = {
    { 0x02, 4, PR_RW, 0, 0, "console (data/status pairs)" },
    { 0x22, 4, PR_RW, 0, 0, "console (data/status pairs)" },
};
static const key_desc_t sio_keys[] = {
    KSTR("SIO_BACKEND", KT_BACKEND, "cmd", KF_ENABLE,
         "Legacy one-channel console; ignored when any SIO2/SIO88/TUART card installs."),
};

/* ---- IMSAI SIO-2 ----------------------------------------------------- */
static const card_inst_t sio2_inst[] = {
    { "SIO2",  0x00, NULL },
    { "SIO2B", 0x20, NULL },
    { "SIO2C", -1,   NULL },          /* no default: SIO2C_BASE required */
    { "SIO2D", -1,   NULL },
};
static const port_role_t sio2_ports[] = {
    { 0x02, 0, PR_RW, 0, 0, "chA 8251 data" },
    { 0x03, 0, PR_RW, 0, 0, "chA 8251 status/command" },
    { 0x04, 0, PR_RW, 0, 0, "chB 8251 data" },
    { 0x05, 0, PR_RW, 0, 0, "chB 8251 status/command" },
    { 0x08, 0, PR_RW, 0, 0, "card control" },
};
static const key_desc_t sio2_keys[] = {
    KBOOL("@", "off", KF_ENABLE,
          "Install this SIO-2. A channel with no backend is idle."),
    KHEX8("@_BASE", NULL, 0x00, 0xF0,
          "Jumpered 16-port block (00, 10, ... F0). Default: SIO2 00, SIO2B 20; "
          "SIO2C/SIO2D must set it."),
    KSTR("@_CHA", KT_BACKEND, NULL, 0, "Channel A backend."),
    KSTR("@_CHB", KT_BACKEND, NULL, 0, "Channel B backend."),
    KINT("@_CHA_BAUD", "0", 0, 1000000, BAUD_HELP),
    KINT("@_CHB_BAUD", "0", 0, 1000000, BAUD_HELP),
    KDEVICE("@_CHA_DEVICE"),
    KDEVICE("@_CHB_DEVICE"),
    KCHANAUTO("@_CHA_AUTOSTART"),
    KCHANAUTO("@_CHB_AUTOSTART"),
};

/* ---- MITS 88-2SIO ---------------------------------------------------- */
static const card_inst_t sio88_inst[] = {
    { "SIO88",  0x10, NULL },
    { "SIO88B", 0x14, NULL },
    { "SIO88C", -1,   NULL },         /* no default: SIO88C_BASE required */
    { "SIO88D", -1,   NULL },
};
static const port_role_t sio88_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "chA 6850 status/control" },
    { 0x01, 0, PR_RW, 0, 0, "chA 6850 data" },
    { 0x02, 0, PR_RW, 0, 0, "chB 6850 status/control" },
    { 0x03, 0, PR_RW, 0, 0, "chB 6850 data" },
};
static const key_desc_t sio88_keys[] = {
    KBOOL("@", "off", KF_ENABLE,
          "Install this 88-2SIO. A channel with no backend is idle."),
    KHEX8("@_BASE", NULL, 0x00, 0xFC,
          "Jumpered 4-port base (00, 04, ... FC). Default: SIO88 10, SIO88B 14; "
          "SIO88C/SIO88D must set it."),
    KSTR("@_CHA", KT_BACKEND, NULL, 0, "Channel A backend."),
    KSTR("@_CHB", KT_BACKEND, NULL, 0, "Channel B backend."),
    KINT("@_CHA_BAUD", "0", 0, 1000000, BAUD_HELP),
    KINT("@_CHB_BAUD", "0", 0, 1000000, BAUD_HELP),
    KDEVICE("@_CHA_DEVICE"),
    KDEVICE("@_CHB_DEVICE"),
    KCHANAUTO("@_CHA_AUTOSTART"),
    KCHANAUTO("@_CHB_AUTOSTART"),
};

/* ---- Cromemco TU-ART ------------------------------------------------- */
static const card_inst_t tuart_inst[] = {
    { "TUART0A", 0x00, "Cromemco TU-ART 0A" },
    { "TUART1A", 0x20, "Cromemco TU-ART 1A" },
    { "TUART1B", 0x50, "Cromemco TU-ART 1B" },
};
static const port_role_t tuart_ports[] = {
    { 0x00, 0, PR_RW, 0, 0,    "status / baud rate" },
    { 0x01, 0, PR_RW, 0, 0,    "data" },
    { 0x02, 0, PR_RW, 0, 0,    "interrupt address / command" },
    { 0x03, 0, PR_RW, 0, 0,    "interrupt mask" },
    { 0x04, 0, PR_RW, 0, 0x06, "parallel port (not on 0A: 16FDC uses 04)" },
    { 0x05, 5, PR_RW, 0, 0x01, "timers 1-5" },
};
static const key_desc_t tuart_keys[] = {
    KBOOL("@", "off", KF_ENABLE,
          "Fit this TU-ART. (The older form, a backend here such as TUART0A = cmd, "
          "also fits it and sets its channel backend.)"),
    KSTR("@_CHA", KT_BACKEND, NULL, 0,
         "Channel backend. Not set = nothing attached (the channel is idle)."),
    KINT("@_BAUD", "0", 0, 1000000, TUART_BAUD_HELP),
    KDEVICE("@_CHA_DEVICE"),
    KCHANAUTO("@_CHA_AUTOSTART"),
};

/* ---- IMSAI FIF ------------------------------------------------------- */
static const card_inst_t fif_inst[] = { { "FIF", 0x00, NULL } };
static const port_role_t fif_ports[] = {
    { 0xFD, 0, PR_RW, 0, 0, "command / status" },
};
static const key_desc_t fif_keys[] = {
    { "FIF", KT_ENUM, NULL, "internal|fdcserver|off", 0, 0,
      KF_ENABLE, NULL,
      "Disk backend: internal (built-in disk core), fdcserver (fdcServer over TCP) or off. "
      "No FIF line = no FIF controller, like any card." },
    KSTR("FIF_DISKMAP", KT_PATH, NULL, KF_REL_CNF,
         "internal backend: the diskmap.json to serve (default: diskmap.json in the folder cpmemu runs from). A missing file stops cpmemu (exit 2)."),
    KALIAS("FIF_LOCAL", KT_PATH, "FIF_DISKMAP", KF_REL_CNF),
    KSTR("FIF_HOST", KT_HOST, "127.0.0.1", 0, "fdcserver backend: fdcServer host (--host overrides)."),
    KINT("FIF_PORT", "13740", 1, 65535, "fdcserver backend: fdcServer TCP port (--port overrides)."),
    KBOOL("FIF_TIMING", "off", 0, "Real drive timing: seeks, head load and rotation take as long as on real drives (8\" floppy, hard disk) (FIF = internal only; fdcServer has its own switch). MON> TIMING switches it live."),
};

/* ---- IMSAI CP-A front panel ----------------------------------------- */
static const card_inst_t cpa_inst[] = { { "CPA", 0x00, NULL } };
static const port_role_t cpa_ports[] = {
    { 0xFF, 0, PR_RW, 0, 0, "data switches (in) / programmed LEDs (out)" },
};
static const key_desc_t cpa_keys[] = {
    KBOOL("CPA", "off", KF_ENABLE, "Install the front panel."),
    KHEX8("SWITCHES", NULL, 0, 0xFF,
          "Preset the data switches at startup. RDOS reads them as boot options (10 = fixed baud, used by the cdos profile); MON> KEY sets them live."),
};

/* ---- Graphical front panel (FRONT_PANEL.md) -------------------------- */
static const card_inst_t frontpanel_inst[] = { { "FRONTPANEL", 0x00, NULL } };
static const key_desc_t frontpanel_keys[] = {
    KBOOL("FRONTPANEL", "off", KF_ENABLE,
          "Connect to frontpanel-display and drive its lights and switches."),
    { "FRONTPANEL_MODEL", KT_ENUM, "imsai", "imsai|altair|cromemco", 0, 0, 0, NULL,
      "Which panel the display draws: IMSAI 8080, Altair 8800 or Cromemco Z-1." },
    KSTR("FRONTPANEL_DISPLAY", KT_HOSTPORT, "127.0.0.1:13785", 0,
         "frontpanel-display address."),
    KINT("FRONTPANEL_FPS", "30", 10, 60, "Light frames per second sent to the display."),
    KBOOL("FRONTPANEL_AUTOSTART", "off", 0, AUTOSTART_HELP("frontpanel-display")),
};

/* ---- Disk activity display (DISK_DISPLAY.md) ------------------------- */
static const card_inst_t diskview_inst[] = { { "DISKVIEW", 0x00, NULL } };
static const key_desc_t diskview_keys[] = {
    KBOOL("DISKVIEW", "off", KF_ENABLE,
          "Connect to disk-display and show what the disks are doing. Needs FIF = internal, DCDD, CFDC or TARBELL."),
    KSTR("DISKVIEW_DISPLAY", KT_HOSTPORT, "127.0.0.1:13795", 0,
         "disk-display address."),
    KBOOL("DISKVIEW_AUTOSTART", "off", 0, AUTOSTART_HELP("disk-display")),
};

/* ---- MITS 88-DCDD ---------------------------------------------------- */
static const card_inst_t dcdd_inst[] = { { "DCDD", 0x08, NULL } };
static const port_role_t dcdd_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "drive select / status" },
    { 0x01, 0, PR_RW, 0, 0, "drive control / sector position" },
    { 0x02, 0, PR_RW, 0, 0, "data" },
};
static const key_desc_t dcdd_keys[] = {
    KBOOL("DCDD", "off", KF_ENABLE, "Install the 88-DCDD floppy controller."),
    KSTR("DCDD_PATH", KT_PATH, NULL, KF_REL_CNF,
         "Folder prefix for bare DCDD_DRIVE_* filenames."),
    KSTR("DCDD_DRIVE_A", KT_PATH, NULL, KF_REL_CNF, "Drive A .dsk image."),
    KSTR("DCDD_DRIVE_B", KT_PATH, NULL, KF_REL_CNF, "Drive B .dsk image."),
    KSTR("DCDD_DRIVE_C", KT_PATH, NULL, KF_REL_CNF, "Drive C .dsk image."),
    KSTR("DCDD_DRIVE_D", KT_PATH, NULL, KF_REL_CNF, "Drive D .dsk image."),
    KSTR("DCDD_READONLY", KT_DRIVES, NULL, 0, "Read-only drive letters, e.g. A,C."),
};

/* ---- Cromemco 16FDC -------------------------------------------------- */
static const card_inst_t cfdc_inst[] = { { "CFDC", 0x00, NULL } };
static const port_role_t cfdc_ports[] = {
    { 0x04, 0, PR_RW, 0, 0, "aux status / disk control" },
    { 0x30, 0, PR_RW, 0, 0, "FDC status / command" },
    { 0x31, 0, PR_RW, 0, 0, "track" },
    { 0x32, 0, PR_RW, 0, 0, "sector" },
    { 0x33, 0, PR_RW, 0, 0, "data" },
    { 0x34, 0, PR_RW, 0, 0, "flags / control" },
};
static const key_desc_t cfdc_keys[] = {
    KBOOL("CFDC", "off", KF_ENABLE, "Install the 16FDC floppy controller."),
    KSTR("CFDC_DISKS_DIR", KT_PATH, NULL, KF_REL_CNF, "Folder of the .dsk images."),
    KSTR("CFDC_DRIVE_A", KT_STRING, NULL, 0, "Drive A image in CFDC_DISKS_DIR (format from its size). MON> CFDC mounts are saved to a file that holds only CFDC keys, e.g. CFDC.disks.cnf."),
    KSTR("CFDC_DRIVE_B", KT_STRING, NULL, 0, "Drive B image (in CFDC_DISKS_DIR)."),
    KSTR("CFDC_DRIVE_C", KT_STRING, NULL, 0, "Drive C image (in CFDC_DISKS_DIR)."),
    KSTR("CFDC_DRIVE_D", KT_STRING, NULL, 0, "Drive D image (in CFDC_DISKS_DIR)."),
};

/* ---- Tarbell 1011D floppy controller (VDM1_CARD.md phase 4) ---------- */
static const card_inst_t tarbell_inst[] = { { "TARBELL", 0xF8, NULL } };
static const port_role_t tarbell_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "FD1771 status / command" },
    { 0x01, 0, PR_RW, 0, 0, "track" },
    { 0x02, 0, PR_RW, 0, 0, "sector" },
    { 0x03, 0, PR_RW, 0, 0, "data" },
    { 0x04, 0, PR_RW, 0, 0, "wait (in: bit 7 = data request) / drive select (out)" },
};
static const key_desc_t tarbell_keys[] = {
    KBOOL("TARBELL", "off", KF_ENABLE, "Install the Tarbell 1011D floppy controller."),
    KHEX8("TARBELL_BASE", "F8", 0x00, 0xF8,
          "The ports, a multiple of 8 (base to base+4). Stock software expects F8."),
    KBOOL("TARBELL_ROM", "on", 0,
          "The boot ROM: shows at 0000-001F after power-on and reset, until a read above 001F. With it, RESET starts at 0000, not AUTOSTART."),
    KSTR("TARBELL_DISKS_DIR", KT_PATH, NULL, KF_REL_CNF, "Folder of the .dsk images (8-inch SSSD, 256256 bytes)."),
    KSTR("TARBELL_DRIVE_A", KT_STRING, NULL, 0, "Drive A image in TARBELL_DISKS_DIR. MON> TARBELL mounts are saved to a file that holds only TARBELL disk keys, e.g. TARBELL.disks.cnf."),
    KSTR("TARBELL_DRIVE_B", KT_STRING, NULL, 0, "Drive B image (in TARBELL_DISKS_DIR)."),
    KSTR("TARBELL_DRIVE_C", KT_STRING, NULL, 0, "Drive C image (in TARBELL_DISKS_DIR)."),
    KSTR("TARBELL_DRIVE_D", KT_STRING, NULL, 0, "Drive D image (in TARBELL_DISKS_DIR)."),
};

/* ---- Cromemco WDI-II ------------------------------------------------- */
static const card_inst_t wdi_inst[] = { { "WDI", 0xE0, NULL } };
static const port_role_t wdi_ports[] = {
    { 0x00, 16, PR_RW, 0, 0, "controller registers" },
};
static const key_desc_t wdi_keys[] = {
    KBOOL("WDI", "off", KF_ENABLE, "Install the WDI-II hard-disk controller. Coexists with the floppy controller (cromix boots from hd0.hdd)."),
    KSTR("WDI_DISKS_DIR", KT_PATH, NULL, KF_REL_CNF,
         "Folder of hd0..hd2.hdd (default: CFDC_DISKS_DIR)."),
};

/* ---- Cromemco Dazzler ------------------------------------------------ */
static const card_inst_t dazzler_inst[] = { { "DAZZLER", 0x0E, NULL } };
static const port_role_t dazzler_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "picture address / enable (out), frame status (in)" },
    { 0x01, 0, PR_W,  0, 0, "picture format / colour" },
};
static const key_desc_t dazzler_keys[] = {
    KBOOL("DAZZLER", "off", KF_ENABLE, "Install the Dazzler."),
    KHEX8("DAZZLER_BASE", "0E", 0x00, 0xFE,
          "Strapped port pair. Stock Dazzler software expects 0E; moving it "
          "needs patched software."),
    { "DAZZLER_DISPLAY", KT_HOSTPORT, NULL, NULL, 0, 0, 0, NULL,
      "dazzler-display address, e.g. 127.0.0.1:13750.",
      "127.0.0.1:13750" },
    KBOOL("DAZZLER_AUTOSTART", "off", 0,
          "Start dazzler-display with cpmemu (needs DAZZLER_DISPLAY on this machine)."),
};

/* ---- Cromemco SDI (+ 48KTP) ----------------------------------------- */
static const card_inst_t sdi_inst[] = { { "SDI", 0x00, NULL } };
static const port_role_t sdi_ports[] = {
    { 0x80, 0, PR_W,  0, 0, "colour map: slot + red" },
    { 0x81, 0, PR_W,  0, 0, "colour map: blue + green" },
    { 0x82, 0, PR_RW, 0, 0, "control (out) / scan status (in)" },
    { 0x83, 0, PR_W,  0, 0, "control 2 (two-port / window)" },
    { 0x40, 0, PR_W,  PR_OPTIONAL | PR_SHARED, 0,
      "48KTP bank select (only with SDI_48KTP > 0)" },
};
static const key_desc_t sdi_keys[] = {
    KBOOL("SDI", "off", KF_ENABLE, "Install the SDI."),
    { "SDI_HOST", KT_HOST, NULL, NULL, 0, 0, 0, NULL,
      "sdi-display host (unset = no display).", "127.0.0.1" },
    KINT("SDI_PORT_TCP", "13752", 1, 65535, "sdi-display TCP port."),
    KINT("SDI_48KTP", "0", 0, 2,
         "48KTP dual-port RAM boards (banks 5/6 on port 40h, 4000-FFFF)."),
    KBOOL("SDI_AUTOSTART", "off", 0,
          "Start sdi-display with cpmemu (needs SDI_HOST on this machine)."),
};

/* ---- Cromemco bank select ------------------------------------------- */
static const card_inst_t cbank_inst[] = { { "CROMEMCO_BANK", 0x00, NULL } };
static const port_role_t cbank_ports[] = {
    { 0x40, 0, PR_RW, PR_SHARED, 0, "one-hot bank select" },
};
static const key_desc_t cbank_keys[] = {
    KBOOL("CROMEMCO_BANK", "off", KF_ENABLE,
          "Cromemco one-hot banking on 40h + C000-DFFF boot-ROM overlay (replaces MMU)."),
};

/* ---- Cromemco D+7A --------------------------------------------------- */
static const card_inst_t d7a_inst[] = { { "D7A", 0x18, NULL } };
static const port_role_t d7a_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "digital in / out" },
    { 0x01, 7, PR_RW, 0, 0, "analog channels 1-7" },
};
static const key_desc_t d7a_keys[] = {
    KBOOL("D7A", "off", KF_ENABLE, "Install the D+7A analog I/O card."),
    KHEX8("D7A_BASE", "18", 0x00, 0xF8,
          "Jumpered 8-port block (00, 08, ... F8)."),
    KALIAS("D7A_PORT_BASE", KT_HEX8, "D7A_BASE", 0),
    KSTR("D7A_HOST", KT_HOST, "127.0.0.1", 0, "d7a-player host."),
    KINT("D7A_PORT_TCP", "13753", 1, 65535, "d7a-player TCP port."),
    KHEX8("D7A_DIG_IN_DEFAULT", "00", 0x00, 0xFF,
          "Digital-in value while the player is offline."),
    KBOOL("D7A_AUTOSTART", "off", 0, AUTOSTART_HELP("d7a-player")),
};

/* ---- Am9511 APU (no physical board modelled) ------------------------- */
static const card_inst_t apu_inst[] = { { "APU", 0x00, NULL } };
static const port_role_t apu_ports[] = {
    { 0xA2, 0, PR_RW, 0, 0, "data stack" },
    { 0xA3, 0, PR_RW, 0, 0, "status (in) / command (out)" },
};
static const key_desc_t apu_keys[] = {
    KBOOL("APU", "off", KF_ENABLE, "Install the Am9511 floating-point coprocessor."),
};

/* ---- Sound card (project original) ----------------------------------- */
static const card_inst_t sound_inst[] = { { "SOUND", 0xB0, NULL } };
static const port_role_t sound_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "register stream to sound-player" },
};
static const key_desc_t sound_keys[] = {
    KBOOL("SOUND", "off", KF_ENABLE, "Install the sound card."),
    KHEX8("SOUND_BASE", "B0", 0x00, 0xFF, "Bus port the card answers on."),
    KALIAS("SOUND_PORT", KT_HEX8, "SOUND_BASE", 0),
    KSTR("SOUND_HOST", KT_HOST, "127.0.0.1", 0, "sound-player host."),
    KINT("SOUND_PORT_TCP", "13751", 1, 65535, "sound-player TCP port."),
    KSTR("SOUND_CART", KT_PATH, NULL, KF_REL_CNF,
         "Cartridge folder sound-player loads, e.g. ..\\carts\\tetris. Needed to start the player."),
    KBOOL("SOUND_AUTOSTART", "off", 0, AUTOSTART_HELP("sound-player")),
};

/* ---- Sound card's optional 6850 MIDI UART ---------------------------- */
static const card_inst_t smidi_inst[] = { { "SOUND_MIDI", 0xB2, NULL } };
static const port_role_t smidi_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "6850 status / control" },
    { 0x01, 0, PR_RW, 0, 0, "6850 data" },
};
static const key_desc_t smidi_keys[] = {
    KBOOL("SOUND_MIDI", "off", KF_ENABLE,
          "Fit the sound card's MIDI UART (needs SOUND = on)."),
    KHEX8("SOUND_MIDI_BASE", "B2", 0x00, 0xFE,
          "UART base (base = control, +1 = data)."),
    KALIAS("SOUND_MIDI_PORT", KT_HEX8, "SOUND_MIDI_BASE", 0),
    KSTR("SOUND_MIDI_BACKEND", KT_BACKEND, "midi:", 0, "Where the MIDI bytes go."),
    KINT("SOUND_MIDI_BAUD", "31250", 0, 1000000, "TX throttle (0 = unthrottled)."),
};

/* ---- IMSAI PTR-300 printer ------------------------------------------- */
static const card_inst_t ptr_inst[] = { { "PTR300", 0xF6, NULL } };
static const port_role_t ptr_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "data (out) / status (in)" },
};
static const key_desc_t ptr_keys[] = {
    KBOOL("PTR300", "off", KF_ENABLE,
          "Fit the printer interface. (Without a PTR300 line, a PTR300_BACKEND "
          "that isn't off also fits it - the older form.)"),
    KSTR("PTR300_BACKEND", KT_BACKEND, NULL, 0,
         "Where printed output goes. Not set = no printer attached (the port reads FF)."),
    KHEX8("PTR300_BASE", "F6", 0x00, 0xFF, "Bus port the card answers on."),
    KALIAS("PTR300_PORT", KT_HEX8, "PTR300_BASE", 0),
    KINT("PTR300_IDLE_MS", "0", 0, 600000, "Idle auto form-feed, ms (0 = off)."),
};

/* ---- Z80pack MMU ----------------------------------------------------- */
static const card_inst_t mmu_inst[] = { { "MMU", 0x00, NULL } };
static const port_role_t mmu_ports[] = {
    { 0x40, 0, PR_RW, 0, 0, "binary bank select" },
    { 0xF3, 0, PR_W,  0, 0, "MEMCTL (cold-boot stub)" },
};
static const key_desc_t mmu_keys[] = {
    KBOOL("MMU", "off", KF_ENABLE,
          "Z80pack binary bank-select MMU (CP/M 3). Not for Cromemco software."),
};

/* ---- IMSAI VIO video board (VIO_CARD.md) ---------------------------- */
static const card_inst_t vio_inst[] = { { "VIO", 0x00, NULL } };
/* ---- Processor Technology VDM-1 video board (VDM1_CARD.md) --------- */
static const card_inst_t vdm_inst[] = { { "VDM", 0xC8, NULL } };
static const port_role_t vdm_ports[] = {
    { 0x00, 4, PR_RW, 0, 0,
      "scroll byte (out: rows from F, line B first) / status (in: STATUS, SCAN ADVANCE)" },
};
static const key_desc_t vdm_keys[] = {
    KBOOL("VDM", "off", KF_ENABLE,
          "Install the VDM-1: 1K screen RAM at VDM_BASE, one port at VDM_PORT."),
    { "VDM_BASE", KT_HEX16, "CC00", NULL, 0, 0xFC00, 0, NULL,
      "Screen RAM address, a 1K boundary (ADDRESS SELECT). Stock software expects CC00." },
    KHEX8("VDM_PORT", "C8", 0x00, 0xFC,
          "The port, a multiple of 4 (the board answers all four). Stock software expects C8."),
    { "VDM_VIDEO", KT_ENUM, "normal", "normal|reverse|off", 0, 0, 0, NULL,
      "Switches SW1-SW2: white on black, black on white, or no picture." },
    { "VDM_CURSOR", KT_ENUM, "steady", "steady|blink|off", 0, 0, 0, NULL,
      "Switches SW3-SW4: what bit 7 of a character does (an inverse cell)." },
    { "VDM_CONTROL", KT_ENUM, "show", "show|show-crvt|blank-crvt|cursor-only", 0, 0, 0, NULL,
      "Switches SW5-SW6: control characters shown or blank, CR/VT blanking, or cursor blocks only." },
    { "VDM_CHARSET", KT_ENUM, "6574", "6574|6575|6576", 0, 0, 0, NULL,
      "The character ROM (IC4): MCM6574, MCM6575 or MCM6576." },
    { "VDM_HOST", KT_HOST, NULL, NULL, 0, 0, 0, NULL,
      "vdm-display host (unset = no display).", "127.0.0.1" },
    KINT("VDM_PORT_TCP", "13759", 1, 65535, "vdm-display TCP port."),
    KBOOL("VDM_AUTOSTART", "off", 0,
          "Start vdm-display with cpmemu (needs VDM_HOST on this machine)."),
};

/* The parallel keyboard the VDM card carries (VDM1_CARD.md section 6):
 * its own descriptor because its ports are set apart from the VDM's. */
static const card_inst_t vdmkbd_inst[] = { { "VDM_KBD", 0x04, NULL } };
static const port_role_t vdmkbd_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "keyboard status (bit 0 = 0: a key is ready)" },
    { 0x01, 0, PR_RW, 0, 0, "keyboard data (reading takes the key)" },
};
static const key_desc_t vdmkbd_keys[] = {
    KBOOL("VDM_KBD", "on", 0,
          "The VDM card's parallel keyboard (needs VDM = on)."),
    KHEX8("VDM_KBD_PORT", "04", 0x00, 0xFE,
          "Keyboard status port, even; data is the next port. Stock software expects 04."),
    { "VDM_KBD_BACKSPACE", KT_ENUM, "bs", "bs|del", 0, 0, 0, NULL,
      "What the Backspace key sends: bs (08, ^H) or del (7F, which CP/M 1.4 needs to erase)." },
};

/* ---- Processor Technology CUTS cassette interface (VDM1_CARD.md 5) --- */
static const card_inst_t cuts_inst[] = { { "CUTS", 0xFA, NULL } };
static const port_role_t cuts_ports[] = {
    { 0x00, 0, PR_RW, 0, 0, "UART status (in: TBRE, DR, OE, FE) / control (out: motors, speed)" },
    { 0x01, 0, PR_RW, 0, 0, "data (in: the byte read; out: the byte to record)" },
};
static const key_desc_t cuts_keys[] = {
    KBOOL("CUTS", "off", KF_ENABLE,
          "Install the CUTS cassette interface: two tape units, Solace .SVT tapes."),
    KHEX8("CUTS_PORT", "FA", 0x00, 0xFE,
          "Status / control port, even; data is the next port. Processor Technology software expects FA; altair-vdm uses 06 (the Tarbell is at F8-FC)."),
    { "CUTS_SPEED", KT_ENUM, "real", "real|fast", 0, 0, 0, NULL,
      "Tape speed: real 1200 or 300 bps in emulated time, or fast (the next byte as soon as the program has read the last)." },
    KSTR("CUTS_TAPE1", KT_STRING, NULL, 0,
         "Tape in unit 1 at start: an .SVT file (a bare name is looked for in CUTS_TAPES), or none."),
    KSTR("CUTS_TAPE2", KT_STRING, NULL, 0, "Tape in unit 2 at start (as CUTS_TAPE1)."),
    KSTR("CUTS_TAPES", KT_PATH, NULL, KF_REL_CNF,
         "Folder for bare tape names (default: tapes, beside cpmemu)."),
};

static const key_desc_t vio_keys[] = {
    KBOOL("VIO", "off", KF_ENABLE,
          "Install the VIO: screen RAM at VIO_BASE, firmware ROM 2K above it."),
    { "VIO_BASE", KT_HEX16, "F000", NULL, 0, 0xF000, 0, NULL,
      "The board's 4K block (switch SW1). The stock firmware only works at F000." },
    KSTR("VIO_ROM", KT_PATH, NULL, KF_REL_CNF,
         "Firmware HEX file for the 2K socket; none = empty socket. Unset = "
         "rom\\viofm1.hex beside cpmemu. A ROM = image inside the VIO's block stops "
         "cpmemu (exit 2): boot a VIO machine from mpu-a-rom.hex at D800."),
    { "VIO_HOST", KT_HOST, NULL, NULL, 0, 0, 0, NULL,
      "vio-display host (unset = no display).", "127.0.0.1" },
    KINT("VIO_PORT_TCP", "13758", 1, 65535, "vio-display TCP port."),
    KBOOL("VIO_AUTOSTART", "off", 0,
          "Start vio-display with cpmemu (needs VIO_HOST on this machine)."),
};

/* ---- Z80pack RTC ----------------------------------------------------- */
static const card_inst_t rtc_inst[] = { { "RTC", 0x00, NULL } };
static const port_role_t rtc_ports[] = {
    { 0x41, 0, PR_W, 0, 0, "command" },
    { 0x42, 0, PR_R, 0, 0, "data" },
};
static const key_desc_t rtc_keys[] = {
    KBOOL("RTC", "off", KF_ENABLE, "Z80pack real-time clock."),
};

#define NO_PORTS NULL, 0

static const card_desc_t g_cards[] = {
    { "SYSTEM", "System (CPU, ROM, boot, control port)", "emulator", NULL,
      DECODE_NONE, 0, NULL,
      sys_inst, N(sys_inst), NO_PORTS, sys_keys, N(sys_keys),
      "", "Global keys; no bus ports." },
    { "SIO", "Legacy console placeholder", "emulator", "cpmemu SIO",
      DECODE_NONE, 0, NULL, CARD_ARRAYS(sio_inst, sio_ports, sio_keys),
      "", "Only used when no SIO-2, 88-2SIO or TU-ART is installed." },
    { "SIO2", "IMSAI SIO-2 serial", "IMSAI", "IMSAI SIO-2",
      DECODE_BLOCK16, 16, NULL, CARD_ARRAYS(sio2_inst, sio2_ports, sio2_keys),
      "decode + unused ports read FF: Neil 2026-11-12",
      "Unused ports in the block read FF." },
    { "SIO88", "MITS 88-2SIO serial", "MITS", "Altair 88-2SIO",
      DECODE_BLOCK4, 4, NULL, CARD_ARRAYS(sio88_inst, sio88_ports, sio88_keys),
      "decode: Neil 2026-11-13", NULL },
    { "TUART", "Cromemco TU-ART serial", "Cromemco", "Cromemco TU-ART",
      DECODE_FULL, 0, NULL, CARD_ARRAYS(tuart_inst, tuart_ports, tuart_keys),
      "", "Each instance is one TU-ART channel; 0A carries the timers." },
    { "FIF", "IMSAI FIF floppy interface", "IMSAI", "IMSAI FIF",
      DECODE_FULL, 0, NULL, CARD_ARRAYS(fif_inst, fif_ports, fif_keys),
      "", "One disk controller at a time: FIF / DCDD / CFDC." },
    { "CPA", "IMSAI CP-A front panel", "IMSAI", "IMSAI CP-A",
      DECODE_FULL, 0, NULL, CARD_ARRAYS(cpa_inst, cpa_ports, cpa_keys),
      "", NULL },
    { "FRONTPANEL", "Graphical front panel", "emulator", NULL,
      DECODE_NONE, 0, NULL,
      frontpanel_inst, N(frontpanel_inst), NO_PORTS, frontpanel_keys, N(frontpanel_keys),
      "", "Lights and switches in frontpanel-display; start the display first." },
    { "DISKVIEW", "Disk activity display", "emulator", NULL,
      DECODE_NONE, 0, NULL,
      diskview_inst, N(diskview_inst), NO_PORTS, diskview_keys, N(diskview_keys),
      "", "Drives, head and sector activity in disk-display. Only with FIF = internal, "
          "DCDD, CFDC or TARBELL: with FIF = fdcserver use fdcServer's own window." },
    { "DCDD", "MITS 88-DCDD floppy controller", "MITS", "Altair 88-DCDD",
      DECODE_FULL, 0, NULL, CARD_ARRAYS(dcdd_inst, dcdd_ports, dcdd_keys),
      "", "Port 08 is also SIO-2 card 1's control port." },
    { "CFDC", "Cromemco 16FDC floppy controller", "Cromemco", "Cromemco 16FDC",
      DECODE_FULL, 0, NULL, CARD_ARRAYS(cfdc_inst, cfdc_ports, cfdc_keys),
      "", "Port 04 sits in SIO-2 block 00-0F." },
    { "TARBELL", "Tarbell 1011D floppy controller", "Tarbell", "Tarbell 1011D",
      DECODE_FULL, 8, NULL, CARD_ARRAYS(tarbell_inst, tarbell_ports, tarbell_keys),
      "", "Single-density 8-inch (FD1771), as in z80pack's VDM machine. One "
          "disk controller at a time (FIF, DCDD, CFDC, TARBELL)." },
    { "WDI", "Cromemco WDI-II hard-disk controller", "Cromemco", "Cromemco WDI-II",
      DECODE_BLOCK16, 0, NULL, CARD_ARRAYS(wdi_inst, wdi_ports, wdi_keys),
      "decode: Neil 2026-11-13", "Coexists with any floppy controller." },
    { "DAZZLER", "Cromemco Dazzler graphics", "Cromemco", "Cromemco DAZZLER",
      DECODE_FULL, 2, NULL, CARD_ARRAYS(dazzler_inst, dazzler_ports, dazzler_keys),
      "strappable: Neil 2026-11-12",
      "Stock software expects 0E/0F; moving it needs patched software." },
    { "SDI", "Cromemco SDI colour graphics", "Cromemco", "Cromemco SDI",
      DECODE_FULL, 0, "cromemco-bank",
      CARD_ARRAYS(sdi_inst, sdi_ports, sdi_keys),
      "", "Port 40 is used only with SDI_48KTP; the 48KTP pages sit at "
          "4000-FFFF when banked in." },
    { "VIO", "IMSAI VIO video", "IMSAI", "IMSAI VIO",
      DECODE_FULL, 0, NULL,
      vio_inst, N(vio_inst), NO_PORTS, vio_keys, N(vio_keys),
      "", "Memory only, no ports: 4K block, screen RAM then firmware ROM. "
          "Keyboard: a serial channel set to vio: (stock: SIO2 CHB, ports 04/05)." },
    { "VDM", "Processor Technology VDM-1 video", "Processor Technology", "ProcTech VDM-1",
      DECODE_BLOCK4, 4, NULL, CARD_ARRAYS(vdm_inst, vdm_ports, vdm_keys),
      "", "1K screen RAM at CC00 and one port, C8, which the board answers at "
          "C8-CB. Stock software expects CC00 and C8." },
    { "VDM_KBD", "VDM-1 parallel keyboard", "emulator", "ProcTech VDM-1 keyboard",
      DECODE_FULL, 2, NULL, CARD_ARRAYS(vdmkbd_inst, vdmkbd_ports, vdmkbd_keys),
      "", "Part of the VDM card, on with it unless VDM_KBD = off: a parallel ASCII "
          "keyboard as z80pack fits on an 88-PIO. Keys come from the vdm-display "
          "window and the cpmemu console." },
    { "CUTS", "Processor Technology CUTS cassette", "Processor Technology", "ProcTech CUTS",
      DECODE_FULL, 2, NULL, CARD_ARRAYS(cuts_inst, cuts_ports, cuts_keys),
      "", "Two ports: status / control, then data. Bytes, not sound: tapes are "
          "Solace .SVT files, recorded and played with MON> TAPE." },
    { "CROMEMCO_BANK", "Cromemco bank select", "Cromemco", "Cromemco bank",
      DECODE_FULL, 0, "cromemco-bank",
      CARD_ARRAYS(cbank_inst, cbank_ports, cbank_keys),
      "", NULL },
    { "D7A", "Cromemco D+7A analog I/O", "Cromemco", "Cromemco D+7AIO",
      DECODE_BLOCK8, 8, NULL, CARD_ARRAYS(d7a_inst, d7a_ports, d7a_keys),
      "decode: Neil 2026-11-13", NULL },
    { "APU", "Am9511 APU", "emulator", "Am9511 APU",
      DECODE_NONE, 0, NULL, CARD_ARRAYS(apu_inst, apu_ports, apu_keys),
      "no physical board: Neil 2026-11-13", NULL },
    { "SOUND", "Chiptune sound card", "emulator", "cpmemu SOUND",
      DECODE_NONE, 1, NULL, CARD_ARRAYS(sound_inst, sound_ports, sound_keys),
      "no physical board, one port: Neil 2026-11-13", NULL },
    { "SOUND_MIDI", "Sound card MIDI UART (6850)", "emulator",
      "cpmemu SOUND MIDI UART",
      DECODE_NONE, 1, NULL, CARD_ARRAYS(smidi_inst, smidi_ports, smidi_keys),
      "", "Optional section of the sound card." },
    { "PTR300", "IMSAI PTR-300 printer interface", "IMSAI", "IMSAI PTR-300",
      DECODE_FULL, 1, NULL, CARD_ARRAYS(ptr_inst, ptr_ports, ptr_keys),
      "", NULL },
    { "MMU", "Z80pack MMU", "emulator", "Z80pack MMU",
      DECODE_NONE, 0, NULL, CARD_ARRAYS(mmu_inst, mmu_ports, mmu_keys),
      "", "Shares port 40 with CROMEMCO_BANK (which wins) and the SDI's "
          "48KTP (cpmemu warns)." },
    { "RTC", "Z80pack real-time clock", "emulator", "Z80pack RTC",
      DECODE_NONE, 0, NULL, CARD_ARRAYS(rtc_inst, rtc_ports, rtc_keys),
      "", NULL },
};

/* Starting values: what the profile editor writes alongside a card's
 * enable key when you switch the card on and the key isn't set yet.
 * cpmemu itself never applies these (a card with no backend is fitted
 * with nothing attached). Only TU-ART 0A, the Cromemco master console,
 * starts on the console; 1A/1B would fight it for the window. */
static const card_start_t g_start[] = {
    { "TUART0A", "TUART0A_CHA",    "cmd" },
    { "PTR300",  "PTR300_BACKEND", "file:printer.txt" },
};

int card_desc_start_count(void) { return N(g_start); }
const card_start_t *card_desc_start_at(int i) {
    return (i >= 0 && i < N(g_start)) ? &g_start[i] : NULL;
}

int card_desc_count(void) { return N(g_cards); }

const card_desc_t *card_desc_at(int idx) {
    return (idx >= 0 && idx < N(g_cards)) ? &g_cards[idx] : NULL;
}

const card_desc_t *card_desc_find(const char *id) {
    for (int i = 0; i < N(g_cards); i++)
        if (strcmp(g_cards[i].id, id) == 0) return &g_cards[i];
    return NULL;
}

int card_desc_inst_index(const card_desc_t *d, const char *name) {
    for (int i = 0; i < d->n_inst; i++)
        if (_stricmp(d->inst[i].name, name) == 0) return i;
    return -1;
}

int card_desc_effective_base(const card_desc_t *d, int inst) {
    if (inst < 0 || inst >= d->n_inst) return -1;
    int b = config_instance_base(d->inst[inst].name);
    return b >= 0 ? b : d->inst[inst].base;
}

/* Highest offset any port role reaches from the base. */
static int max_offset(const card_desc_t *d) {
    int hi = 0;
    for (int r = 0; r < d->n_ports; r++) {
        int top = d->ports[r].offset + (d->ports[r].count ? d->ports[r].count : 1) - 1;
        if (top > hi) hi = top;
    }
    return hi;
}

const char *card_desc_base_problem(const card_desc_t *d, int base) {
    static char why[96];
    if (base < 0 || base > 0xFF) return "must be 00-FF";
    if (d->base_step == 0) return "this card's ports are fixed";
    if (base % d->base_step) {
        if (d->decode == DECODE_BLOCK16 || d->decode == DECODE_BLOCK8 ||
            d->decode == DECODE_BLOCK4)
            snprintf(why, sizeof why, "must be a multiple of %02Xh (the card "
                     "decodes a %d-port block)", d->base_step, d->base_step);
        else
            snprintf(why, sizeof why, "must be a multiple of %02Xh",
                     d->base_step);
        return why;
    }
    if (base + max_offset(d) > 0xFF) {
        snprintf(why, sizeof why, "the card's ports would run past FF "
                 "(it uses base+00..base+%02X)", max_offset(d));
        return why;
    }
    return NULL;
}

/* ---- Startup check: descriptor vs what the card claimed ------------- */

static int find_card(const char *name) {
    for (int i = 0; i < s100_card_count(); i++)
        if (strcmp(s100_card_at(i)->name, name) == 0) return i;
    return -1;
}

static const char *inst_s100_name(const card_desc_t *d, int i) {
    return d->inst[i].s100_name ? d->inst[i].s100_name : d->s100_name;
}

/* Mark the ports instance `i` implements at `base`: 1 = always, 2 = optional. */
static void mark_inst(const card_desc_t *d, int i, uint8_t base, uint8_t want[256]) {
    for (int r = 0; r < d->n_ports; r++) {
        const port_role_t *pr = &d->ports[r];
        if (pr->inst_mask && !(pr->inst_mask & (1u << i))) continue;
        int n = pr->count ? pr->count : 1;
        for (int k = 0; k < n; k++) {
            uint8_t p = (uint8_t)(base + pr->offset + k);
            if (want[p] != 1) want[p] = (pr->flags & PR_OPTIONAL) ? 2 : 1;
        }
    }
}

int card_desc_check_registered(void) {
    int bad = 0;
    for (int c = 0; c < N(g_cards); c++) {
        const card_desc_t *d = &g_cards[c];
        if (d->n_ports == 0) continue;
        for (int i = 0; i < d->n_inst; i++) {
            const char *nm = inst_s100_name(d, i);
            /* Instances sharing one s100 card are checked together, at the
             * first of them. */
            int first = 1;
            for (int j = 0; j < i; j++)
                if (strcmp(inst_s100_name(d, j), nm) == 0) first = 0;
            if (!first) continue;
            int idx = find_card(nm);
            if (idx < 0) continue;                  /* not installed */

            uint8_t got[256] = { 0 };
            for (int p = 0; p < 256; p++)
                if (s100_port_owned_by((uint8_t)p, idx)) got[p] = 1;

            uint8_t want[256] = { 0 };
            for (int j = i; j < d->n_inst; j++) {
                if (strcmp(inst_s100_name(d, j), nm) != 0) continue;
                int base = card_desc_effective_base(d, j);
                if (base < 0) continue;             /* no base: not installed */
                uint8_t mine[256] = { 0 };
                mark_inst(d, j, (uint8_t)base, mine);
                int present = 0;
                for (int p = 0; p < 256; p++)
                    if (mine[p] == 1 && got[p]) present = 1;
                if (!present) continue;             /* instance not installed */
                for (int p = 0; p < 256; p++)
                    if (mine[p] && want[p] != 1) want[p] = mine[p];
            }

            for (int p = 0; p < 256; p++) {
                if (got[p] && !want[p]) {
                    fprintf(stderr, "desc: %s claims port %02X, which descriptor "
                            "%s does not list\n", nm, p, d->id);
                    bad++;
                } else if (!got[p] && want[p] == 1) {
                    fprintf(stderr, "desc: descriptor %s lists port %02X, but "
                            "%s did not claim it\n", d->id, p, nm);
                    bad++;
                }
            }
        }
    }
    return bad;
}
