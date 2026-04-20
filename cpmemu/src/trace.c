#include "trace.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

FILE *trace_fp = NULL;

int trace_open(const char *path) {
    trace_fp = fopen(path, "w");
    if (!trace_fp) {
        fprintf(stderr, "trace_open: cannot open '%s'\n", path);
        return 1;
    }
    atexit(trace_close);
    return 0;
}

void trace_close(void) {
    if (trace_fp) {
        fflush(trace_fp);
        fclose(trace_fp);
        trace_fp = NULL;
    }
}

void trace_printf(const char *fmt, ...) {
    if (!trace_fp) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(trace_fp, fmt, ap);
    va_end(ap);
    fputc('\n', trace_fp);
    fflush(trace_fp);
}
