#ifndef CPMEMU_FIF_H
#define CPMEMU_FIF_H

#include <stdint.h>

/* FIF FDC emulation: state machine on port FDh that tunnels disk I/O through
 * fdcServer's TCP protocol. */

/* Initialize the FIF module: winsock startup + initial connect attempt.
 * Returns 0 on success (connected and handshaked) or non-zero on failure.
 * Non-fatal — emulation continues and port FDh returns 0xA1 until a later
 * lazy reconnect attempt succeeds. */
int fif_init(const char *host, int port);

/* Shut down: close socket, cleanup winsock. */
void fif_shutdown(void);

/* Port FDh dispatch. */
void    fif_port_out(uint8_t value);
uint8_t fif_port_in (void);

/* Activate the internal FIF backend: serve the drives in diskmap_path
 * in-process (no fdcServer / no socket). Returns drives mounted (>=0) or
 * -1 (no map). Defined in fif.c under -DFIF_LOCAL; the disk core lives in
 * the fifc module, which the standard build now links unconditionally. */
int fif_local_enable(const char *diskmap_path);

/* Disk timing (DISK_DISPLAY.md 9.1, FIF = internal with FIF_TIMING on):
 * fif_tick completes a timed DD once the modelled drive is done (the card's
 * tick); fif_timing_cancel drops a pending one unfinished (reset, snapshot
 * restore). Both do nothing otherwise. */
void fif_tick(void);
void fif_timing_cancel(void);

#endif
