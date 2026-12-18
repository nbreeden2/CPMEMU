/* bglog.c - background messages: logs\cpmemu.log plus a console that
 * keeps the MON> prompt on the last line. See bglog.h. */

#include "bglog.h"
#include "config.h"
#include "monitor.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

static FILE *g_log;
static int   g_live;
static int   g_unseen;

int bglog_path(const char *name, char *buf, unsigned n) {
    char exe[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, exe, sizeof exe);
    if (len == 0 || len >= sizeof exe) return 1;
    char *sep = NULL;
    for (char *p = exe; *p; p++) if (*p == '\\' || *p == '/') sep = p;
    if (!sep) return 1;
    sep[1] = 0;
    int w = snprintf(buf, n, "%slogs" PLAT_SEP_S "%s.log", exe, name);
    return (w < 0 || (unsigned)w >= n) ? 1 : 0;
}

void bglog_open(const char *config_path) {
    char path[MAX_PATH];
    if (bglog_path("cpmemu", path, sizeof path) != 0) return;
    char dir[MAX_PATH];
    snprintf(dir, sizeof dir, "%s", path);
    char *sep = strrchr(dir, PLAT_SEP);
    if (sep) { *sep = 0; CreateDirectoryA(dir, NULL); }
    g_log = fopen(path, "w");
    if (!g_log) return;

    time_t t = time(NULL);
    struct tm tm;
    localtime_s(&tm, &t);
    fprintf(g_log, "cpmemu %s log, started %04d-%02d-%02d %02d:%02d:%02d\n",
            CPMEMU_VERSION, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
            tm.tm_hour, tm.tm_min, tm.tm_sec);
    fprintf(g_log, "config: %s\n", config_path ? config_path : "(none)");
    fflush(g_log);
}

void bglog_go_live(void) { g_live = 1; }

int bglog_take_unseen(void) {
    int n = g_unseen;
    g_unseen = 0;
    return n;
}

static void bglog_v(int info, const char *fmt, va_list ap) {
    char msg[512];
    vsnprintf(msg, sizeof msg, fmt, ap);
    size_t n = strlen(msg);
    while (n && (msg[n - 1] == '\n' || msg[n - 1] == '\r')) msg[--n] = 0;

    if (g_log) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(g_log, "%02u:%02u:%02u  %s\n", st.wHour, st.wMinute,
                st.wSecond, msg);
        fflush(g_log);
    }

    if (!g_live) {
        fprintf(stderr, "%s\n", msg);
    } else if (!info && !monitor_show_message(msg)) {
        g_unseen++;
    }
}

void bglog(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    bglog_v(0, fmt, ap);
    va_end(ap);
}

void bglog_info(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    bglog_v(1, fmt, ap);
    va_end(ap);
}
