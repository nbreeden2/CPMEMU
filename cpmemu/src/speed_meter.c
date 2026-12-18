/* speed_meter.c - the CPU's measured speed. See speed_meter.h.
 *
 * Run time and cycles are summed batch start to batch start, so the
 * throttle's sleep after a batch counts as running (it is what makes
 * 4 MHz 4 MHz). A stretch with a stop in it (speed_meter_gap) is dropped
 * whole: at most one batch, a few ms, and any cycles single-stepped while
 * stopped go with it. Every 250 ms of running adds a snapshot; the speed
 * is taken from the snapshot about 3 s back to now. */

#include "speed_meter.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

#define SNAP_MAX   16            /* 4 s of 250 ms snapshots */
#define SNAP_TICKS 4             /* per second (250 ms) */
#define SPAN_SECS  3.0

static LARGE_INTEGER g_freq;
static int      g_have_prev, g_gap;
static int64_t  g_prev_t;
static uint64_t g_prev_c;
static int64_t  g_run_t;         /* QPC ticks of running */
static uint64_t g_run_c;         /* cycles in that time */

static struct { int64_t t; uint64_t c; } g_snap[SNAP_MAX];
static int g_nsnap, g_head;      /* g_head = next slot to write */

void speed_meter_batch(uint64_t cycles) {
    LARGE_INTEGER now;
    if (!g_freq.QuadPart) QueryPerformanceFrequency(&g_freq);
    QueryPerformanceCounter(&now);
    if (g_have_prev && !g_gap && cycles >= g_prev_c) {
        g_run_t += now.QuadPart - g_prev_t;
        g_run_c += cycles - g_prev_c;
    }
    g_prev_t = now.QuadPart;
    g_prev_c = cycles;
    g_have_prev = 1;
    g_gap = 0;

    int64_t last = g_nsnap ? g_snap[(g_head + SNAP_MAX - 1) % SNAP_MAX].t : 0;
    if (g_nsnap == 0 || g_run_t - last >= g_freq.QuadPart / SNAP_TICKS) {
        g_snap[g_head].t = g_run_t;
        g_snap[g_head].c = g_run_c;
        g_head = (g_head + 1) % SNAP_MAX;
        if (g_nsnap < SNAP_MAX) g_nsnap++;
    }
}

void speed_meter_gap(void) { g_gap = 1; }

void speed_meter_reset(void) {
    g_nsnap = g_head = 0;
    g_run_t = 0;
    g_run_c = 0;
    g_gap = 1;
}

int speed_meter_get(double *mhz, double *secs) {
    if (!g_freq.QuadPart || g_nsnap == 0) return 0;
    /* The oldest snapshot still within SPAN_SECS of now. */
    int64_t span = (int64_t)(SPAN_SECS * (double)g_freq.QuadPart);
    int64_t t0 = g_run_t;
    uint64_t c0 = g_run_c;
    for (int k = 1; k <= g_nsnap; k++) {
        int i = (g_head + SNAP_MAX - k) % SNAP_MAX;
        if (g_run_t - g_snap[i].t > span) break;
        t0 = g_snap[i].t;
        c0 = g_snap[i].c;
    }
    double dt = (double)(g_run_t - t0) / (double)g_freq.QuadPart;
    if (dt < 0.25) return 0;
    *mhz  = (double)(g_run_c - c0) / dt / 1e6;
    *secs = dt;
    return 1;
}
