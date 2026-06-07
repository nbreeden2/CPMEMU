#ifndef CPMEMU_SERIAL_H
#define CPMEMU_SERIAL_H

#include <stdint.h>

/* Serial backend vtable.
 *
 * A "backend" is whatever sits on the far end of a serial card's wire:
 * the host console (CMD), a TCP socket to another program or a remote
 * terminal, a real USB-to-RS232 COM port on the host. Serial cards
 * (the current placeholder SIO, future SIO-2, 88-2SIO, Hayes modem
 * card) call through these function pointers instead of touching any
 * transport code directly — so the same card can drive a host shell,
 * an external VT100 window, or a physical VT100 by just swapping the
 * backend it was handed at init.
 *
 * Lifetime: each backend type has a factory (e.g. serial_cmd_get()
 * for the singleton CMD backend, serial_tcp_new(host,port) for TCP).
 * The factory returns a pointer that stays valid for the run; cards
 * keep the pointer and call through it. The serial_backend_t struct
 * itself is usually embedded in a per-backend state struct, with the
 * vtable fields at the top.
 */
typedef struct serial_backend serial_backend_t;
struct serial_backend {
    const char *name;           /* for diagnostics, e.g. "cmd", "tcp:..." */

    /* Non-blocking: 1 if rx() would return without waiting. */
    int     (*rx_ready)(serial_backend_t *b);

    /* Blocking: return one byte from the remote end. Backends that
     * truly block (like tty_rx) should cooperate with the emulator's
     * idle hook so cards still tick while we wait. Returns 0 if the
     * emulator is shutting down. */
    uint8_t (*rx)      (serial_backend_t *b);

    /* Best-effort send. Backends that can stall (TCP to a slow reader)
     * may buffer or drop as appropriate for their semantics. */
    void    (*tx)      (serial_backend_t *b, uint8_t val);

    /* Optional (NULL = no-op). Called on system RESET. */
    void    (*reset)   (serial_backend_t *b);

    /* Optional. Called at emulator shutdown. */
    void    (*shutdown)(serial_backend_t *b);

    /* Optional. Called once per CPU batch from the owning card's s100
     * tick. Backends that need their own pacing (TCP reconnect timers,
     * draining OS read buffers) do work here. */
    void    (*tick)    (serial_backend_t *b);

    /* Optional. Returns 1 if the backend is asserting carrier (the
     * "modem on the other end of the line" is connected to a remote
     * peer), 0 otherwise. NULL ⇒ the SIO-2 / 88-2SIO host card leaves
     * its carrier-status bit at the "no carrier signal exposed"
     * baseline. CP/M comm software (BYE, MEX) checks the host card's
     * carrier bit to detect line loss; only the modem backend has a
     * meaningful answer to give, so the other backends leave this
     * NULL and behave exactly as they did before this hook existed. */
    int     (*get_carrier)(serial_backend_t *b);
};

/* CMD backend: host console via tty.c. Singleton — there is only one
 * physical stdio pair. tty_init() must have been called first. */
serial_backend_t *serial_cmd_get(void);

/* Wire an "AUX port" backend onto the console (VT100/VT132) backend.
 * While the console TX stream is in VT132 AUX-redirect mode (entered
 * with ESC [ ? 3 8 h, left with ESC <ETX>), bytes are diverted to this
 * backend instead of the host console — mirroring a VT100/VT132 with a
 * Tek 4010 hung off its AUX serial port. Pass NULL to detach. Only
 * meaningful when the console is bound to the CMD backend. */
void serial_cmd_set_aux(serial_backend_t *aux);

#endif
