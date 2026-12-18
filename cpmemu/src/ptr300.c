#include "ptr300.h"
#include "s100.h"
#include "config.h"

#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

/* IMSAI PTR-300 line printer card — see ptr300.h.
 *
 * Singleton: only one PTR-300 per system (a real IMSAI box wouldn't
 * have two parallel printers anyway). The card claims one port; status
 * reads and data writes share the address. */

static struct {
    int               active;
    uint8_t           port_base;
    serial_backend_t *backend;
    /* Auto-FF idle timer. idle_ms = 0 means feature disabled and the
     * other two fields are ignored. idle_armed becomes 1 on each
     * non-FF byte written and is cleared either when the user emits
     * their own FF (we assume they're ejecting the page) or after the
     * timer fires once and we send the auto-FF. */
    int               idle_ms;
    int               idle_armed;
    DWORD             last_tx_ms;
} g_ptr;

static uint8_t ptr300_port_in(uint8_t port) {
    (void)port;
    /* Status byte. The BIOS treats 0xFF as "no printer attached" (the
     * pulled-up bus default), so when a backend is wired we always
     * return a non-0xFF value with bit 2 (ready) set. Our backends
     * don't support flow-control queries — file appends never block,
     * TCP send drops on backpressure rather than reporting it — so
     * "always ready" is the honest answer. */
    if (!g_ptr.backend) return 0xFF;
    return 0x04;
}

static void ptr300_port_out(uint8_t port, uint8_t val) {
    (void)port;
    if (g_ptr.backend) g_ptr.backend->tx(g_ptr.backend, val);

    if (g_ptr.idle_ms > 0) {
        if (val == 0x0C) {
            /* User-emitted form feed — page already ejecting, no need
             * for an auto-FF. Disarm the timer so we don't follow up
             * with a second FF and eject a blank page. */
            g_ptr.idle_armed = 0;
        } else if (val < 0x80) {
            /* Page content (printable ASCII or standard control codes
             * like CR/LF/Tab) arms the auto-FF timer. High-bit-set
             * bytes — BIOS init commands (the cpm2260k cold-boot
             * sends 0x80 once, see BIOS.ASM BO2:), escape-sequence
             * continuations, printer-specific control bytes — do not
             * arm. Without this filter the BIOS init byte triggers a
             * blank page ejection at every cpmemu start. */
            g_ptr.idle_armed = 1;
            g_ptr.last_tx_ms = GetTickCount();
        }
    }
}

static void ptr300_tick(void) {
    if (g_ptr.backend && g_ptr.backend->tick) g_ptr.backend->tick(g_ptr.backend);

    if (g_ptr.idle_ms > 0 && g_ptr.idle_armed) {
        DWORD elapsed = GetTickCount() - g_ptr.last_tx_ms;
        if (elapsed >= (DWORD)g_ptr.idle_ms) {
            /* Disarm before the tx so we don't recurse on this byte
             * — port_out wouldn't see it (we're going through the
             * backend directly), but belt and suspenders. */
            g_ptr.idle_armed = 0;
            if (g_ptr.backend) g_ptr.backend->tx(g_ptr.backend, 0x0C);
            /* Per-fire diagnostic suppressed — clutters the CP/M
             * console for every print job. Re-enable for debug:
             *   fprintf(stderr, "ptr-300: auto-FF after %u ms idle\n",
             *           (unsigned)elapsed);
             */
            (void)elapsed;
        }
    }
}

static void ptr300_shutdown(void) {
    if (g_ptr.backend && g_ptr.backend->shutdown) g_ptr.backend->shutdown(g_ptr.backend);
}

static void ptr300_reset(void) {
    /* A CPU reset shouldn't truncate an in-progress print spool — the
     * file/socket stays open through reset. Just bounce backend reset
     * if the backend wants to know. */
    if (g_ptr.backend && g_ptr.backend->reset) g_ptr.backend->reset(g_ptr.backend);
}

static s100_card_t ptr300_card = {
    .name     = "IMSAI PTR-300",
    .port_in  = ptr300_port_in,
    .port_out = ptr300_port_out,
    .reset    = ptr300_reset,
    .shutdown = ptr300_shutdown,
    .tick     = ptr300_tick,
};

void ptr300_init(uint8_t port_base, serial_backend_t *backend, int idle_ms) {
    if (g_ptr.active) {
        fprintf(stderr, "ptr-300: already installed at %02X, ignoring base=%02X\n",
                g_ptr.port_base, port_base);
        return;
    }
    g_ptr.active     = 1;
    g_ptr.port_base  = port_base;
    g_ptr.backend    = backend;
    g_ptr.idle_ms    = (idle_ms > 0) ? idle_ms : 0;
    g_ptr.idle_armed = 0;
    g_ptr.last_tx_ms = 0;

    uint8_t ports[1] = { port_base };
    s100_register(&ptr300_card, ports, sizeof ports, 0, 0);

    if (g_ptr.idle_ms > 0) {
        log_status("ptr-300 @ %02X: backend=%s, auto-FF after %d ms idle\n",
                port_base, backend ? backend->name : "(none)", g_ptr.idle_ms);
    } else {
        log_status("ptr-300 @ %02X: backend=%s, auto-FF disabled\n",
                port_base, backend ? backend->name : "(none)");
    }
}
