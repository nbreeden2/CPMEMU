/* fif_wire.h — FIF socket wire protocol (base64 + CRC16 framing) + dispatch.
 *
 * Ported from fifDirSrv 0.2.0  fdc/transport/protocol.py. The frame format is
 * exactly what cpmemu's fif.c TCP client speaks, so a server built on this is
 * a drop-in for the Python fdcServer's --socket transport.
 * LOCAL USE ONLY (see README.md).
 */

#ifndef FIFC_FIF_WIRE_H
#define FIFC_FIF_WIRE_H

#include <stdint.h>
#include <stddef.h>

#include "fif_disk.h"

/* CRC16 / IBM-3740 (poly 0x1021, init 0xFFFF, no reflect, xorout 0). */
uint16_t fif_crc16(const uint8_t *data, size_t len);

/* base64. encode: out holds 4*((len+2)/3)+1 bytes incl NUL; returns enc len.
 * decode: returns decoded length, or -1 on a bad character. */
size_t fif_b64_encode(const uint8_t *in, size_t in_len, char *out);
int    fif_b64_decode(const char *in, size_t in_len, uint8_t *out);

/* Dispatch one request line (the bytes BEFORE the trailing '\n') against the
 * drive map and write a complete response line (INCLUDING its trailing '\n')
 * into out. Returns the response length. out should hold >= 300 bytes.
 * Mirrors protocol.py dispatch_request + send_command_response:
 *   '^'  -> "^\n"                          (init handshake)
 *   '&'  -> decode/CRC, parse DD, execute:
 *             IGNORED -> "@IGNORED\n"
 *             OK      -> "&" [+ base64(sector+crc) for READ] "\n"
 *             error   -> '#' <result-byte> '\n'
 *           bad frame -> "*<reason>\n"
 *   else -> '#' C4_BAD_CMD '\n'
 */
int fif_wire_dispatch(fif_drivemap_t *dm, const char *line, size_t linelen,
                      char *out, size_t outsz);

#endif /* FIFC_FIF_WIRE_H */
