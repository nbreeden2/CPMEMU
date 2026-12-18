/* http.c - minimal loopback HTTP/1.1 server (see http.h). */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"

#include "http.h"
#include "json.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_HEADER  (64 * 1024)
#define MAX_BODY    (4 * 1024 * 1024)

static SOCKET g_listen = INVALID_SOCKET;

int http_listen(int port) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "profile-editor: WSAStartup failed\n");
        return -1;
    }
    g_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listen == INVALID_SOCKET) return -1;
    /* Exclusive: a second editor (or anything else) on the port is an error,
     * not a silent share. */
    BOOL one = TRUE;
#ifdef SO_EXCLUSIVEADDRUSE
    setsockopt(g_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&one, sizeof one);
#else
    /* Linux: lets a restarted editor listen while the last run's
     * connections sit in TIME_WAIT; a second live listener still fails. */
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof one);
#endif
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(g_listen, (struct sockaddr *)&a, sizeof a) != 0 || listen(g_listen, 8) != 0) {
        fprintf(stderr, "profile-editor: cannot listen on 127.0.0.1:%d "
                "(is another editor running?)\n", port);
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        return -1;
    }
    return 0;
}

static void header_value(const char *hdrs, const char *name, char *out, size_t len) {
    out[0] = 0;
    size_t nl = strlen(name);
    for (const char *p = hdrs; *p; ) {
        const char *e = strstr(p, "\r\n");
        if (!e) break;
        if ((size_t)(e - p) > nl && _strnicmp(p, name, nl) == 0 && p[nl] == ':') {
            const char *v = p + nl + 1;
            while (v < e && (*v == ' ' || *v == '\t')) v++;
            size_t n = (size_t)(e - v);
            if (n >= len) n = len - 1;
            memcpy(out, v, n);
            out[n] = 0;
            return;
        }
        p = e + 2;
    }
}

static const char *reason(int s) {
    switch (s) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 422: return "Unprocessable Entity";
    default:  return "Internal Server Error";
    }
}

static void send_all(SOCKET s, const char *p, size_t n) {
    while (n > 0) {
        int k = send(s, p, n > 65536 ? 65536 : (int)n, 0);
        if (k <= 0) return;
        p += k;
        n -= (size_t)k;
    }
}

static void serve_one(SOCKET c, http_handler_t handler) {
    DWORD tmo = 5000;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tmo, sizeof tmo);

    char *buf = (char *)malloc(MAX_HEADER + 1);
    if (!buf) return;
    size_t got = 0;
    char *hend = NULL;
    while (got < MAX_HEADER) {
        int k = recv(c, buf + got, (int)(MAX_HEADER - got), 0);
        if (k <= 0) { free(buf); return; }
        got += (size_t)k;
        buf[got] = 0;
        if ((hend = strstr(buf, "\r\n\r\n")) != NULL) break;
    }
    http_resp_t r = { 0 };
    if (!hend) { free(buf); return; }

    http_req_t q;
    memset(&q, 0, sizeof q);
    char target[1600] = "";
    sscanf(buf, "%7s %1599s", q.method, target);
    char *qm = strchr(target, '?');
    if (qm) { *qm = 0; snprintf(q.query, sizeof q.query, "%s", qm + 1); }
    snprintf(q.path, sizeof q.path, "%s", target);

    *hend = 0;
    const char *hdrs = strstr(buf, "\r\n");
    char cl[32];
    hdrs = hdrs ? hdrs + 2 : "";
    char hcopy[MAX_HEADER + 4];
    snprintf(hcopy, sizeof hcopy, "%s\r\n", hdrs);
    header_value(hcopy, "Host", q.host, sizeof q.host);
    header_value(hcopy, "Origin", q.origin, sizeof q.origin);
    header_value(hcopy, "Content-Type", q.ctype, sizeof q.ctype);
    header_value(hcopy, "Content-Length", cl, sizeof cl);

    size_t blen = (size_t)strtoul(cl, NULL, 10);
    if (blen > MAX_BODY) {
        http_error(&r, 413, "request body too large");
    } else {
        q.body = (char *)malloc(blen + 1);
        if (!q.body) { free(buf); return; }
        size_t have = got - (size_t)(hend + 4 - buf);
        if (have > blen) have = blen;
        memcpy(q.body, hend + 4, have);
        while (have < blen) {
            int k = recv(c, q.body + have, (int)(blen - have), 0);
            if (k <= 0) break;
            have += (size_t)k;
        }
        q.body[have] = 0;
        q.body_len = have;
        handler(&q, &r);
    }

    char head[512];
    int hn = snprintf(head, sizeof head,
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
        "Connection: close\r\n\r\n",
        r.status, reason(r.status), r.ctype ? r.ctype : "text/plain", r.len);
    send_all(c, head, (size_t)hn);
    if (strcmp(q.method, "HEAD") != 0 && r.len) send_all(c, r.body, r.len);
    if (!r.static_body) free(r.body);
    free(q.body);
    free(buf);
}

void http_serve(http_handler_t handler) {
    for (;;) {
        SOCKET c = accept(g_listen, NULL, NULL);
        if (c == INVALID_SOCKET) continue;
        serve_one(c, handler);
        shutdown(c, SD_SEND);
        closesocket(c);
    }
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

int http_query(const http_req_t *req, const char *name, char *buf, size_t len) {
    size_t nl = strlen(name);
    for (const char *p = req->query; *p; ) {
        const char *e = strchr(p, '&');
        if (!e) e = p + strlen(p);
        if ((size_t)(e - p) > nl && strncmp(p, name, nl) == 0 && p[nl] == '=') {
            size_t o = 0;
            for (const char *v = p + nl + 1; v < e && o + 1 < len; v++) {
                if (*v == '+') buf[o++] = ' ';
                else if (*v == '%' && v + 2 < e + 0 && hexv(v[1]) >= 0 && hexv(v[2]) >= 0) {
                    buf[o++] = (char)(hexv(v[1]) * 16 + hexv(v[2]));
                    v += 2;
                } else buf[o++] = *v;
            }
            buf[o] = 0;
            return 1;
        }
        p = *e ? e + 1 : e;
    }
    return 0;
}

void http_json(http_resp_t *r, int status, char *body) {
    r->status = status;
    r->ctype = "application/json";
    r->body = body;
    r->len = strlen(body);
    r->static_body = 0;
}

void http_error(http_resp_t *r, int status, const char *msg) {
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"error\": ");
    sb_jstr(&b, msg);
    sb_puts(&b, "}");
    http_json(r, status, sb_take(&b));
}
