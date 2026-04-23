#include "trace.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

FILE *trace_fp = NULL;
static char path_buf[512];
static int  path_set = 0;

int trace_open(const char *path) {
    if (trace_fp) { fflush(trace_fp); fclose(trace_fp); trace_fp = NULL; }
    trace_fp = fopen(path, "w");
    if (!trace_fp) {
        fprintf(stderr, "trace_open: cannot open '%s'\n", path);
        path_set = 0;
        path_buf[0] = 0;
        return 1;
    }
    /* Remember the path so the monitor can report it. Register the atexit
     * handler once on first successful open. */
    strncpy(path_buf, path, sizeof path_buf - 1);
    path_buf[sizeof path_buf - 1] = 0;
    if (!path_set) atexit(trace_close);
    path_set = 1;
    return 0;
}

void trace_close(void) {
    if (trace_fp) {
        fflush(trace_fp);
        fclose(trace_fp);
        trace_fp = NULL;
    }
    path_buf[0] = 0;
    path_set = 0;
}

const char *trace_path(void) {
    return path_set ? path_buf : NULL;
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
