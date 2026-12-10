#ifndef CPMEMU_PANEL_H
#define CPMEMU_PANEL_H

/* Graphical front panel link (FRONT_PANEL.md). cpmemu connects to
 * frontpanel-display (TCP, default 127.0.0.1:13785), sends HELLO with
 * the model, then a LIGHTS frame FRONTPANEL_FPS times a second. Light
 * brightness is the fraction of bus cycles in the frame during which
 * each line was high; cpu.c reports every CPU bus cycle through
 * panel_bus() while a display is connected. */

#include <stdint.h>
#include <stddef.h>

/* 8080 status byte (as the IMSAI / Altair / Z-1 panels label it). */
#define PST_INTA  0x01
#define PST_WO    0x02    /* active low: 1 on reads / inputs */
#define PST_STACK 0x04
#define PST_HLTA  0x08
#define PST_OUT   0x10
#define PST_M1    0x20
#define PST_INP   0x40
#define PST_MEMR  0x80

/* Nonzero while a display is connected. cpu_step() tests it once per
 * instruction to pick the CPU core copy that reports bus cycles
 * (cpu_core.inc), so an unconnected panel costs one branch. */
extern int g_panel_active;

void panel_init(void);                 /* from main, when FRONTPANEL = on */
void panel_bus(uint16_t addr, uint8_t data, uint8_t status);

/* The bus-cycle histograms panel.c turns into light brightness. The
 * hooked CPU core updates them inline (PANEL_BUS) rather than calling
 * panel_bus() for every access. */
typedef struct {
    uint32_t alo[256], ahi[256], data[256], stat[256];
    uint32_t cycles;
} panel_hist_t;
extern panel_hist_t g_panel_hist;

/* SINGLE STEP walks the lights through a stepped instruction one machine
 * cycle per press, as the real CP-A does (FRONT_PANEL.md section 8.3).
 * While g_panel_rec is set the hooked core also hands each bus cycle to
 * panel_rec_cycle(); panel.c sets it around a stepped instruction only. */
extern int g_panel_rec;
void panel_rec_cycle(uint16_t addr, uint8_t data, uint8_t status);

#define PANEL_BUS(a, d, s) do {                \
        uint16_t a_ = (uint16_t)(a);           \
        g_panel_hist.alo[a_ & 0xFF]++;         \
        g_panel_hist.ahi[a_ >> 8]++;           \
        g_panel_hist.data[(uint8_t)(d)]++;     \
        g_panel_hist.stat[(uint8_t)(s)]++;     \
        g_panel_hist.cycles++;                 \
        if (g_panel_rec)                       \
            panel_rec_cycle(a_, (uint8_t)(d), (uint8_t)(s)); \
    } while (0)

void panel_set_datout(uint8_t val);    /* CP-A OUT FFh latch */
int  panel_connected(void);
int  panel_enabled(void);              /* FRONTPANEL = on */

/* Switch ids and positions on the wire (FRONT_PANEL.md section 11). */
#define PSW_EXAMINE 1
#define PSW_DEPOSIT 2
#define PSW_RESET   3
#define PSW_RUN     4
#define PSW_STEP    5
#define PSW_POWER   6
#define PSW_PROTECT 7
#define PSW_DOWN    0
#define PSW_UP      1
#define PSW_CENTRE  2

/* Machine side (main loop, monitor, control port). */
int  panel_cpu_held(void);     /* POWER off or RESET held: run no instructions */
void panel_run_step(void);     /* STOPPED: carry out a waiting SINGLE STEP */
int  panel_halt_runs(void);    /* a connected panel: HALT shows HLTA, no MON> */
void panel_wake(void);         /* GO / STEP: power a dark panel back on, no reset */
int  panel_press(int id, int pos);          /* -1 when no panel / bad args */
int  panel_set_toggles(uint16_t v);         /* -1 when no panel */
int  panel_state_json(char *out, size_t n); /* {"enabled":..,"power":..} */

#endif
