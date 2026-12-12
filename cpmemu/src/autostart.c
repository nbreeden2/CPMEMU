/* autostart.c - start the companion programs a profile marks _AUTOSTART,
 * and keep the window the user started cpmemu from in front
 * (COMPANIONS.md sections 6 and 7). */

#include "autostart.h"
#include "companions.h"
#include "bglog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>

#pragma comment(lib, "iphlpapi.lib")

typedef struct {
    const char *program;
    HANDLE      process;
    DWORD       pid;
    int         port;
} started_t;

static HANDLE    g_job;
static started_t g_started[COMP_MAX];
static int       g_n_started;

/* cpmemu.exe's folder, with a trailing separator. */
static void exe_dir(char *buf, size_t n) {
    DWORD len = GetModuleFileNameA(NULL, buf, (DWORD)n);
    char *sep = NULL;
    for (char *p = buf; len && *p; p++) if (*p == '\\' || *p == '/') sep = p;
    if (sep) sep[1] = '\0';
    else     buf[0] = '\0';
}

/* Where the program's exe is: next to cpmemu.exe (the package), else its
 * own folder in the dev tree (cpmemu\build\ -> ..\..\<name>\build\, or
 * dist\ for the PyInstaller sound-player). 0 if found. */
static int find_exe(const char *program, char *out, size_t n) {
    char dir[MAX_PATH], name[64], rel[MAX_PATH + 128];
    exe_dir(dir, sizeof dir);

    snprintf(rel, sizeof rel, "%s%s", dir, program);
    if (GetFileAttributesA(rel) != INVALID_FILE_ATTRIBUTES) {
        snprintf(out, n, "%s", rel);
        return 0;
    }
    snprintf(name, sizeof name, "%s", program);
    char *dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    snprintf(rel, sizeof rel, "%s..\\..\\%s\\%s\\%s", dir, name,
             _stricmp(name, "sound-player") == 0 ? "dist" : "build", program);
    if (GetFullPathNameA(rel, (DWORD)n, out, NULL) &&
        GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES)
        return 0;
    return -1;
}

/* Is a program already listening on 127.0.0.1:port (or every address)?
 * Read from the TCP table, so nothing connects to it. */
static int port_listening(int port) {
    ULONG size = 0;
    if (GetTcpTable(NULL, &size, FALSE) != ERROR_INSUFFICIENT_BUFFER) return 0;
    MIB_TCPTABLE *t = (MIB_TCPTABLE *)malloc(size);
    if (!t) return 0;
    int found = 0;
    if (GetTcpTable(t, &size, FALSE) == NO_ERROR) {
        for (DWORD i = 0; i < t->dwNumEntries && !found; i++) {
            const MIB_TCPROW *r = &t->table[i];
            DWORD addr = ntohl(r->dwLocalAddr);
            if (r->dwState == MIB_TCP_STATE_LISTEN &&
                ntohs((u_short)r->dwLocalPort) == port &&
                (addr == INADDR_LOOPBACK || addr == INADDR_ANY))
                found = 1;
        }
    }
    free(t);
    return found;
}

static int make_job(void) {
    if (g_job) return 0;
    g_job = CreateJobObjectA(NULL, NULL);
    if (!g_job) return -1;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
    memset(&li, 0, sizeof li);
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(g_job, JobObjectExtendedLimitInformation,
                                 &li, sizeof li)) {
        CloseHandle(g_job);
        g_job = NULL;
        return -1;
    }
    return 0;
}

/* Start one companion. Its stdout and stderr go to logs\<name>.log; it
 * inherits only that file and NUL for stdin (not cpmemu's sockets). */
static int start_one(const companion_t *c, const char *exe, const char *dir,
                     char *log_shown, size_t log_n) {
    char name[64], log[MAX_PATH], cmd[MAX_PATH + 700];
    snprintf(name, sizeof name, "%s", c->program);
    char *dot = strrchr(name, '.');
    if (dot) *dot = '\0';
    if (bglog_path(name, log, sizeof log) != 0) return -1;
    snprintf(log_shown, log_n, "logs\\%s.log", name);

    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE out = CreateFileA(log, GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                             &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE in  = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &sa, OPEN_EXISTING, 0, NULL);
    if (out == INVALID_HANDLE_VALUE || in == INVALID_HANDLE_VALUE) {
        if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
        if (in  != INVALID_HANDLE_VALUE) CloseHandle(in);
        return -1;
    }

    HANDLE inherit[2] = { out, in };
    SIZE_T asz = 0;
    InitializeProcThreadAttributeList(NULL, 1, 0, &asz);
    LPPROC_THREAD_ATTRIBUTE_LIST al = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(asz);
    int ok = al && InitializeProcThreadAttributeList(al, 1, 0, &asz) &&
             UpdateProcThreadAttribute(al, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                       inherit, sizeof inherit, NULL, NULL);

    STARTUPINFOEXA si;
    memset(&si, 0, sizeof si);
    si.StartupInfo.cb          = sizeof si;
    si.StartupInfo.dwFlags     = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.StartupInfo.wShowWindow = SW_SHOWNOACTIVATE;
    si.StartupInfo.hStdInput   = in;
    si.StartupInfo.hStdOutput  = out;
    si.StartupInfo.hStdError   = out;
    si.lpAttributeList         = al;

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    snprintf(cmd, sizeof cmd, "\"%s\"%s%s", exe, c->args[0] ? " " : "", c->args);
    if (ok)
        ok = CreateProcessA(exe, cmd, NULL, NULL, TRUE,
                            CREATE_NO_WINDOW | CREATE_SUSPENDED |
                            EXTENDED_STARTUPINFO_PRESENT,
                            NULL, dir, &si.StartupInfo, &pi);
    if (al) { DeleteProcThreadAttributeList(al); free(al); }
    CloseHandle(out);
    CloseHandle(in);
    if (!ok) return -1;

    if (g_job) AssignProcessToJobObject(g_job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);

    started_t *s = &g_started[g_n_started++];
    s->program = c->program;
    s->process = pi.hProcess;
    s->pid     = pi.dwProcessId;
    s->port    = c->port;
    return 0;
}

static int is_ours(HWND w) {
    DWORD pid = 0;
    if (!w) return 0;
    GetWindowThreadProcessId(w, &pid);
    for (int i = 0; i < g_n_started; i++)
        if (g_started[i].pid == pid) return 1;
    return 0;
}

/* Put `front` back in front. Windows refuses SetForegroundWindow from a
 * process that isn't in front; sharing the input state of the window that
 * is (one of ours) is the usual way past that. */
static int bring_back(HWND front) {
    if (SetForegroundWindow(front)) return 1;
    HWND cur = GetForegroundWindow();
    DWORD cur_tid = cur ? GetWindowThreadProcessId(cur, NULL) : 0;
    DWORD me = GetCurrentThreadId();
    int ok = 0;
    if (cur_tid && cur_tid != me && AttachThreadInput(me, cur_tid, TRUE)) {
        ok = SetForegroundWindow(front) != 0;
        AttachThreadInput(me, cur_tid, FALSE);
    }
    return ok;
}

void autostart_companions(void) {
    companion_t comp[COMP_MAX];
    int n = companions_resolve(comp, COMP_MAX);
    int wanted = 0;
    for (int i = 0; i < n; i++) if (comp[i].autostart_key) wanted++;
    if (!wanted) return;

    char dir[MAX_PATH];
    exe_dir(dir, sizeof dir);

    /* The window in front now is the one the user started cpmemu from
     * (a conhost window, or Windows Terminal). The companions must not
     * take its place. SDL3 reads the hint from the environment. */
    HWND front = GetForegroundWindow();
    SetEnvironmentVariableA("SDL_WINDOW_ACTIVATE_WHEN_SHOWN", "0");
    if (make_job() != 0)
        bglog("autostart: no job object (error %lu); companions will outlive cpmemu",
              GetLastError());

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
            bglog("autostart: %s not found next to cpmemu.exe; start it by hand: %s",
                  c->program, cmd);
            continue;
        }
        if (start_one(c, exe, dir, log, sizeof log) != 0) {
            bglog("autostart: could not start %s (error %lu)", exe, GetLastError());
            continue;
        }
        bglog("autostart: started %s (output in %s)", cmd, log);
    }
    SetEnvironmentVariableA("SDL_WINDOW_ACTIVATE_WHEN_SHOWN", NULL);
    if (!g_n_started) return;

    /* Backup for a companion that takes focus anyway: let the windows
     * open, then watch for about a second and put the first window back. */
    DWORD t0 = GetTickCount();
    for (int i = 0; i < g_n_started; i++) {
        DWORD spent = GetTickCount() - t0;
        if (spent >= 2000) break;
        WaitForInputIdle(g_started[i].process, 2000 - spent);
    }
    if (!front) return;
    int moved = 0, back = 1;
    for (int k = 0; k < 10; k++) {
        if (is_ours(GetForegroundWindow())) {
            moved = 1;
            back = bring_back(front);
        }
        Sleep(100);
    }
    if (moved && back)
        bglog_info("autostart: a companion window took focus; gave it back");
    else if (moved)
        bglog("autostart: a companion window took focus and Windows "
              "would not give it back");
}

/* Connect to 127.0.0.1:port and hang up at once. */
static void knock(int port) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family      = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port        = htons((u_short)port);
        (void)connect(s, (struct sockaddr *)&a, sizeof a);
        closesocket(s);
    }
    WSACleanup();
}

void autostart_shutdown(void) {
    /* sound-player is a PyInstaller one-file exe: killed, it leaves its
     * _MEI temp folder behind. It was started with --exit-on-disconnect,
     * but the sound card connects only when a program first uses it, so
     * it may never have had a client to lose. Give it one that leaves at
     * once, then a moment to exit and clean up. */
    for (int i = 0; i < g_n_started; i++) {
        started_t *s = &g_started[i];
        if (_stricmp(s->program, "sound-player.exe") != 0) continue;
        if (WaitForSingleObject(s->process, 0) == WAIT_TIMEOUT && s->port)
            knock(s->port);
        WaitForSingleObject(s->process, 3000);
    }
    for (int i = 0; i < g_n_started; i++) CloseHandle(g_started[i].process);
    g_n_started = 0;
    if (g_job) { CloseHandle(g_job); g_job = NULL; }    /* closes the rest */
}
