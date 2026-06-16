/* fif_http.h — minimal HTTP control API for cpmfifd (Path B / F9).
 *
 * Mirrors the control endpoints of fifDirSrv 0.2.0's web UI (web_ui.py),
 * minus the HTML dashboard: /reload /save /mount/{d} /unmount/{d} /timing
 * /files /loglevel /guide. Returns plain-text bodies (programmatic clients
 * want the side effect + 200, not htmx HTML). LOCAL USE ONLY (see README.md).
 */

#ifndef FIFC_FIF_HTTP_H
#define FIFC_FIF_HTTP_H

#include <winsock2.h>

#include "fif_disk.h"

/* Read one HTTP request from hc, route it, and send the response. The caller
 * accepts and closes hc. diskmap_path backs /save and /reload; *verbose is
 * read/written by /loglevel. */
void fif_http_handle(SOCKET hc, fif_drivemap_t *dm,
                     const char *diskmap_path, int *verbose);

#endif /* FIFC_FIF_HTTP_H */
