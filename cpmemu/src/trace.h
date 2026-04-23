#ifndef CPMEMU_TRACE_H
#define CPMEMU_TRACE_H

#include <stdio.h>

/* Simple append-only trace logger. When --trace is not supplied, all the
 * trace_* calls compile down to cheap NULL checks and do no I/O. */

extern FILE *trace_fp;

int  trace_open (const char *path);  /* 0 on success */
void trace_close(void);

/* Returns the path passed to the most recent successful trace_open, or
 * NULL if tracing isn't active. Valid until the next open/close. */
const char *trace_path(void);

/* printf-style; writes a line to the trace file with a newline appended.
 * A no-op if tracing isn't active. Flushed immediately so a crash leaves
 * the log in a readable state. */
void trace_printf(const char *fmt, ...);

#define TRACE_ON() (trace_fp != NULL)

#endif
