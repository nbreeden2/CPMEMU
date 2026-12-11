#ifndef CPMEMU_SPEED_METER_H
#define CPMEMU_SPEED_METER_H

/* Measured CPU speed: how many emulated clock cycles (T-states, from
 * cpu.cycles) the CPU really runs per second of wall time, averaged over
 * the last few seconds of running. Time the CPU spends stopped (MON>,
 * STOPPED, panel POWER off) never counts. Shown by MON> CLOCK and the
 * control port's cpu.state ("mhz"). Works with CLOCK 0 (unlimited) too. */

#include <stdint.h>

/* Main run loop, at the start of every batch of instructions. */
void speed_meter_batch(uint64_t cycles);

/* The CPU stopped, or something else broke the run: the stretch since
 * the last batch start is not counted. Called from speed_session_reset. */
void speed_meter_gap(void);

/* Forget the history (the clock setting changed). */
void speed_meter_reset(void);

/* 1 and the speed (MHz) and the run time it covers (seconds), once at
 * least a quarter second of running has been seen; else 0. */
int speed_meter_get(double *mhz, double *secs);

#endif
