/* docs_open.c - find the HTML manuals and open one in the browser.
 * See docs_open.h. */

#include "docs_open.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>

#ifndef ASSOCF_IS_PROTOCOL
#define ASSOCF_IS_PROTOCOL 0x00001000
#endif

static int is_file(const char *p) {
    DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

int docs_find(const char *start, char *out, size_t n) {
    char dir[MAX_PATH], probe[MAX_PATH + 32];
    if (start && *start) {
        snprintf(dir, sizeof dir, "%s", start);
    } else {
        if (!GetModuleFileNameA(NULL, dir, sizeof dir)) return 0;
        char *s = strrchr(dir, '\\');
        if (s) *s = 0;
    }
    size_t L = strlen(dir);
    while (L > 3 && (dir[L - 1] == '\\' || dir[L - 1] == '/')) dir[--L] = 0;

    static const char *const names[] = { "docs", "docs-html" };
    for (int up = 0; up <= 4; up++) {
        for (int i = 0; i < 2; i++) {
            snprintf(probe, sizeof probe, "%s\\%s\\index.html", dir, names[i]);
            if (is_file(probe)) {
                snprintf(out, n, "%s\\%s", dir, names[i]);
                return 1;
            }
        }
        char *s = strrchr(dir, '\\');
        if (!s || s == dir + 2) break;                   /* reached the drive root */
        *s = 0;
    }
    return 0;
}

/* file:///D:/path/to/x.html with anything outside [A-Za-z0-9/._~:-]
 * percent-encoded (spaces, '#', '%', '"', non-ASCII). */
static void file_url(const char *path, const char *frag, char *out, size_t n) {
    size_t o = (size_t)snprintf(out, n, "file:///");
    for (const unsigned char *p = (const unsigned char *)path; *p && o + 4 < n; p++) {
        unsigned char c = *p == '\\' ? '/' : *p;
        if (isalnum(c) || strchr("/._~:-", c)) out[o++] = (char)c;
        else o += (size_t)snprintf(out + o, n - o, "%%%02X", c);
    }
    out[o] = 0;
    if (frag && *frag && o + 2 < n) snprintf(out + o, n - o, "#%s", frag);
}

int docs_open(const char *file, const char *fragment) {
    if (!is_file(file)) return -1;
    char url[MAX_PATH * 3 + 128];
    file_url(file, fragment, url, sizeof url);
    if (getenv("CPMEMU_DOCS_NOOPEN")) return 0;          /* tests: no browser */

    /* Opening the .html through its file association drops the #fragment
     * in most browsers, so start the http browser with the URL instead. */
    char cmd[2048];
    DWORD len = sizeof cmd;
    if (SUCCEEDED(AssocQueryStringA(ASSOCF_IS_PROTOCOL | ASSOCF_NOTRUNCATE, ASSOCSTR_COMMAND,
                                    "http", "open", cmd, &len))) {
        char line[4096];
        char *pct = strstr(cmd, "%1");
        if (pct) snprintf(line, sizeof line, "%.*s%s%s", (int)(pct - cmd), cmd, url, pct + 2);
        else     snprintf(line, sizeof line, "%s \"%s\"", cmd, url);
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof si);
        si.cb = sizeof si;
        if (CreateProcessA(NULL, line, NULL, NULL, FALSE, DETACHED_PROCESS, NULL, NULL, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return 0;
        }
    }
    /* No http browser to be found: open the file itself (top of page). */
    return (INT_PTR)ShellExecuteA(NULL, "open", file, NULL, NULL, SW_SHOWNORMAL) > 32 ? 0 : -1;
}
