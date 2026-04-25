#ifndef CPMEMU_CONFIG_H
#define CPMEMU_CONFIG_H

#include <stdint.h>

/* Parsed CPMEMU.CNF. Fields are populated by config_load; consumers read
 * them directly. rom_path is non-NULL iff the CNF supplied a ROM= entry.
 * rom_path is an absolute path when the CNF value was relative, resolved
 * against the CNF file's own directory. has_autostart distinguishes
 * "AUTOSTART=0000" from "no AUTOSTART key". */
typedef struct {
    char     *rom_path;
    int       has_autostart;
    uint16_t  autostart;
    /* DAZZLER display program location. dazzler_host is non-NULL iff the
     * CNF had a DAZZLER_DISPLAY = host:port entry. The DAZZLER card is
     * registered unconditionally; this only controls whether the card
     * tries to stream frames to an external display. */
    char     *dazzler_host;
    uint16_t  dazzler_port;
    /* Emulated CPU clock speed in MHz. 0 = unlimited (run at host
     * speed). main.c throttles the run loop to this rate via Sleep
     * when non-zero. Runtime-adjustable via the monitor's V command. */
    int       cpu_speed_mhz;
    /* Control protocol TCP listener port. 0 = disabled. Default 13760
     * set by config_load when key absent. */
    uint16_t  control_port;
    /* SIO card backend selector (raw string from CPMEMU.CNF). NULL =
     * key absent, which io_init treats as "cmd" (host console). Known
     * forms today:
     *   "cmd"                 — host console (serial_cmd)
     *   "tcp:HOST:PORT"       — serial_tcp client
     * Future: "com:COMn:baud,fmt" for USB-COM.
     * io.c owns the parsing; config.c just carries the raw value. */
    char     *sio_backend_spec;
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

void config_free(void);

#endif
