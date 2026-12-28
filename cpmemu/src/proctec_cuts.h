#ifndef CPMEMU_PROCTEC_CUTS_H
#define CPMEMU_PROCTEC_CUTS_H

/* Processor Technology CUTS cassette interface (VDM1_CARD.md section 5).
 * A UART, a Kansas City modem and two motor relays: status / control at
 * CUTS_PORT, data at CUTS_PORT+1. Tapes are Solace .SVT files held in
 * memory; the emulation works on bytes, not sound. */

#include <stddef.h>
#include <stdint.h>

#define CUTS_UNITS 2

void cuts_init(void);
int  cuts_installed(void);

typedef struct {
    const char *name;       /* as loaded (NULL = no tape) */
    const char *path;       /* resolved file */
    double pos_s, len_s;    /* position and length of tape used, seconds */
    int motor;              /* the card's relay for this unit is on */
    int rec;                /* REC pressed (else PLAY) */
    int changed;            /* recorded on since loaded or last written */
    int readonly;           /* READONLY line or a read-only file */
} cuts_info_t;

void        cuts_info(int unit, cuts_info_t *out);   /* unit 1 or 2 */
const char *cuts_tapes_dir(void);
int         cuts_speed300(void);                     /* latch bit 5 */
int         cuts_fast(void);                         /* CUTS_SPEED = fast */
uint8_t     cuts_status_byte(void);

/* The recorder controls (MON> TAPE, the control port's tape.*).
 * op: LOAD file | NEW file | EJECT | REWIND | POS secs | PLAY | RECORD.
 * 0 = done, -1 = refused (err says why). */
int cuts_tape_op(int unit, const char *op, const char *arg,
                 char *err, size_t errsz);

#endif
