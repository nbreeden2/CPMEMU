#include "serial.h"
#include "tty.h"
#include "control.h"
#include <stddef.h>

/* CMD backend — wraps the host-console tty module.
 *
 * There is only one physical stdio pair on the host, so this backend
 * is a file-scope singleton. Any serial card bound to this backend
 * becomes "the host console": its TX bytes go to stdout, its RX reads
 * pull from the keyboard queue, and outbound bytes are announced to
 * the control protocol as console events (matching prior behavior
 * when sio_port_out called control_event_console_output directly).
 *
 * The blocking rx() cooperates with the emulator's idle hook via
 * tty_rx, so cards continue to tick while CP/M is parked on a
 * console read.
 *
 * VT100/VT132 AUX-port relay
 * --------------------------
 * A real VT100/VT132 can redirect its received serial stream out an AUX
 * port — where a Tek 4010 storage-tube terminal is typically hung — on
 * seeing ESC [ ? 3 8 h, and pull it back to the screen on ESC <ETX>.
 * The highnibble VT132 firmware and period PLOT10 software (PLOT.COM)
 * use this to interleave Tek vectors with normal console text over the
 * single console wire.
 *
 * conhost (our stand-in VT100) has no such relay. When an AUX backend
 * is wired via serial_cmd_set_aux() we emulate it here: a small state
 * machine watches the console TX stream for the enter/leave sequences
 * and, while "AUX on", diverts bytes to the AUX backend (typically a
 * tcp-listen wire that tek-display attaches to) instead of the host
 * console. With no AUX backend wired the path is byte-for-byte
 * identical to before. */

static serial_backend_t *aux = NULL;   /* NULL = no relay; pass-through */

/* RX is the union of the host keyboard and the AUX back-channel.
 *
 * AUX-port return path: a real VT100/VT132 AUX connector is bidirectional
 * — the Tek 4010's GIN crosshair report, a serial printer's status, or
 * PLOT's "Ctrl-C on the Tek" all travel back up the AUX wire to the host
 * console. We model that by always merging the AUX backend's RX into
 * console input: whatever tek-display (or whatever is wired to CON_AUX)
 * sends back reads as console RX. AUX bytes take priority over the
 * keyboard. Callers use the poll-then-read pattern (sio2 refresh_rx, the
 * BDOS console-status check), so cmd_rx is reached with a byte ready. */
static int cmd_rx_ready(serial_backend_t *b) {
    (void)b;
    if (tty_rx_ready()) return 1;
    if (aux && aux->rx_ready && aux->rx_ready(aux)) return 1;
    return 0;
}

static uint8_t cmd_rx(serial_backend_t *b) {
    (void)b;
    if (aux && aux->rx_ready && aux->rx_ready(aux)) return aux->rx(aux);
    return tty_rx();
}

/* ---- VT132 AUX relay state ------------------------------------------ */
/* (the aux backend pointer is declared above cmd_rx_ready, which uses it) */

/* Enter-AUX sequence: ESC [ ? 3 8 h. Bytes matching a prefix are held
 * (not emitted); on mismatch the held prefix is flushed to the console
 * verbatim. */
static const uint8_t AUX_ENTER[] = { 0x1B, '[', '?', '3', '8', 'h' };
#define AUX_ENTER_LEN ((int)(sizeof AUX_ENTER))
#define ETX 0x03

static int aux_on      = 0;   /* 1 = TX currently diverted to the AUX wire */
static int enter_idx   = 0;   /* AUX_ENTER bytes matched so far (OFF mode)  */
static int aux_saw_esc = 0;   /* ON mode: holding an ESC, awaiting <ETX>    */

static void console_emit(uint8_t val) {
    tty_tx(val);
    control_event_console_output(val);
}

/* OFF mode: scan for the enter sequence; everything else goes to the
 * console exactly as before the relay existed. */
static void aux_off_byte(uint8_t val) {
    if (val == AUX_ENTER[enter_idx]) {
        if (++enter_idx == AUX_ENTER_LEN) {   /* full match — divert */
            enter_idx   = 0;
            aux_on      = 1;
            aux_saw_esc = 0;
        }
        return;                               /* held / consumed */
    }
    /* Mismatch: flush the held prefix verbatim, then reconsider this
     * byte as a possible fresh start. ESC is the only byte that repeats
     * as a lead, so a single retry is sufficient. */
    for (int i = 0; i < enter_idx; i++) console_emit(AUX_ENTER[i]);
    enter_idx = 0;
    if (val == AUX_ENTER[0]) enter_idx = 1;   /* this byte starts a match */
    else                     console_emit(val);
}

/* ON mode: transparently forward to the AUX wire, but keep watching for
 * the ESC <ETX> leave sequence. ESC followed by anything other than ETX
 * (e.g. ESC FF / ESC DC1 that PLOT's tekClear emits) is data: forward
 * both. */
static void aux_on_byte(uint8_t val) {
    if (aux_saw_esc) {
        aux_saw_esc = 0;
        if (val == ETX) { aux_on = 0; return; }    /* leave AUX, eat both */
        if (aux) aux->tx(aux, 0x1B);               /* ESC was data */
        if (val == 0x1B) { aux_saw_esc = 1; return; }
        if (aux) aux->tx(aux, val);
        return;
    }
    if (val == 0x1B) { aux_saw_esc = 1; return; }  /* hold, test next byte */
    if (aux) aux->tx(aux, val);
}

static void cmd_tx(serial_backend_t *b, uint8_t val) {
    (void)b;
    if (!aux) { console_emit(val); return; }       /* no relay wired */
    if (aux_on) aux_on_byte(val);
    else        aux_off_byte(val);
}

/* The AUX backend (typically a tcp-listen wire) needs ticking to accept
 * its client and pump sockets. Both the placeholder SIO card and the
 * SIO-2 card forward tick() to their backend, so routing it through the
 * console backend reaches the AUX wire regardless of which card hosts
 * the console. */
static void cmd_tick(serial_backend_t *b) {
    (void)b;
    if (aux && aux->tick) aux->tick(aux);
}

/* A machine reset abandons any half-finished escape sequence and
 * returns the stream to the console. */
static void cmd_reset(serial_backend_t *b) {
    (void)b;
    enter_idx   = 0;
    aux_on      = 0;
    aux_saw_esc = 0;
    if (aux && aux->reset) aux->reset(aux);
}

static void cmd_shutdown(serial_backend_t *b) {
    (void)b;
    if (aux && aux->shutdown) aux->shutdown(aux);
}

static serial_backend_t cmd_backend = {
    .name     = "cmd",
    .rx_ready = cmd_rx_ready,
    .rx       = cmd_rx,
    .tx       = cmd_tx,
    .reset    = cmd_reset,
    .shutdown = cmd_shutdown,
    .tick     = cmd_tick,
};

serial_backend_t *serial_cmd_get(void) {
    return &cmd_backend;
}

void serial_cmd_set_aux(serial_backend_t *a) {
    aux         = a;
    enter_idx   = 0;
    aux_on      = 0;
    aux_saw_esc = 0;
}
