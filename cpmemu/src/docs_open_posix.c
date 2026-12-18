/* docs_open_posix.c - find the HTML manuals and open one in the browser,
 * on Linux. Same search as docs_open_win.c; opens with xdg-open. */

#include "docs_open.h"
#include "plat.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

static int is_file(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

int docs_find(const char *start, char *out, size_t n) {
    char dir[PATH_MAX], probe[PATH_MAX + 32];
    if (start && *start) {
        snprintf(dir, sizeof dir, "%s", start);
        plat_fix_path(dir);
    } else {
        if (!GetModuleFileNameA(NULL, dir, sizeof dir)) return 0;
        char *s = strrchr(dir, '/');
        if (s) *s = 0;
    }
    size_t L = strlen(dir);
    while (L > 1 && dir[L - 1] == '/') dir[--L] = 0;

    static const char *const names[] = { "docs", "docs-html" };
    for (int up = 0; up <= 4; up++) {
        for (int i = 0; i < 2; i++) {
            snprintf(probe, sizeof probe, "%s/%s/index.html", dir, names[i]);
            if (is_file(probe)) {
                snprintf(out, n, "%s/%s", dir, names[i]);
                return 1;
            }
        }
        char *s = strrchr(dir, '/');
        if (!s || s == dir) break;                       /* reached / */
        *s = 0;
    }
    return 0;
}

/* file:///path/to/x.html with anything outside [A-Za-z0-9/._~:-]
 * percent-encoded. */
static void file_url(const char *path, const char *frag, char *out, size_t n) {
    size_t o = (size_t)snprintf(out, n, "file://");
    for (const unsigned char *p = (const unsigned char *)path; *p && o + 4 < n; p++) {
        unsigned char c = *p;
        if (isalnum(c) || strchr("/._~:-", c)) out[o++] = (char)c;
        else o += (size_t)snprintf(out + o, n - o, "%%%02X", c);
    }
    out[o] = 0;
    if (frag && *frag && o + 2 < n) snprintf(out + o, n - o, "#%s", frag);
}

int docs_open(const char *file, const char *fragment) {
    if (!is_file(file)) return -1;
    char url[PATH_MAX * 3 + 128];
    file_url(file, fragment, url, sizeof url);
    if (getenv("CPMEMU_DOCS_NOOPEN")) return 0;          /* tests: no browser */

    /* Detached: the child forks again and exits, so the browser is not
     * cpmemu's child and leaves no zombie. Its output goes to /dev/null so
     * browser chatter doesn't land on the CP/M console. */
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (fork() == 0) {
            int null = open("/dev/null", O_RDWR);
            if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
            plat_close_inherited_fds(-1);
            setsid();
            execlp("xdg-open", "xdg-open", url, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    int st;
    waitpid(pid, &st, 0);
    return 0;
}
