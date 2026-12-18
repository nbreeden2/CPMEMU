#include "cromemco_tuart_card.h"
#include "s100.h"
#include "config.h"
/* sim.h must precede cromemco-tu-art.h - the upstream header uses
 * BYTE in its prototypes but doesn't include sim.h itself. */
#include "cromemco_tuart/sim.h"
#include "cromemco_tuart/cromemco-tu-art.h"
#include "cromemco_tuart/cromemco-hal.h"
#include "cpu.h"          /* cpu.cycles + cpu_irq / cpu_irq_pending */

#include <stdio.h>
#include <stdint.h>

/* Thin s100 wrapper over the vendored TU-ART chip code. The chip
 * itself owns its state in file-scope globals (uart0a_*); this
 * wrapper just dispatches CPU port I/O to the right chip function
 * and pumps the HAL tick once per s100 tick. */

static uint8_t card0a_port_in(uint8_t port) {
    switch (port) {
        case 0x00: return cromemco_tuart_0a_status_in();
        case 0x01: return cromemco_tuart_0a_data_in();
        case 0x03: return cromemco_tuart_0a_interrupt_in();
        /* 0x02 (command) and 0x05-0x09 (timers) are out-only in the
         * cromemcosim canonical wiring. Reads to those ports on real
         * hardware float the bus; mirror that with 0xFF. */
        default:   return 0xFF;
    }
}

static void card0a_port_out(uint8_t port, uint8_t val) {
    switch (port) {
        case 0x00: cromemco_tuart_0a_baud_out      (val); break;
        case 0x01: cromemco_tuart_0a_data_out      (val); break;
        case 0x02: cromemco_tuart_0a_command_out   (val); break;
        case 0x03: cromemco_tuart_0a_interrupt_out (val); break;
        case 0x05: cromemco_tuart_0a_timer1_out    (val); break;
        case 0x06: cromemco_tuart_0a_timer2_out    (val); break;
        case 0x07: cromemco_tuart_0a_timer3_out    (val); break;
        case 0x08: cromemco_tuart_0a_timer4_out    (val); break;
        case 0x09: cromemco_tuart_0a_timer5_out    (val); break;
        default: break;
    }
}

/* ---- TU-ART 0A hardware-timer + interrupt delivery -----------------
 * The vendored chip lets the guest load 5 down-counter timers and an
 * interrupt mask, but the actual counting + IRQ delivery lived in
 * z80pack's 1ms background thread, which this port originally dropped
 * (the HAL tick only re-armed TBE and polled RDA). A multitasking OS
 * (Cromix) programs a timer for its scheduler tick and hangs forever
 * without these interrupts; single-tasking CP/M-likes (CDOS) never arm
 * the mask, so they are unaffected.
 *
 * We run the counters off the CPU cycle counter instead of a wall-clock
 * thread: z80pack's timer unit is 64us = 256 T-states at the Cromemco
 * 4MHz bus clock (the same 4MHz basis the WDI uses), so it stays correct
 * regardless of the emulator's throttle. A timer hitting zero is marked
 * -1 (expired); the highest-priority armed source then puts its RST
 * vector on the bus via cpu_irq() (IM 0), gated so a new request waits
 * until the CPU has taken the last one - z80pack's int_int gate. */

extern int uart0a_int_mask, uart0a_int, uart0a_int_pending, uart0a_rst7;
extern int uart0a_timer1, uart0a_timer2, uart0a_timer3, uart0a_timer4, uart0a_timer5;
extern int uart0a_tbe, uart0a_rda;

#define TUART_UNIT_CYCLES 256u       /* 64us @ 4MHz per timer step */
#define TUART_RTC_MS      510u        /* the Cromemco "512ms RTC", in real ms */

/* Host wall clock in milliseconds. GetTickCount forward-declared to avoid
 * <windows.h>, whose BYTE/WORD typedefs collide with the vendored sim.h.
 * kernel32 (already linked) resolves it. */
#ifdef _WIN32
unsigned long __stdcall GetTickCount(void);
#else
#include <time.h>
/* Linux: the same millisecond clock (plat.h can't be used here for the
 * same BYTE/WORD reason). */
static unsigned long GetTickCount(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long)ts.tv_sec * 1000ul + (unsigned long)(ts.tv_nsec / 1000000);
}
#endif

static uint64_t      g_tuart_timer_cycles;   /* cpu.cycles at the last timer step   */
static unsigned long g_tuart_rtc_ms;         /* GetTickCount at the last RTC tick    */
static int           g_tuart_rtc_pending;    /* COUNT of 510ms RTC ticks owed (capped) */

static void tuart0a_timer_irq(void) {
    /* Advance the down-counters by whole 64us units since the last call,
     * carrying the sub-unit remainder in g_tuart_timer_cycles. */
    uint64_t delta = cpu.cycles - g_tuart_timer_cycles;
    unsigned units = (unsigned)(delta / TUART_UNIT_CYCLES);
    if (units) {
        g_tuart_timer_cycles += (uint64_t)units * TUART_UNIT_CYCLES;
#define STEP(t) do { if ((t) > 0) { (t) -= (int)units; if ((t) <= 0) (t) = -1; } } while (0)
        STEP(uart0a_timer1); STEP(uart0a_timer2); STEP(uart0a_timer3);
        STEP(uart0a_timer4); STEP(uart0a_timer5);
#undef STEP
    }

    /* 510ms RTC tick (z80pack's "512ms RTC"). Cromix routes it to RST 38h
     * via RST-7 mode and uses it to advance its time-of-day clock (`time`,
     * `shutdown` countdown, ...). Unlike the scheduler timers this is driven
     * by the HOST wall clock, not emulated cycles, so the guest clock keeps
     * real time regardless of the emulator's throttle/load (matching
     * z80pack's real-time timing thread). Advance one period per call so a
     * small backlog catches up across the frequent per-batch ticks; after a
     * long stall (monitor break, host hiccup) resync to now instead of
     * machine-gunning the missed ticks.
     *
     * The pending COUNT (not a flag) matters: while Cromix sits in a
     * blocking console read the CPU can't take interrupts, so several RTC
     * ticks accrue before it resumes - counting them lets the guest clock
     * catch up to real time instead of losing the wait. Capped so a long
     * pause can't fire hundreds of interrupts at once. */
    {
        unsigned long now = GetTickCount();
        unsigned long gap = now - g_tuart_rtc_ms;
        if (gap >= 64u * TUART_RTC_MS) {
            g_tuart_rtc_ms = now;            /* long stall: drop the paused window */
        } else {
            while (gap >= TUART_RTC_MS) {
                g_tuart_rtc_ms += TUART_RTC_MS;
                gap -= TUART_RTC_MS;
                if (g_tuart_rtc_pending < 64) g_tuart_rtc_pending++;
            }
        }
    }

    /* Only one interrupt in flight until the CPU services it. */
    if (cpu_irq_pending()) return;

    /* Priority order per z80pack timing(): T1, T2, (disk EOJ - not routed
     * here), T3, RDA, TBE, T4, T5. One-shot timers clear to 0 on fire
     * (the guest's handler re-arms them). */
#define FIRE(vec) do { uart0a_int = (vec); uart0a_int_pending = 1; cpu_irq((uint8_t)(vec)); } while (0)
    if (uart0a_timer1 == -1 && (uart0a_int_mask & 1))   { uart0a_timer1 = 0; FIRE(0xC7); return; }
    if (uart0a_timer2 == -1 && (uart0a_int_mask & 2))   { uart0a_timer2 = 0; FIRE(0xCF); return; }
    if (uart0a_timer3 == -1 && (uart0a_int_mask & 8))   { uart0a_timer3 = 0; FIRE(0xDF); return; }
    if (uart0a_rda            && (uart0a_int_mask & 16))  { FIRE(0xE7); return; }
    if (uart0a_tbe == 2) { uart0a_tbe = 1; if (uart0a_int_mask & 32) { FIRE(0xEF); return; } }
    if (uart0a_timer4 == -1 && (uart0a_int_mask & 64))  { uart0a_timer4 = 0; FIRE(0xF7); return; }
    if (uart0a_timer5 == -1 && (uart0a_int_mask & 128) && !uart0a_rst7) { uart0a_timer5 = 0; FIRE(0xFF); return; }
    /* Timer 5 and the RTC share vector 0xFF (RST 38h), selected by RST-7
     * mode: !rst7 -> timer 5 (above), rst7 -> the 510ms RTC (here). */
    if (g_tuart_rtc_pending > 0 && uart0a_rst7 && (uart0a_int_mask & 128)) { g_tuart_rtc_pending--; FIRE(0xFF); return; }
#undef FIRE
}

static void card0a_reset(void) {
    cromemco_tuart_reset();
    hal_reset();
    g_tuart_timer_cycles = cpu.cycles;
    g_tuart_rtc_ms       = GetTickCount();
    g_tuart_rtc_pending  = 0;
}

static void card0a_tick(void) {
    cromemco_hal_tick();
    tuart0a_timer_irq();
}

static s100_card_t tuart0a_card = {
    .name     = "Cromemco TU-ART 0A",
    .port_in  = card0a_port_in,
    .port_out = card0a_port_out,
    .reset    = card0a_reset,
    .tick     = card0a_tick,
};

/* 0a canonical ports: status/baud, data, command, interrupt, then
 * the five timer-out ports. Port 0x04 (parallel) is intentionally
 * unclaimed — the cromemcosim wiring omits it on the master TU-ART. */
static const uint8_t tuart0a_ports[] = {
    0x00, 0x01, 0x02, 0x03,
    0x05, 0x06, 0x07, 0x08, 0x09,
};

void cromemco_tuart_0a_init(serial_backend_t *backend) {
    cromemco_hal_attach_backend(TUART0A, backend);
    /* One-time chip reset to put all three internal channels into a
     * known state (TBE armed, RDA clear, timers idle). Subsequent
     * RESETs come via card0a_reset on system RESET. */
    cromemco_tuart_reset();
    s100_register(&tuart0a_card,
                  tuart0a_ports, sizeof tuart0a_ports,
                  0, 0);
    log_status("tuart0a: backend=%s\n",
               backend ? backend->name : "(none)");
}

/* ------------------------------------------------------------------
 * TU-ART 1a (base 0x20) and 1b (base 0x50). Both have the same shape:
 * status/baud, data, command, interrupt, parallel — no timers (those
 * live only on the master 0a). The chip code has separate per-card
 * port functions (cromemco_tuart_1a_* and cromemco_tuart_1b_*), so
 * each card gets its own port dispatcher.
 * ------------------------------------------------------------------ */

static uint8_t card1a_port_in(uint8_t port) {
    switch (port - 0x20) {
        case 0: return cromemco_tuart_1a_status_in();
        case 1: return cromemco_tuart_1a_data_in();
        case 3: return cromemco_tuart_1a_interrupt_in();
        case 4: return cromemco_tuart_1a_parallel_in();
        /* 0x22 (command) is out-only. */
        default: return 0xFF;
    }
}

static void card1a_port_out(uint8_t port, uint8_t val) {
    switch (port - 0x20) {
        case 0: cromemco_tuart_1a_baud_out      (val); break;
        case 1: cromemco_tuart_1a_data_out      (val); break;
        case 2: cromemco_tuart_1a_command_out   (val); break;
        case 3: cromemco_tuart_1a_interrupt_out (val); break;
        case 4: cromemco_tuart_1a_parallel_out  (val); break;
        default: break;
    }
}

static uint8_t card1b_port_in(uint8_t port) {
    switch (port - 0x50) {
        case 0: return cromemco_tuart_1b_status_in();
        case 1: return cromemco_tuart_1b_data_in();
        case 3: return cromemco_tuart_1b_interrupt_in();
        case 4: return cromemco_tuart_1b_parallel_in();
        default: return 0xFF;
    }
}

static void card1b_port_out(uint8_t port, uint8_t val) {
    switch (port - 0x50) {
        case 0: cromemco_tuart_1b_baud_out      (val); break;
        case 1: cromemco_tuart_1b_data_out      (val); break;
        case 2: cromemco_tuart_1b_command_out   (val); break;
        case 3: cromemco_tuart_1b_interrupt_out (val); break;
        case 4: cromemco_tuart_1b_parallel_out  (val); break;
        default: break;
    }
}

/* 1a/1b share the chip-level reset entrypoint (cromemco_tuart_reset
 * resets all three internal channels). Calling it from any card's
 * reset is harmless — system RESET hits every card so the three
 * registrations would each call it; idempotent. */
static void card1ab_reset(void) {
    cromemco_tuart_reset();
    hal_reset();
}

static s100_card_t tuart1a_card = {
    .name     = "Cromemco TU-ART 1A",
    .port_in  = card1a_port_in,
    .port_out = card1a_port_out,
    .reset    = card1ab_reset,
    .tick     = card0a_tick,    /* shared single tick - polls all 3 backends */
};

static s100_card_t tuart1b_card = {
    .name     = "Cromemco TU-ART 1B",
    .port_in  = card1b_port_in,
    .port_out = card1b_port_out,
    .reset    = card1ab_reset,
    .tick     = card0a_tick,
};

static const uint8_t tuart1a_ports[] = {
    0x20, 0x21, 0x22, 0x23, 0x24,
};

static const uint8_t tuart1b_ports[] = {
    0x50, 0x51, 0x52, 0x53, 0x54,
};

void cromemco_tuart_1a_init(serial_backend_t *backend) {
    cromemco_hal_attach_backend(TUART1A, backend);
    cromemco_tuart_reset();
    s100_register(&tuart1a_card,
                  tuart1a_ports, sizeof tuart1a_ports,
                  0, 0);
    log_status("tuart1a: backend=%s\n",
               backend ? backend->name : "(none)");
}

void cromemco_tuart_1b_init(serial_backend_t *backend) {
    cromemco_hal_attach_backend(TUART1B, backend);
    cromemco_tuart_reset();
    s100_register(&tuart1b_card,
                  tuart1b_ports, sizeof tuart1b_ports,
                  0, 0);
    log_status("tuart1b: backend=%s\n",
               backend ? backend->name : "(none)");
}
