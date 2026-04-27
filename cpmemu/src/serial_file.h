#ifndef CPMEMU_SERIAL_FILE_H
#define CPMEMU_SERIAL_FILE_H

#include <stdint.h>
#include "serial.h"

/* File-output serial backend.
 *
 * tx() bytes are appended to the file at `path` (created if absent).
 * rx_ready() always returns 0 — there's no input from a file sink.
 * The original use case is routing CP/M's LIST device through a serial
 * channel to a local file, so PIP LST:=README.TXT writes to disk.
 *
 * Buffering: bytes are written immediately and the file pointer is
 * fflush'd after each tx(), so a print job in progress is visible to
 * other tools (tail -f, the user opening the file in an editor) and
 * isn't lost on Ctrl-C. CP/M printing is low-volume; the per-byte
 * fflush cost is trivial compared to the per-byte CPU cycles already
 * burning in the BIOS LIST routine.
 *
 * Returns a pointer valid for process lifetime (backend owns its
 * memory until shutdown closes the file). Returns NULL on alloc
 * failure or if the file can't be opened. */
serial_backend_t *serial_file_new(const char *path);

#endif
