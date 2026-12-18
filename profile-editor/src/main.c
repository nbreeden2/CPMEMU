/* profile-editor - visual editor for cpmemu .cnf profiles.
 *
 * PROFILE_EDITOR.md section 10: a loopback HTTP server (127.0.0.1:13790)
 * that serves the editor UI and does the file I/O, with cpmemu.exe
 * (--dump-schema / --dry-run) as the authority on every hardware fact.
 *
 *     profile-editor [--cpmemu PATH] [--profiles DIR] [--port N] [--no-browser]
 *     profile-editor --roundtrip DIR       line-model self-test
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#endif
#include "plat.h"

#include "api.h"
#include "http.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT 13790

static void usage(void) {
    fprintf(stderr,
        "Usage: profile-editor [options]\n"
        "  --cpmemu PATH    the cpmemu to use (default: the one beside this program)\n"
        "  --profiles DIR   the profiles folder (default: profiles beside that cpmemu)\n"
        "  --port N         HTTP port on 127.0.0.1 (default %d)\n"
        "  --no-browser     don't open the browser\n"
        "  --roundtrip DIR  load and re-save every .cnf in DIR in memory; exit 0 if\n"
        "                   all come back byte-identical\n", DEFAULT_PORT);
}

static void exe_dir(char *buf, size_t len) {
    DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)len);
    if (n == 0 || n >= len) { buf[0] = 0; return; }
    char *sep = strrchr(buf, PLAT_SEP);
    if (sep) *sep = 0;
}

static int full(const char *in, char *out, size_t len) {
    DWORD n = GetFullPathNameA(in, (DWORD)len, out, NULL);
    return n > 0 && n < len;
}

int main(int argc, char **argv) {
    const char *cpmemu = NULL, *profiles = NULL;
    int port = DEFAULT_PORT, browser = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--cpmemu") && i + 1 < argc)        cpmemu = argv[++i];
        else if (!strcmp(argv[i], "--profiles") && i + 1 < argc) profiles = argv[++i];
        else if (!strcmp(argv[i], "--port") && i + 1 < argc)     port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--no-browser"))               browser = 0;
        else if (!strcmp(argv[i], "--roundtrip") && i + 1 < argc) return api_roundtrip(argv[++i]);
        else { usage(); return 1; }
    }
    if (port <= 0 || port > 65535) { usage(); return 1; }

    char exe[MAX_PATH], dir[MAX_PATH], tmp[MAX_PATH];
    if (cpmemu) {
        if (!full(cpmemu, exe, sizeof exe)) { usage(); return 1; }
    } else {
        exe_dir(tmp, sizeof tmp);
        snprintf(exe, sizeof exe, "%s" PLAT_SEP_S "cpmemu" PLAT_EXE, tmp);
    }
    if (GetFileAttributesA(exe) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "profile-editor: no cpmemu" PLAT_EXE " at %s\n"
                "Put profile-editor" PLAT_EXE " beside cpmemu" PLAT_EXE
                ", or pass --cpmemu PATH.\n", exe);
        return 2;
    }
    if (profiles) {
        if (!full(profiles, dir, sizeof dir)) { usage(); return 1; }
    } else {
        snprintf(tmp, sizeof tmp, "%s", exe);
        char *sep = strrchr(tmp, PLAT_SEP);
        if (sep) *sep = 0;
        snprintf(dir, sizeof dir, "%s" PLAT_SEP_S "profiles", tmp);
    }
    DWORD a = GetFileAttributesA(dir);
    if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) {
        fprintf(stderr, "profile-editor: no profiles folder at %s\n", dir);
        return 2;
    }

    if (api_init(exe, dir, port) < 0) return 2;
    if (http_listen(port) < 0) return 2;

    char url[64];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/", port);
    printf("profile-editor: %s\n  cpmemu:   %s\n  profiles: %s\n"
           "Close this window (or Ctrl-C) to stop.\n", url, exe, dir);
    fflush(stdout);
#ifdef _WIN32
    if (browser) ShellExecuteA(NULL, "open", url, NULL, NULL, SW_SHOWNORMAL);
#else
    if (browser && plat_open_url(url) != 0)
        fprintf(stderr, "profile-editor: could not start xdg-open; open %s by hand\n", url);
#endif
    http_serve(api_handle);
    return 0;
}
