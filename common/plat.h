/* plat.h - the platform differences CPMEMU's C code needs (LINUX_PORT.md
 * section 5).
 *
 * The code was written against Win32 and Winsock. Rather than rename
 * hundreds of calls, this header gives Linux the same names with POSIX
 * meanings: SOCKET, closesocket, WSAGetLastError, ioctlsocket(FIONBIO),
 * GetTickCount, QueryPerformanceCounter, Sleep, _stricmp, MAX_PATH,
 * GetModuleFileNameA, _findfirst and the rest below. Only what the code
 * uses is here; each is a one-for-one equivalent.
 *
 * On Windows this header defines only the PLAT_ names; a file includes its
 * own Windows headers inside #ifdef _WIN32 (windows.h is not pulled into
 * files that never had it: its IN/OUT/near/far macros would clash).
 *
 * Things with no one-for-one equivalent (the console, serial ports, MIDI,
 * starting programs, opening a browser) live in *_win.c / *_posix.c file
 * pairs instead.
 */
#ifndef CPMEMU_PLAT_H
#define CPMEMU_PLAT_H

#ifdef _WIN32

#define PLAT_EXE   ".exe"
/* select()'s first argument: Winsock ignores it; POSIX needs the highest
 * descriptor in the sets + 1. */
#define PLAT_NFDS(s) 0
#define PLAT_SEP   '\\'
#define PLAT_SEP_S "\\"
/* Paths in profiles may use / or \ ; Windows takes either. */
static __inline void plat_fix_path(char *p) { (void)p; }

#else  /* ---------------------------------------------------- POSIX --- */

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <limits.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <dirent.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>

#define PLAT_EXE   ""
#define PLAT_NFDS(s) ((int)(s) + 1)
#define PLAT_SEP   '/'
#define PLAT_SEP_S "/"
/* A profile written on Windows says ..\rom\x.hex ; Linux needs / . */
static inline void plat_fix_path(char *p) {
    for (; p && *p; p++) if (*p == '\\') *p = '/';
}
/* In a forked child, just before exec: close every descriptor above
 * stderr except `keep` (-1 for none), so the started program doesn't hold
 * cpmemu's listening ports open after cpmemu exits (Windows gets this from
 * the handle list). */
static inline void plat_close_inherited_fds(int keep) {
    long max = sysconf(_SC_OPEN_MAX);
    if (max < 0 || max > 65536) max = 65536;
    for (int fd = 3; fd < (int)max; fd++) if (fd != keep) close(fd);
}

/* ---- Win32 types ---- */
typedef unsigned long  DWORD;     /* 64-bit here: tick counts never wrap */
typedef uint16_t       WORD;
typedef uint8_t        BYTE;
typedef int            BOOL;
typedef unsigned int   UINT;
typedef void          *HMODULE;
typedef unsigned long long ULONGLONG;
typedef long long          LONGLONG;
typedef int                LONG;      /* Win32 LONG is 32-bit */
#define InterlockedExchange(p, v) __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#ifndef TRUE
#define TRUE  1
#define FALSE 0
#endif
#define MAX_PATH PATH_MAX

/* ---- Winsock ---- */
typedef int SOCKET;
#define INVALID_SOCKET  (-1)
#define SOCKET_ERROR    (-1)
#define WSAEWOULDBLOCK  EWOULDBLOCK
#define WSAEINTR        EINTR
#define WSAECONNRESET   ECONNRESET
#define WSAECONNREFUSED ECONNREFUSED
#define MAKEWORD(a, b)  ((WORD)(((BYTE)(a)) | (((WORD)((BYTE)(b))) << 8)))
typedef struct { int unused; } WSADATA;

static inline int WSAStartup(WORD v, WSADATA *d) {
    (void)v; (void)d;
    signal(SIGPIPE, SIG_IGN);   /* a send to a closed peer: error, not death */
    return 0;
}
static inline int WSACleanup(void) { return 0; }
/* A non-blocking connect() reports EINPROGRESS here where Winsock says
 * WSAEWOULDBLOCK; the code checks for the latter. */
static inline int WSAGetLastError(void) {
    int e = errno;
    return e == EINPROGRESS ? EWOULDBLOCK : e;
}
static inline int closesocket(SOCKET s) { return close(s); }
static inline int ioctlsocket(SOCKET s, long cmd, u_long *arg) {
    if (cmd == (long)FIONBIO) {
        int fl = fcntl(s, F_GETFL, 0);
        if (fl < 0) return -1;
        fl = *arg ? (fl | O_NONBLOCK) : (fl & ~O_NONBLOCK);
        return fcntl(s, F_SETFL, fl);
    }
    if (cmd == (long)FIONREAD) {
        int n = 0;
        if (ioctl(s, FIONREAD, &n) < 0) return -1;
        *arg = (u_long)n;
        return 0;
    }
    errno = EINVAL;
    return -1;
}

/* ---- C runtime ---- */
#define _stricmp  strcasecmp
#define _strnicmp strncasecmp
#define _access   access
#define _strdup   strdup
#define _strtoui64 strtoull
#define strtok_s  strtok_r
#define _stat     stat          /* also "struct _stat" */
#define _S_IFMT   S_IFMT
#define _S_IFDIR  S_IFDIR
#define _S_IFREG  S_IFREG
#define GetCurrentProcessId() ((DWORD)getpid())
/* MSVC's argument order: (result, time). */
static inline int localtime_s(struct tm *out, const time_t *t) {
    return localtime_r(t, out) ? 0 : errno;
}
static inline int _mkdir(const char *p) { return mkdir(p, 0777); }

/* ---- Time ---- */
typedef union {
    struct { uint32_t LowPart; int32_t HighPart; } u;
    int64_t QuadPart;
} LARGE_INTEGER;

static inline uint64_t plat_mono_ns_(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static inline BOOL QueryPerformanceCounter(LARGE_INTEGER *t) {
    t->QuadPart = (int64_t)plat_mono_ns_();
    return TRUE;
}
static inline BOOL QueryPerformanceFrequency(LARGE_INTEGER *f) {
    f->QuadPart = 1000000000ll;
    return TRUE;
}
static inline DWORD GetTickCount(void) { return (DWORD)(plat_mono_ns_() / 1000000u); }
static inline uint64_t GetTickCount64(void) { return plat_mono_ns_() / 1000000u; }
static inline void Sleep(DWORD ms) {
    struct timespec ts;
    ts.tv_sec  = (time_t)(ms / 1000);
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) { }
}

typedef struct {
    WORD wYear, wMonth, wDayOfWeek, wDay;
    WORD wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME;
static inline void GetLocalTime(SYSTEMTIME *st) {
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    st->wYear = (WORD)(tm.tm_year + 1900); st->wMonth = (WORD)(tm.tm_mon + 1);
    st->wDayOfWeek = (WORD)tm.tm_wday;     st->wDay = (WORD)tm.tm_mday;
    st->wHour = (WORD)tm.tm_hour;          st->wMinute = (WORD)tm.tm_min;
    st->wSecond = (WORD)tm.tm_sec;
    st->wMilliseconds = (WORD)(ts.tv_nsec / 1000000);
}

/* ---- Files and paths ---- */
#define GetLastError() ((DWORD)errno)
#define INVALID_FILE_ATTRIBUTES  ((DWORD)-1)
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_NORMAL    0x80

/* The running program's full path. Returns its length, 0 on failure. */
static inline DWORD GetModuleFileNameA(HMODULE m, char *buf, DWORD n) {
    (void)m;
    if (n == 0) return 0;
    ssize_t len = readlink("/proc/self/exe", buf, n - 1);
    if (len <= 0) { buf[0] = 0; return 0; }
    buf[len] = 0;
    return (DWORD)len;
}
static inline BOOL DeleteFileA(const char *p) { return unlink(p) == 0; }
static inline DWORD GetFileAttributesA(const char *p) {
    struct stat st;
    if (stat(p, &st) != 0) return INVALID_FILE_ATTRIBUTES;
    return S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
}
static inline BOOL CreateDirectoryA(const char *p, void *sa) {
    (void)sa;
    return mkdir(p, 0777) == 0;
}
/* Absolute form of a path, with "." and ".." folded away as Windows does
 * (by text only: the path need not exist). */
static inline DWORD GetFullPathNameA(const char *p, DWORD n, char *out, char **file_part) {
    char cwd[PATH_MAX], tmp[PATH_MAX * 2];
    int w;
    if (file_part) *file_part = NULL;
    if (p[0] == '/' || p[0] == '\\') w = snprintf(tmp, sizeof tmp, "%s", p);
    else if (getcwd(cwd, sizeof cwd)) w = snprintf(tmp, sizeof tmp, "%s/%s", cwd, p);
    else return 0;
    if (w < 0 || (size_t)w >= sizeof tmp) return 0;
    plat_fix_path(tmp);

    /* fold: out holds "/a/b"; each segment is appended, "." skipped,
     * ".." drops the last one. */
    size_t o = 0;
    char *seg = tmp;
    out[0] = 0;
    while (*seg) {
        while (*seg == '/') seg++;
        if (!*seg) break;
        char *end = strchr(seg, '/');
        size_t len = end ? (size_t)(end - seg) : strlen(seg);
        if (len == 1 && seg[0] == '.') {
            /* skip */
        } else if (len == 2 && seg[0] == '.' && seg[1] == '.') {
            while (o > 0 && out[o - 1] != '/') o--;
            if (o > 0) o--;                      /* the '/' before it */
            out[o] = 0;
        } else {
            if (o + 1 + len + 1 > n) return 0;
            out[o++] = '/';
            memcpy(out + o, seg, len);
            o += len;
            out[o] = 0;
        }
        seg += len;
    }
    if (o == 0) { if (n < 2) return 0; out[0] = '/'; out[1] = 0; o = 1; }
    if (p[0] && (p[strlen(p) - 1] == '/' || p[strlen(p) - 1] == '\\') &&
        o > 1 && o + 1 < n) { out[o++] = '/'; out[o] = 0; }
    return (DWORD)o;
}

/* ---- Directory listing: _findfirst on "<dir>/<pattern>" ----
 * The pattern is a folder, a separator, then a name pattern where '*'
 * matches any run of characters. Matching ignores case, as on Windows. */
#define _A_SUBDIR 0x10
struct _finddata_t {
    unsigned attrib;
    long     size;
    char     name[260];
};
typedef struct { DIR *d; char dir[PATH_MAX]; char pat[260]; } plat_find_t_;

static inline int plat_wild_(const char *p, const char *s) {
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (p[1] == '*') p++;
            if (!p[1]) return 1;
            for (; *s; s++) if (plat_wild_(p + 1, s)) return 1;
            return 0;
        }
        if (!*s) return 0;
        if (*p != '?' && tolower((unsigned char)*p) != tolower((unsigned char)*s))
            return 0;
    }
    return *s == 0;
}

static inline int plat_find_fill_(plat_find_t_ *f, struct _finddata_t *fd) {
    struct dirent *e;
    do {
        e = readdir(f->d);
        if (!e) return -1;
    } while (!plat_wild_(f->pat, e->d_name));
    char full[PATH_MAX + 260];
    struct stat st;
    snprintf(fd->name, sizeof fd->name, "%.259s", e->d_name);
    snprintf(full, sizeof full, "%s/%s", f->dir, e->d_name);
    fd->attrib = 0;
    fd->size   = 0;
    if (stat(full, &st) == 0) {
        if (S_ISDIR(st.st_mode)) fd->attrib = _A_SUBDIR;
        fd->size = (long)st.st_size;
    }
    return 0;
}
static inline intptr_t _findfirst(const char *pattern, struct _finddata_t *fd) {
    plat_find_t_ *f = (plat_find_t_ *)calloc(1, sizeof *f);
    if (!f) return -1;
    snprintf(f->dir, sizeof f->dir, "%s", pattern);
    plat_fix_path(f->dir);
    char *slash = strrchr(f->dir, '/');
    if (slash) {
        snprintf(f->pat, sizeof f->pat, "%s", slash + 1);
        if (slash == f->dir) slash[1] = 0;      /* "/x" -> folder "/" */
        else                 *slash = 0;
    } else {
        snprintf(f->pat, sizeof f->pat, "%s", f->dir);
        snprintf(f->dir, sizeof f->dir, ".");
    }
    if (!f->pat[0]) snprintf(f->pat, sizeof f->pat, "*");
    f->d = opendir(f->dir);
    if (!f->d || plat_find_fill_(f, fd) != 0) {
        if (f->d) closedir(f->d);
        free(f);
        return -1;
    }
    return (intptr_t)f;
}
static inline int _findnext(intptr_t h, struct _finddata_t *fd) {
    return plat_find_fill_((plat_find_t_ *)h, fd);
}
static inline int _findclose(intptr_t h) {
    plat_find_t_ *f = (plat_find_t_ *)h;
    if (f) { closedir(f->d); free(f); }
    return 0;
}

/* ---- FindFirstFileA family, on top of _findfirst (profile-editor) ---- */
typedef void *HANDLE;
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
typedef struct {
    DWORD dwFileAttributes;
    DWORD nFileSizeHigh, nFileSizeLow;
    char  cFileName[260];
} WIN32_FIND_DATAA;
static inline void plat_fd_copy_(WIN32_FIND_DATAA *w, const struct _finddata_t *fd) {
    w->dwFileAttributes = (fd->attrib & _A_SUBDIR) ? FILE_ATTRIBUTE_DIRECTORY
                                                   : FILE_ATTRIBUTE_NORMAL;
    w->nFileSizeHigh = (DWORD)(((unsigned long long)fd->size >> 32) & 0xFFFFFFFFu);
    w->nFileSizeLow  = (DWORD)((unsigned long long)fd->size & 0xFFFFFFFFu);
    snprintf(w->cFileName, sizeof w->cFileName, "%s", fd->name);
}
static inline HANDLE FindFirstFileA(const char *pattern, WIN32_FIND_DATAA *w) {
    struct _finddata_t fd;
    intptr_t h = _findfirst(pattern, &fd);
    if (h == -1) return INVALID_HANDLE_VALUE;
    plat_fd_copy_(w, &fd);
    return (HANDLE)h;
}
static inline BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA *w) {
    struct _finddata_t fd;
    if (_findnext((intptr_t)h, &fd) != 0) return FALSE;
    plat_fd_copy_(w, &fd);
    return TRUE;
}
static inline BOOL FindClose(HANDLE h) { _findclose((intptr_t)h); return TRUE; }

/* CopyFileA: with fail_if_exists, an existing dst is an error. */
static inline BOOL CopyFileA(const char *src, const char *dst, BOOL fail_if_exists) {
    int in = open(src, O_RDONLY | O_CLOEXEC);
    if (in < 0) return FALSE;
    int out = open(dst, O_WRONLY | O_CREAT | O_CLOEXEC |
                        (fail_if_exists ? O_EXCL : O_TRUNC), 0666);
    if (out < 0) { close(in); return FALSE; }
    char buf[8192];
    ssize_t n;
    BOOL ok = TRUE;
    while ((n = read(in, buf, sizeof buf)) > 0)
        if (write(out, buf, (size_t)n) != n) { ok = FALSE; break; }
    if (n < 0) ok = FALSE;
    close(in);
    if (close(out) != 0) ok = FALSE;
    return ok;
}
#define MOVEFILE_REPLACE_EXISTING 0x1
#define MOVEFILE_WRITE_THROUGH    0x8
/* rename() replaces an existing file in one step, as MoveFileEx does. */
static inline BOOL MoveFileExA(const char *from, const char *to, DWORD flags) {
    (void)flags;
    return rename(from, to) == 0;
}
#define SD_SEND SHUT_WR

/* Open a URL (http:// or file://) in the desktop's browser with xdg-open.
 * Detached: the child forks again and exits, so the browser is nobody's
 * child and leaves no zombie; its output goes to /dev/null. Returns 0 if
 * xdg-open was started (not whether a browser appeared), -1 if not.
 * CPMEMU_DOCS_NOOPEN set = do nothing and return 0 (tests). */
static inline int plat_open_url(const char *url) {
    if (getenv("CPMEMU_DOCS_NOOPEN")) return 0;
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
    fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        close(pfd[0]);
        if (fork() == 0) {
            int null = open("/dev/null", O_RDWR);
            if (null >= 0) { dup2(null, 0); dup2(null, 1); dup2(null, 2); }
            plat_close_inherited_fds(pfd[1]);
            setsid();
            execlp("xdg-open", "xdg-open", url, (char *)NULL);
            char bad = 1;                   /* exec failed: tell the parent */
            if (write(pfd[1], &bad, 1) < 0) { /* nothing to do */ }
            _exit(127);
        }
        _exit(0);
    }
    close(pfd[1]);
    int st;
    waitpid(pid, &st, 0);
    char c;
    ssize_t n = read(pfd[0], &c, 1);    /* 0 = EOF: exec succeeded */
    close(pfd[0]);
    return n == 0 ? 0 : -1;
}

#endif /* POSIX */
#endif /* CPMEMU_PLAT_H */
