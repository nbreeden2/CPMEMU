#include "serial_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"

/* File-output serial backend — see serial_file.h.
 *
 * Opens `path` in append-binary mode at construction; closes on
 * shutdown. There is no read path: rx_ready() always returns 0 and
 * rx() is unreachable in normal operation (the SIO chip never reads
 * a "rx-ready" channel). */

typedef struct {
    serial_backend_t base;
    char             name_buf[256];   /* "file:..." */
    char            *path;
    FILE            *fp;
} sf_t;

static int sf_rx_ready(serial_backend_t *b) { (void)b; return 0; }

static uint8_t sf_rx(serial_backend_t *b) {
    /* Should never be called — rx_ready always 0. Return a benign
     * value if the SIO chip ever does read from us anyway. */
    (void)b;
    return 0xFF;
}

static void sf_tx(serial_backend_t *b, uint8_t v) {
    sf_t *s = (sf_t *)b;
    if (!s->fp) return;
    fputc((int)v, s->fp);
    /* Per-byte flush: CP/M printing is low-volume, the cost is
     * negligible, and it makes a print-in-progress visible to other
     * tools (tail -f, an editor refresh) and crash-safe. */
    fflush(s->fp);
}

static void sf_shutdown(serial_backend_t *b) {
    sf_t *s = (sf_t *)b;
    if (s->fp) {
        fclose(s->fp);
        s->fp = NULL;
    }
}

serial_backend_t *serial_file_new(const char *path) {
    if (!path || !*path) return NULL;

    sf_t *s = (sf_t *)calloc(1, sizeof *s);
    if (!s) return NULL;

    s->path = _strdup(path);
    if (!s->path) { free(s); return NULL; }

    /* "ab" — append, binary. CP/M LST output is a byte stream; line
     * endings are whatever the BIOS / app sent (typically CR LF for
     * console-style output, raw bytes for graphics dump targets like
     * Tek hardcopy). Letting Windows translate \n→\r\n would corrupt
     * binary print data. */
    s->fp = fopen(path, "ab");
    if (!s->fp) {
        fprintf(stderr, "serial_file: cannot open '%s' for append\n", path);
        free(s->path);
        free(s);
        return NULL;
    }

    snprintf(s->name_buf, sizeof s->name_buf, "file:%s", path);

    s->base.name     = s->name_buf;
    s->base.rx_ready = sf_rx_ready;
    s->base.rx       = sf_rx;
    s->base.tx       = sf_tx;
    s->base.shutdown = sf_shutdown;
    /* reset / tick: NULL — file output has no transport state to
     * cycle. A CPU reset shouldn't truncate the print spool. */

    fprintf(stderr, "serial_file: appending to %s\n", path);
    return &s->base;
}
