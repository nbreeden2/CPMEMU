#ifndef PE_API_H
#define PE_API_H

#include "http.h"

/* Set up: the cpmemu.exe to run, the profiles folder, the port (for the
 * Host/Origin checks). Runs cpmemu --dump-schema once; returns -1 (with a
 * message printed) if that fails. */
int  api_init(const char *cpmemu_exe, const char *profiles_dir, int port);

/* The HTTP handler: /api/... endpoints and the embedded UI files. */
void api_handle(const http_req_t *req, http_resp_t *resp);

/* --roundtrip: load + serialize every .cnf in dir; 0 if all byte-identical. */
int  api_roundtrip(const char *dir);

#endif
