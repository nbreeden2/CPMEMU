/* autostart_posix.c - start the companion programs a profile marks
 * _AUTOSTART, on Linux (COMPANIONS.md sections 6 and 7, LINUX_PORT.md
 * section 6.5). Same jobs as autostart_win.c:
 *
 *   find the program   beside cpmemu, else the dev tree's <name>/build/
 *   already running?   /proc/net/tcp(6) has a listener on its port
 *   start it           fork + execv; stdin /dev/null, stdout and stderr
 *                      to logs/<name>.log, no other descriptors
 *   close with cpmemu  PR_SET_PDEATHSIG(SIGTERM), so it closes even if
 *                      cpmemu is killed; SIGTERM, then SIGKILL, on a
 *                      normal exit
 *   keep focus         SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0 in its
 *                      environment (no refocus guard: there is no
 *                      portable way to bring a terminal back in front)
 */

#define _GNU_SOURCE                 /* pipe2 */
#include "autostart.h"
#include "companions.h"
#include "bglog.h"
#include "plat.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
    const char *program;
    pid_t       pid;
    int         port;
} started_t;

static started_t g_started[COMP_MAX];
static int       g_n_started;

/* cpmemu's folder, with a trailing separator. */
static void exe_dir(char *buf, size_t n) {
    DWORD len = GetModuleFileNameA(NULL, buf, (DWORD)n);
    char *sep = len ? strrchr(buf, '/') : NULL;
    if (sep) sep[1] = '\0';
    else     buf[0] = '\0';
}

static int is_exec(const char *p) { return access(p, X_OK) == 0; }

/* Where the program is: next to cpmemu (the package), else its own folder
 * in the dev tree (cpmemu/build/ -> ../../<name>/build/). 0 if found. */
static int find_exe(const char *program, char *out, size_t n) {
    char dir[MAX_PATH], rel[MAX_PATH + 128];
    exe_dir(dir, sizeof dir);
    snprintf(rel, sizeof rel, "%s%s", dir, program);
    if (is_exec(rel)) { snprintf(out, n, "%s", rel); return 0; }
    snprintf(rel, sizeof rel, "%s../../%s/build/%s", dir, program, program);
    if (GetFullPathNameA(rel, (DWORD)n, out, NULL) && is_exec(out)) return 0;
    return -1;
}

/* Does /proc/net/<file> list a listening socket on this port, bound to
 * loopback or to every address? Reading the table connects to nothing. */
static int listening_in(const char *file, int port) {
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    char line[512], local[64];
    unsigned lport, st;
    int found = 0;
    if (!fgets(line, sizeof line, f)) { fclose(f); return 0; }   /* header */
    while (!found && fgets(line, sizeof line, f)) {
        /* "  0: 0100007F:3039 00000000:0000 0A ..." */
        if (sscanf(line, " %*d: %63[0-9A-Fa-f]:%x %*s %x", local, &lport, &st) != 3)
            continue;
        if (st != 0x0A || (int)lport != port) continue;        /* 0A = LISTEN */
        size_t L = strlen(local);
        int any = strspn(local, "0") == L;
        int lo4 = L == 8 && strcmp(local, "0100007F") == 0;
        int lo6 = L == 32 && strcmp(local, "00000000000000000000000001000000") == 0;
        found = any || lo4 || lo6;
    }
    fclose(f);
    return found;
}

static int port_listening(int port) {
    return listening_in("/proc/net/tcp", port) || listening_in("/proc/net/tcp6", port);
}

/* Split "--cart \"a b\" --port 1" into argv[1..]; argv[0] = exe. */
static int split_args(char *s, char *argv[], int max) {
    int n = 0;
    while (*s && n < max - 1) {
        while (*s == ' ') s++;
        if (!*s) break;
        char *w = s, *o = s;
        int q = 0;
        for (; *s && (q || *s != ' '); s++) {
            if (*s == '"') { q = !q; continue; }
            *o++ = *s;
        }
        if (*s) s++;
        *o = '\0';
        argv[n++] = w;
    }
    argv[n] = NULL;
    return n;
}

/* Start one companion. The child reports a failed exec through a
 * close-on-exec pipe: no bytes back means the program is running. */
static int start_one(const companion_t *c, const char *exe, const char *dir,
                     char *log_shown, size_t log_n) {
    char log[MAX_PATH], args[sizeof c->args];
    char *argv[32];
    if (bglog_path(c->program, log, sizeof log) != 0) return -1;
    snprintf(log_shown, log_n, "logs/%s.log", c->program);
    snprintf(args, sizeof args, "%s", c->args);
    argv[0] = (char *)exe;
    split_args(args, argv + 1, 31);

    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) return -1;
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        close(pfd[0]);
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent) _exit(0);            /* cpmemu already gone */
        signal(SIGPIPE, SIG_DFL);                     /* cpmemu ignores it */
        int in  = open("/dev/null", O_RDONLY);
        int out = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (in >= 0)  dup2(in, 0);
        if (out >= 0) { dup2(out, 1); dup2(out, 2); }
        plat_close_inherited_fds(pfd[1]);
        if (chdir(dir) != 0) { /* run from wherever we are */ }
        setenv("SDL_WINDOW_ACTIVATE_WHEN_SHOWN", "0", 1);
        execv(exe, argv);
        int e = errno;
        if (write(pfd[1], &e, sizeof e) < 0) { }
        _exit(127);
    }
    close(pfd[1]);
    int e = 0;
    ssize_t got;
    do got = read(pfd[0], &e, sizeof e); while (got < 0 && errno == EINTR);
    close(pfd[0]);
    if (got > 0) {
        waitpid(pid, NULL, 0);
        errno = e;
        return -1;
    }
    started_t *s = &g_started[g_n_started++];
    s->program = c->program;
    s->pid     = pid;
    s->port    = c->port;
    return 0;
}

void autostart_companions(void) {
    companion_t comp[COMP_MAX];
    int n = companions_resolve(comp, COMP_MAX);
    char dir[MAX_PATH];
    exe_dir(dir, sizeof dir);

    for (int i = 0; i < n; i++) {
        const companion_t *c = &comp[i];
        char cmd[700], exe[MAX_PATH], log[MAX_PATH];
        if (!c->autostart_key) continue;
        companions_command(c, cmd, sizeof cmd);
        if (!c->startable) {
            bglog("autostart: %s can't be started: %s",
                  c->program ? c->program : c->id, c->reason);
            continue;
        }
        if (!c->connects_in && c->port && port_listening(c->port)) {
            bglog("autostart: %s is already running (127.0.0.1:%d is taken); "
                  "not starting another", c->program, c->port);
            continue;
        }
        if (find_exe(c->program, exe, sizeof exe) != 0) {
            bglog("autostart: %s not found next to cpmemu; start it by hand: %s",
                  c->program, cmd);
            continue;
        }
        if (start_one(c, exe, dir, log, sizeof log) != 0) {
            bglog("autostart: could not start %s (%s)", exe, strerror(errno));
            continue;
        }
        bglog("autostart: started %s (output in %s)", cmd, log);
    }
}

/* Connect to 127.0.0.1:port and hang up at once. */
static void knock(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family      = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port        = htons((unsigned short)port);
    (void)connect(s, (struct sockaddr *)&a, sizeof a);
    closesocket(s);
}

/* Wait up to ms for pid to end; 1 if it did (and is reaped). */
static int wait_gone(pid_t pid, int ms) {
    for (int t = 0; ; t += 20) {
        pid_t r = waitpid(pid, NULL, WNOHANG);
        if (r == pid || (r < 0 && errno == ECHILD)) return 1;
        if (t >= ms) return 0;
        Sleep(20);
    }
}

void autostart_shutdown(void) {
    /* sound-player exits by itself when its client goes; it may never
     * have had one, so give it one that leaves at once (as on Windows). */
    for (int i = 0; i < g_n_started; i++) {
        started_t *s = &g_started[i];
        if (strcmp(s->program, "sound-player" PLAT_EXE) != 0) continue;
        if (waitpid(s->pid, NULL, WNOHANG) == 0 && s->port) knock(s->port);
        if (wait_gone(s->pid, 3000)) s->pid = 0;
    }
    for (int i = 0; i < g_n_started; i++)
        if (g_started[i].pid > 0) kill(g_started[i].pid, SIGTERM);
    for (int i = 0; i < g_n_started; i++) {
        pid_t pid = g_started[i].pid;
        if (pid <= 0) continue;
        if (!wait_gone(pid, 2000)) { kill(pid, SIGKILL); waitpid(pid, NULL, 0); }
    }
    g_n_started = 0;
}
