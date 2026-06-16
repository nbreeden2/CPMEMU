/* fif_http.c — minimal HTTP control API for cpmfifd (Path B / F9).
 *
 * Endpoints mirror fifDirSrv 0.2.0 web_ui.py (control side effects only).
 * LOCAL USE ONLY (see README.md).
 */

#include "fif_http.h"
#include "fif_diskmap.h"

#include <ws2tcpip.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>          /* _findfirst (for /files) */
#include <sys/stat.h>
#include "fif_os.h"      /* S_ISDIR/S_ISREG */

/* ---- tiny helpers ---------------------------------------------------- */

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(const char *src, char *dst, size_t dstsz) {
    size_t o = 0;
    for (size_t i = 0; src[i] && o < dstsz - 1; i++) {
        if (src[i] == '%' && hexv(src[i+1]) >= 0 && hexv(src[i+2]) >= 0) {
            dst[o++] = (char)((hexv(src[i+1]) << 4) | hexv(src[i+2]));
            i += 2;
        } else if (src[i] == '+') {
            dst[o++] = ' ';
        } else {
            dst[o++] = src[i];
        }
    }
    dst[o] = '\0';
}

/* Pull key=value from a query/form string into out (URL-decoded). 1 if found. */
static int param_get(const char *q, const char *key, char *out, size_t outsz) {
    size_t klen = strlen(key);
    const char *p = q;
    while (p && *p) {
        const char *amp = strchr(p, '&');
        const char *eq  = strchr(p, '=');
        if (eq && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
            const char *vstart = eq + 1;
            const char *vend = amp ? amp : (q + strlen(q));
            char raw[512];
            size_t vl = (size_t)(vend - vstart);
            if (vl >= sizeof raw) vl = sizeof raw - 1;
            memcpy(raw, vstart, vl); raw[vl] = '\0';
            url_decode(raw, out, outsz);
            return 1;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static void send_resp(SOCKET hc, const char *status, const char *ctype,
                      const char *body) {
    char hdr[256];
    int blen = (int)strlen(body);
    int hl = snprintf(hdr, sizeof hdr,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
        "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
        status, ctype, blen);
    send(hc, hdr, hl, 0);
    if (blen) send(hc, body, blen, 0);
}

/* ---- /files: list .dsk/.hdd files + directories in CWD as a JSON array -- */
static void route_files(SOCKET hc) {
    char body[4096];
    size_t o = 0;
    o += (size_t)snprintf(body + o, sizeof body - o, "[");
    int first = 1;

    struct _finddata_t fd;
    intptr_t h = _findfirst("*", &fd);
    if (h != -1) {
        do {
            if (strcmp(fd.name, ".") == 0 || strcmp(fd.name, "..") == 0) continue;
            int isdir = (fd.attrib & _A_SUBDIR) != 0;
            int isimg = 0;
            const char *dot = strrchr(fd.name, '.');
            if (dot && (!_stricmp(dot, ".dsk") || !_stricmp(dot, ".hdd"))) isimg = 1;
            if (!isdir && !isimg) continue;
            if (fd.name[0] == '.') continue;
            if (o > sizeof body - 300) break;
            o += (size_t)snprintf(body + o, sizeof body - o, "%s\"%s\"",
                                  first ? "" : ",", fd.name);
            first = 0;
        } while (_findnext(h, &fd) == 0);
        _findclose(h);
    }
    snprintf(body + o, sizeof body - o, "]");
    send_resp(hc, "200 OK", "application/json", body);
}

/* ---- request handling ------------------------------------------------ */

void fif_http_handle(SOCKET hc, fif_drivemap_t *dm,
                     const char *diskmap_path, int *verbose) {
    char req[2048];
    int total = 0;
    /* read until end of headers (\r\n\r\n) or buffer full */
    while (total < (int)sizeof req - 1) {
        int n = recv(hc, req + total, (int)sizeof req - 1 - total, 0);
        if (n <= 0) break;
        total += n;
        req[total] = '\0';
        if (strstr(req, "\r\n\r\n")) break;
    }
    if (total <= 0) return;
    req[total] = '\0';

    /* parse "METHOD SP PATH SP HTTP/.." */
    char method[8] = {0}, path[1024] = {0};
    if (sscanf(req, "%7s %1023s", method, path) != 2) {
        send_resp(hc, "400 Bad Request", "text/plain", "bad request\n");
        return;
    }

    /* split path / query */
    char query[1024] = {0};
    char *q = strchr(path, '?');
    if (q) { *q = '\0'; snprintf(query, sizeof query, "%s", q + 1); }

    int is_post = (strcmp(method, "POST") == 0);
    char msg[256];

    if (strcmp(path, "/reload") == 0 && is_post) {
        int n = fif_drivemap_reload(dm, diskmap_path);
        snprintf(msg, sizeof msg, "Diskmap reloaded (%d drive%s)\n",
                 n < 0 ? 0 : n, (n == 1) ? "" : "s");
        send_resp(hc, "200 OK", "text/plain", msg);

    } else if (strcmp(path, "/save") == 0 && is_post) {
        int rc = fif_drivemap_save(dm, diskmap_path);
        send_resp(hc, rc == 0 ? "200 OK" : "500 Internal Server Error",
                  "text/plain", rc == 0 ? "Diskmap saved\n" : "save failed\n");

    } else if (strcmp(path, "/timing") == 0 && is_post) {
        /* disk-timing simulation was dropped for the embedded core: accept + no-op */
        send_resp(hc, "200 OK", "text/plain", "timing ignored (no timer)\n");

    } else if (strncmp(path, "/mount/", 7) == 0 && is_post) {
        char drive = path[7];
        int unit = fif_drive_letter_unit(drive);
        char mpath[600] = {0};
        param_get(query, "path", mpath, sizeof mpath);
        if (unit == 0 || mpath[0] == '\0') {
            send_resp(hc, "400 Bad Request", "text/plain", "need drive + path\n");
        } else {
            struct stat st;
            fif_result_t r = FIF_A1_NOT_READY;
            if (stat(mpath, &st) == 0) {
                if (S_ISDIR(st.st_mode))      r = fif_mount_dir(dm, unit, mpath, 0);
                else if (S_ISREG(st.st_mode)) r = fif_mount_image(dm, unit, mpath, 0);
            }
            snprintf(msg, sizeof msg, "%s %c = %s\n",
                     r == FIF_OK ? "mounted" : "mount FAILED", drive, mpath);
            send_resp(hc, r == FIF_OK ? "200 OK" : "400 Bad Request", "text/plain", msg);
        }

    } else if (strncmp(path, "/unmount/", 9) == 0 && is_post) {
        char drive = path[9];
        int unit = fif_drive_letter_unit(drive);
        fif_drive_t *d = unit ? fif_drivemap_unit(dm, unit) : NULL;
        if (d) { fif_drive_unmount(d); snprintf(msg, sizeof msg, "unmounted %c\n", drive); }
        else   { snprintf(msg, sizeof msg, "no such drive %c\n", drive); }
        send_resp(hc, "200 OK", "text/plain", msg);

    } else if (strcmp(path, "/files") == 0) {
        route_files(hc);

    } else if (strcmp(path, "/loglevel") == 0) {
        char lvl[16] = {0};
        if (param_get(query, "level", lvl, sizeof lvl) ||
            param_get(query, "v", lvl, sizeof lvl)) {
            *verbose = (lvl[0] && lvl[0] != '0' && _stricmp(lvl, "off") && _stricmp(lvl, "false"));
        }
        snprintf(msg, sizeof msg, "loglevel: verbose=%d\n", *verbose);
        send_resp(hc, "200 OK", "text/plain", msg);

    } else if (strcmp(path, "/guide") == 0) {
        send_resp(hc, "200 OK", "text/plain",
            "cpmfifd - C FIF disk server (local-use-only)\n"
            "Control API:\n"
            "  POST /reload            re-scan host files into CP/M\n"
            "  POST /save              persist diskmap.json\n"
            "  POST /mount/<D>?path=P  mount drive D (dir or .dsk/.hdd)\n"
            "  POST /unmount/<D>       unmount drive D\n"
            "  POST /timing            (no-op; no timer in this build)\n"
            "  GET  /files             list .dsk/.hdd + dirs in CWD\n"
            "  GET  /loglevel?level=N  set server verbosity\n");

    } else if (strcmp(path, "/") == 0) {
        send_resp(hc, "200 OK", "text/plain", "cpmfifd OK - see /guide\n");

    } else {
        send_resp(hc, "404 Not Found", "text/plain", "not found\n");
    }
}
