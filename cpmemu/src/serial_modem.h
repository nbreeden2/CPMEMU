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
 * Steps 1+2+3+4+5 wired: AT command parser; echo; result codes;
 * S-register read/write; ATZ / AT&F resets; outbound dial via
 * ATD <host[:port]> with synchronous DNS, non-blocking TCP connect,
 * raw passthrough, +++ escape with guard timer, ATH hangup, ATO online
 * return; telnet IAC filter + minimal negotiation; inbound listener
 * (listen=PORT) with RING cadence, ATA, S0 auto-answer, busy-line and
 * answer-timeout edge cases; phonebook with digits/name lookup.
 * Step 6 (docs/polish) remaining. See MODEM_CARD.md. */
serial_backend_t *serial_modem_new(const char *opts);

#endif
