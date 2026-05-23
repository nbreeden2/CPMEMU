/* netsrv.h shim. Z80pack's net-server abstraction; the vendored
 * TU-ART code calls net_device_send() exactly once (in the LPT
 * write path to mirror printer output to a connected client).
 *
 * Phase C1: stub the call as a no-op so the .c compiles. Phase C2+
 * will wire it through our serial backend if a printer-like
 * Cromemco usage actually fires this path. */

#ifndef CPMEMU_CROMEMCO_TUART_NETSRV_H
#define CPMEMU_CROMEMCO_TUART_NETSRV_H

/* Device IDs the upstream code passes. We only see DEV_LPT in
 * cromemco-tu-art.c; other DEV_* values exist in upstream code we
 * don't pull in. */
#define DEV_LPT 0

/* No-op send. Real implementation would forward bytes to a
 * configured backend. */
static inline void net_device_send(int dev, char *buf, int len) {
    (void)dev; (void)buf; (void)len;
}

#endif
