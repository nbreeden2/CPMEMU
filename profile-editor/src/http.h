#ifndef PE_HTTP_H
#define PE_HTTP_H

#include <stddef.h>

/* A minimal HTTP/1.1 server for profile-editor: one connection at a time,
 * Connection: close, bound to 127.0.0.1 only. */

typedef struct {
    char   method[8];
    char   path[512];       /* without the query string            */
    char   query[1024];     /* after '?', raw                      */
    char   host[128];
    char   origin[128];
    char   ctype[128];
    char  *body;            /* NUL-terminated; NULL if none        */
    size_t body_len;
} http_req_t;

typedef struct {
    int         status;
    const char *ctype;
    char       *body;       /* malloc'd unless `static_body`       */
    size_t      len;
    int         static_body;
} http_resp_t;

typedef void (*http_handler_t)(const http_req_t *req, http_resp_t *resp);

/* Bind 127.0.0.1:port. Returns 0, or -1 (message printed). */
int  http_listen(int port);
/* Serve forever (or until the process ends). */
void http_serve(http_handler_t handler);

/* Query parameter `name`, %-decoded into buf. Returns 1 if present. */
int  http_query(const http_req_t *req, const char *name, char *buf, size_t len);

/* Set a JSON response (takes ownership of body) / a plain error. */
void http_json(http_resp_t *r, int status, char *body);
void http_error(http_resp_t *r, int status, const char *msg);

#endif
