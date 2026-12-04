#ifndef CPMEMU_COMPANIONS_H
#define CPMEMU_COMPANIONS_H

/* Companion programs (COMPANIONS.md): the windows and players cpmemu's
 * cards talk to. companions_resolve() works out, from the loaded g_config,
 * which companions the machine has and the command line that starts each
 * one. It is the only place that mapping is written: --show-companions,
 * the --dry-run "companions" block and autostart all use it. */

#define COMP_MAX 16

typedef struct {
    const char *id;          /* "DAZZLER", "SDI", "D7A", "SOUND",
                                "FRONTPANEL", "DISKVIEW", "TEK", "PLOTTER" */
    char        channel[24]; /* serial device: "SIO2 CHB"; card: ""      */
    char        key[32];     /* its _AUTOSTART key: "SIO2_CHB_AUTOSTART" */
    const char *program;     /* "dazzler-display.exe"; NULL = none yet    */
    char        args[600];   /* command-line arguments, quoted as needed  */
    const char *host;        /* where it runs (the card's host setting)   */
    int         port;        /* TCP port between it and cpmemu            */
    int         connects_in; /* 1: it connects to cpmemu (Tek); 0: cpmemu
                                connects to it                            */
    int         autostart_key; /* the profile's _AUTOSTART setting        */
    int         startable;   /* cpmemu could start it on this machine     */
    char        reason[300]; /* why not, when !startable                  */
} companion_t;

/* Fill `out` (up to `max`) with the companions of the loaded config, in a
 * fixed order: cards first, then serial-channel devices. Returns the
 * count. Reads only g_config and the file system (SOUND_CART must exist);
 * starts nothing. */
int companions_resolve(companion_t *out, int max);

/* "dazzler-display.exe 13750" for c, into buf. */
void companions_command(const companion_t *c, char *buf, unsigned n);

/* Would cpmemu start c? Its _AUTOSTART is on and it can be started. */
#define COMPANION_AUTOSTARTS(c) ((c)->autostart_key && (c)->startable)

#endif
