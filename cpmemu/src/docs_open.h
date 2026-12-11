#ifndef CPMEMU_DOCS_OPEN_H
#define CPMEMU_DOCS_OPEN_H

/* The HTML copies of the manuals (packaging\md2html.py), opened in the
 * user's web browser. Shared by cpmemu's MON> DOCS / F1 and the profile
 * editor's Docs button (which compiles this file in too). */

#include <stddef.h>

/* Find the folder holding the HTML docs (the one with index.html):
 * <start>\docs\ (the package), else a docs\ or docs-html\ folder in
 * <start> or up to four folders above it (the dev tree). NULL start = the
 * folder of the running exe. Returns 1 and the folder in out, else 0. */
int docs_find(const char *start, char *out, size_t n);

/* Open file (a full path) in the default browser, at #fragment if one is
 * given (NULL or "" = the top). Goes through the browser registered for
 * http so the #fragment survives; falls back to opening the file plainly.
 * Returns 0 on success. */
int docs_open(const char *file, const char *fragment);

#endif
