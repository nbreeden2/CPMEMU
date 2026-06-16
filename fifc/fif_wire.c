/* fif_wire.c — FIF socket wire protocol + dispatch.
 *
 * Ported from fifDirSrv 0.2.0 protocol.py; CRC16/base64 cribbed from cpmemu's
 * fif.c (the proven client side). LOCAL USE ONLY (see README.md).
 */

#include "fif_wire.h"

#include <string.h>
#include <stdio.h>

/* ---- CRC16 / IBM-3740 ------------------------------------------------- */
uint16_t fif_crc16(const uint8_t *data, size_t len) {
    uint16_t c = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        c ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++)
            c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
    }
    return c;
}

/* ---- base64 ---------------------------------------------------------- */
static const char B64E[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t fif_b64_encode(const uint8_t *in, size_t in_len, char *out) {
    size_t o = 0;
    for (size_t i = 0; i < in_len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        int have = (in_len - i >= 3) ? 3 : (int)(in_len - i);
        if (have >= 2) v |= (uint32_t)in[i + 1] << 8;
        if (have >= 3) v |= (uint32_t)in[i + 2];
        out[o++] = B64E[(v >> 18) & 63];
        out[o++] = B64E[(v >> 12) & 63];
        out[o++] = have >= 2 ? B64E[(v >> 6) & 63] : '=';
        out[o++] = have >= 3 ? B64E[v & 63]        : '=';
    }
    out[o] = 0;
    return o;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int fif_b64_decode(const char *in, size_t in_len, uint8_t *out) {
    size_t o = 0;
    int chunk[4], n = 0;
    for (size_t i = 0; i < in_len; i++) {
        char c = in[i];
        if (c == '=' || c == 0) break;
        int v = b64_val(c);
        if (v < 0) {
            if (c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
            return -1;
        }
        chunk[n++] = v;
        if (n == 4) {
            out[o++] = (uint8_t)((chunk[0] << 2) | (chunk[1] >> 4));
            out[o++] = (uint8_t)((chunk[1] << 4) | (chunk[2] >> 2));
            out[o++] = (uint8_t)((chunk[2] << 6) | chunk[3]);
            n = 0;
        }
    }
    if (n >= 2) out[o++] = (uint8_t)((chunk[0] << 2) | (chunk[1] >> 4));
    if (n >= 3) out[o++] = (uint8_t)((chunk[1] << 4) | (chunk[2] >> 2));
    return (int)o;
}

/* ---- dispatch -------------------------------------------------------- */

#define CMD_WRITE 0x1
#define CMD_READ  0x2

static int reply_literal(char *out, const char *s) {
    size_t n = strlen(s);
    memcpy(out, s, n);
    return (int)n;
}

int fif_wire_dispatch(fif_drivemap_t *dm, const char *line, size_t linelen,
                      char *out, size_t outsz) {
    (void)outsz;
    if (linelen < 1) return reply_literal(out, "*EMPTY\n");

    char type = line[0];

    if (type == '^')                       /* init handshake */
        return reply_literal(out, "^\n");

    if (type != '&') {                     /* unknown frame type */
        out[0] = '#'; out[1] = (char)FIF_C4_BAD_CMD; out[2] = '\n';
        return 3;
    }

    /* '&' command frame: base64(payload + CRC16). */
    uint8_t dec[256];
    int dlen = fif_b64_decode(line + 1, linelen - 1, dec);
    if (dlen < 2)                       return reply_literal(out, "*BADB64\n");
    if (fif_crc16(dec, (size_t)dlen) != 0) return reply_literal(out, "*CRCBAD\n");

    int plen = dlen - 2;                   /* strip trailing CRC */
    if (plen < 7) {                        /* malformed DD */
        out[0] = '#'; out[1] = (char)FIF_C4_BAD_CMD; out[2] = '\n';
        return 3;
    }

    int      cmd  = dec[0] >> 4;
    int      unit = dec[0] & 0x0F;
    fif_command_t c = {
        .unit = unit, .cmd = cmd,
        .track = dec[3], .sector = dec[4],
        .dma_addr = (uint16_t)(dec[5] | ((uint16_t)dec[6] << 8)),
        .data = NULL, .data_len = 0,
    };
    if (cmd == CMD_WRITE && plen >= 7 + FIF_SEC_SZ) {
        c.data = dec + 7;
        c.data_len = FIF_SEC_SZ;
    }

    uint8_t resp[FIF_SEC_SZ];
    int rlen = 0, ou = 0;
    fif_result_t r = fif_execute_command(dm, &c, resp, &rlen, &ou);

    if (r == FIF_IGNORED)
        return reply_literal(out, "@IGNORED\n");

    if (r == FIF_OK) {
        if (rlen == FIF_SEC_SZ) {          /* READ: '&' + base64(data+crc) + '\n' */
            uint8_t msg[FIF_SEC_SZ + 2];
            memcpy(msg, resp, FIF_SEC_SZ);
            uint16_t cc = fif_crc16(resp, FIF_SEC_SZ);
            msg[FIF_SEC_SZ]     = (uint8_t)(cc >> 8);
            msg[FIF_SEC_SZ + 1] = (uint8_t)cc;
            out[0] = '&';
            size_t el = fif_b64_encode(msg, sizeof msg, out + 1);
            out[1 + el] = '\n';
            return (int)(1 + el + 1);
        }
        return reply_literal(out, "&\n"); /* WRITE OK, no data */
    }

    /* error: '#' <result byte> '\n' */
    out[0] = '#'; out[1] = (char)r; out[2] = '\n';
    return 3;
}
