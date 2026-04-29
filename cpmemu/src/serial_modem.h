#ifndef CPMEMU_SERIAL_MODEM_H
#define CPMEMU_SERIAL_MODEM_H

#include <stdint.h>
#include "serial.h"

/* Hayes Smartmodem-compatible serial backend. The far end of the
 * "phone line" is a TCP connection to a telnet BBS (or any other
 * raw-TCP service); ATDT takes a hostname or a phonebook key, opens
 * a socket, and patches the byte stream through.
 *
 * URL options (comma- or semicolon-separated key=value pairs after
 * the "modem:" prefix):
 *
 *   phonebook=PATH    — phonebook file for digit / name dial-string
 *                       lookup. Default: none (phonebook dial fails
 *                       with NO ANSWER).
 *   listen=PORT       — accept inbound calls on 127.0.0.1:PORT.
 *                       0 or absent ⇒ outbound-only.
 *   connect-rate=N    — speed reported in CONNECT result codes
 *                       (300/1200/2400/9600). Default 2400.
 *
 * Examples:
 *
 *   SIO2_BACKEND_B = modem:
 *   SIO2_BACKEND_B = modem:phonebook=modem-phonebook.txt
 *   SIO2_BACKEND_B = modem:phonebook=phonebook.txt,listen=2323
 *
 * Steps 1-6 shipped. AT command parser; echo; result codes;
 * S-register read/write; ATZ / AT&F resets; outbound dial via
 * ATD <host[:port]> with synchronous DNS, non-blocking TCP connect,
 * raw passthrough, +++ escape with guard timer, ATH hangup, ATO online
 * return; telnet IAC filter + minimal negotiation; inbound listener
 * (listen=PORT) with RING cadence, ATA, S0 auto-answer, busy-line and
 * answer-timeout edge cases; phonebook with digits/name lookup;
 * MON> MODEM status command for live introspection. See MODEM_CARD.md. */
serial_backend_t *serial_modem_new(const char *opts);

/* Status snapshot for the MON> MODEM command. Filled by
 * serial_modem_status() with the current state of one modem instance.
 * Strings inside are owned by the modem; they're stable until the
 * modem is destroyed at shutdown. */
typedef enum {
    MM_STATUS_COMMAND = 0,
    MM_STATUS_DATA    = 1,
    MM_STATUS_RINGING = 2
} serial_modem_mode_t;

typedef struct {
    const char         *backend_name;   /* e.g. "modem:listen=2323,rate=2400" */
    serial_modem_mode_t mode;
    int                 connected;      /* 1 if a TCP session is up */
    int                 listen_port;    /* 0 if outbound-only */
    int                 connect_rate;   /* speed reported in CONNECT */
    int                 listening;      /* 1 if the listen socket is bound */
    const char         *dialed_host;    /* "" if no dial in progress / past */
    int                 dialed_port;
    uint8_t             s0;             /* S0 auto-answer rings */
    int                 phonebook_count;
    int                 to_dte_queued;  /* bytes queued from modem -> DTE */
} serial_modem_status_t;

/* Number of modem instances currently live (tracks all serial_modem_new
 * factories that haven't been shut down). */
int serial_modem_count(void);

/* Fill *out with the status of modem instance idx (0..count-1).
 * Returns 0 on success, -1 if idx is out of range. */
int serial_modem_status(int idx, serial_modem_status_t *out);

#endif
