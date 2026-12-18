/* api.c - profile-editor's HTTP endpoints (PROFILE_EDITOR.md section 10.1).
 *
 * Holds no hardware knowledge: card facts come from "cpmemu --dump-schema"
 * and every check from "cpmemu --dry-run", run on the cpmemu.exe the
 * editor was pointed at. This file does the file I/O. */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#endif
#include "plat.h"

#include "api.h"
#include "cnf.h"
#include "json.h"
#include "ui_files.h"
#include "../../cpmemu/src/docs_open.h"   /* compiled in from cpmemu\src */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char  g_exe[MAX_PATH];
static char  g_dir[MAX_PATH];       /* profiles folder, absolute */
static int   g_port;
static char *g_schema;              /* cached --dump-schema output */

/* key -> card-instance group (SIO2B_CHA -> SIO2B, D7A_BASE -> D7A), from
 * the schema; puts a new key in its card's block. */
typedef struct { char *key; char *group; } keymap_t;
static keymap_t *g_keys;
static int       g_nkeys;

/* ---- cpmemu --------------------------------------------------------------- */

/* Run cpmemu with one or two arguments (arg2 may be NULL); stdout into
 * out. Returns its exit code, -1 if it couldn't be started. */
#ifdef _WIN32
static int run_cpmemu(const char *arg1, const char *arg2, sb_t *out) {
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return -1;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileA("NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ |
                             FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    STARTUPINFOA si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = nul;
    si.hStdOutput = wr;
    si.hStdError = nul;
    PROCESS_INFORMATION pi;
    char cmd[2 * MAX_PATH + 64];
    if (arg2) snprintf(cmd, sizeof cmd, "\"%s\" %s \"%s\"", g_exe, arg1, arg2);
    else      snprintf(cmd, sizeof cmd, "\"%s\" %s", g_exe, arg1);
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                             NULL, NULL, &si, &pi);
    CloseHandle(wr);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) { CloseHandle(rd); return -1; }
    char buf[8192];
    DWORD got;
    while (ReadFile(rd, buf, sizeof buf, &got, NULL) && got) sb_putn(out, buf, got);
    CloseHandle(rd);
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = (DWORD)-1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}
#else
static int run_cpmemu(const char *arg1, const char *arg2, sb_t *out) {
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) { dup2(null, 0); dup2(null, 2); }
        dup2(pfd[1], 1);
        plat_close_inherited_fds(-1);
        execl(g_exe, g_exe, arg1, arg2, (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    char buf[8192];
    for (;;) {
        ssize_t got = read(pfd[0], buf, sizeof buf);
        if (got > 0) { sb_putn(out, buf, (size_t)got); continue; }
        if (got < 0 && errno == EINTR) continue;
        break;
    }
    close(pfd[0]);
    int st;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
#endif

static const char *group_of(const char *key, void *ctx) {
    (void)ctx;
    for (int i = 0; i < g_nkeys; i++)
        if (_stricmp(g_keys[i].key, key) == 0) return g_keys[i].group;
    return NULL;
}

static void add_key(const char *key, const char *group) {
    g_keys = (keymap_t *)realloc(g_keys, (size_t)(g_nkeys + 1) * sizeof *g_keys);
    if (!g_keys) exit(3);
    g_keys[g_nkeys].key = _strdup(key);
    g_keys[g_nkeys].group = _strdup(group);
    g_nkeys++;
}

static void build_keymap(const jv_t *schema) {
    const jv_t *cards = jv_get(schema, "cards");
    for (int c = 0; cards && c < cards->n; c++) {
        const jv_t *card = cards->items[c];
        const char *id = jv_str(jv_get(card, "id"));
        const jv_t *inst = jv_get(card, "instances");
        const jv_t *keys = jv_get(card, "keys");
        for (int k = 0; keys && k < keys->n; k++) {
            const char *t = jv_str(jv_get(keys->items[k], "key"));
            const char *at = t ? strchr(t, '@') : NULL;
            if (!t) continue;
            if (!at) { add_key(t, id); continue; }
            for (int i = 0; inst && i < inst->n; i++) {
                const char *nm = jv_str(jv_get(inst->items[i], "name"));
                char full[128];
                snprintf(full, sizeof full, "%.*s%s%s", (int)(at - t), t, nm, at + 1);
                add_key(full, nm);
            }
        }
    }
}

int api_init(const char *exe, const char *dir, int port) {
    snprintf(g_exe, sizeof g_exe, "%s", exe);
    snprintf(g_dir, sizeof g_dir, "%s", dir);
    g_port = port;
    sb_t out; sb_init(&out);
    int rc = run_cpmemu("--dump-schema", NULL, &out);
    jv_t *schema = (rc == 0 && out.p) ? jv_parse(out.p, out.n) : NULL;
    if (!schema || !jv_get(schema, "cards")) {
        fprintf(stderr, "profile-editor: \"%s --dump-schema\" failed (exit %d). "
                "Is this cpmemu 1.2 or later?\n", g_exe, rc);
        sb_free(&out);
        jv_free(schema);
        return -1;
    }
    build_keymap(schema);
    jv_free(schema);
    g_schema = sb_take(&out);
    return 0;
}

/* ---- Helpers --------------------------------------------------------------- */

static int valid_name(const char *s) {
    static const char *reserved[] = { "CON", "PRN", "AUX", "NUL", NULL };
    size_t n = strlen(s);
    if (n == 0 || n > 64 || s[0] == '.') return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '_' && s[i] != '-') return 0;
    for (int i = 0; reserved[i]; i++) if (_stricmp(s, reserved[i]) == 0) return 0;
    if (n == 4 && (_strnicmp(s, "COM", 3) == 0 || _strnicmp(s, "LPT", 3) == 0) &&
        isdigit((unsigned char)s[3])) return 0;
    return 1;
}

static const char *base_name(const char *p) {
    const char *b = p;
    for (const char *q = p; *q; q++) if (*q == '\\' || *q == '/') b = q + 1;
    return b;
}

static int write_file(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    int bad = fclose(f) != 0 || w != len;
    return bad ? -1 : 0;
}

/* Apply body.edits ([{op, key, value, file?}]) to p. */
static int apply_edits(cnf_profile_t *p, const jv_t *edits, char *err, size_t errlen) {
    if (!edits) return 0;
    if (edits->type != JV_ARR) { snprintf(err, errlen, "edits must be an array"); return -1; }
    for (int i = 0; i < edits->n; i++) {
        const jv_t *e = edits->items[i];
        const char *op = jv_str(jv_get(e, "op"));
        const char *key = jv_str(jv_get(e, "key"));
        const char *file = jv_str(jv_get(e, "file"));
        if (!op || !key || !*key) { snprintf(err, errlen, "edit %d: needs op and key", i); return -1; }
        char ukey[128];
        snprintf(ukey, sizeof ukey, "%s", key);
        for (char *q = ukey; *q; q++) *q = (char)toupper((unsigned char)*q);
        cnf_file_t *target = NULL;
        if (file && !(target = cnf_find_file(p, file))) {
            snprintf(err, errlen, "edit %d: %s is not part of this profile", i, file);
            return -1;
        }
        if (strcmp(op, "set") == 0) {
            const char *v = jv_str(jv_get(e, "value"));
            if (!v) { snprintf(err, errlen, "edit %d: set needs a string value", i); return -1; }
            if (cnf_set(p, target, ukey, v, group_of, NULL, err, errlen) < 0) return -1;
        } else if (strcmp(op, "remove") == 0) {
            if (cnf_remove(p, target, ukey, err, errlen) < 0) return -1;
        } else {
            snprintf(err, errlen, "edit %d: unknown op '%s'", i, op);
            return -1;
        }
    }
    return 0;
}

/* Delete every occurrence of `pat` in s (in place). */
static void strip_all(char *s, const char *pat) {
    size_t n = strlen(pat);
    char *w = s;
    for (char *r = s; *r; ) {
        if (strncmp(r, pat, n) == 0) { r += n; continue; }
        *w++ = *r++;
    }
    *w = 0;
}

/* Dry-run the profile as edited (in memory): write each writable file as
 * a temp copy beside the original (so relative paths still resolve), with
 * INCLUDEs pointed at the copies, run cpmemu --dry-run on the top copy,
 * delete the copies, and map the names back. Returns cpmemu's exit code;
 * the JSON goes into out. */
static int dry_run(const cnf_profile_t *p, sb_t *out) {
    char marker[40];
    snprintf(marker, sizeof marker, ".~pe%lu-", (unsigned long)GetCurrentProcessId());
    char **tmp = (char **)calloc((size_t)p->nfiles, sizeof *tmp);
    if (!tmp) exit(3);
    int code = -1;

    for (int i = 0; i < p->nfiles; i++) {
        const cnf_file_t *f = p->files[i];
        if (!f->writable) continue;
        size_t dl = (size_t)(base_name(f->path) - f->path);
        sb_t name; sb_init(&name);
        sb_putn(&name, f->path, dl);
        sb_puts(&name, marker);
        sb_puts(&name, base_name(f->path));
        tmp[i] = sb_take(&name);
    }
    for (int i = 0; i < p->nfiles; i++) {
        const cnf_file_t *f = p->files[i];
        if (!tmp[i]) continue;
        sb_t b; sb_init(&b);
        for (int j = 0; j < f->n; j++) {
            const cnf_line_t *l = &f->lines[j];
            int redirected = 0;
            if (l->kind == LK_INCLUDE && l->include[0]) {
                char *ip = cnf_include_path(f, l->include);
                for (int k = 0; k < p->nfiles; k++)
                    if (tmp[k] && _stricmp(p->files[k]->path, ip) == 0) {
                        size_t dl = (size_t)(base_name(l->include) - l->include);
                        sb_puts(&b, "INCLUDE ");
                        sb_putn(&b, l->include, dl);
                        sb_puts(&b, base_name(tmp[k]));
                        redirected = 1;
                        break;
                    }
                free(ip);
            }
            if (!redirected) sb_puts(&b, l->text);
            sb_puts(&b, l->eol[0] ? l->eol : "\r\n");
        }
        if (write_file(tmp[i], b.p ? b.p : "", b.n) < 0) {
            sb_free(&b);
            goto done;
        }
        sb_free(&b);
    }
    code = run_cpmemu("--dry-run", tmp[0], out);
    if (out->p) { strip_all(out->p, marker); out->n = strlen(out->p); }

done:
    for (int i = 0; i < p->nfiles; i++) {
        if (tmp[i]) DeleteFileA(tmp[i]);
        free(tmp[i]);
    }
    free(tmp);
    return code;
}

/* The companions' start commands as "#>" lines under each card's on/off
 * key (COMPANIONS.md section 9), from a --dry-run result. A companion with
 * nothing to run (no program, or no arguments because its card has no
 * display set) gets no line. The key is its _AUTOSTART key less the suffix
 * and channel: SIO2_CHB_AUTOSTART -> SIO2. Returns how many files changed. */
static int apply_commands(cnf_profile_t *p, const char *dryrun) {
    jv_t *root = jv_parse(dryrun, strlen(dryrun));
    const jv_t *list = jv_get(root, "companions");
    const char *keys[32], *cmds[32];
    char kb[32][48];
    int n = 0;
    for (int i = 0; list && list->type == JV_ARR && i < list->n && n < 32; i++) {
        const jv_t *c = list->items[i];
        const char *cmd  = jv_str(jv_get(c, "command"));
        const char *args = jv_str(jv_get(c, "args"));
        const char *ak   = jv_str(jv_get(c, "autostart_key"));
        if (!cmd || !args || !*args || !ak) continue;
        snprintf(kb[n], sizeof kb[n], "%s", ak);
        size_t len = strlen(kb[n]);
        if (len > 10 && _stricmp(kb[n] + len - 10, "_AUTOSTART") == 0) kb[n][len -= 10] = 0;
        if (len > 4 && (_stricmp(kb[n] + len - 4, "_CHA") == 0 ||
                        _stricmp(kb[n] + len - 4, "_CHB") == 0)) kb[n][len - 4] = 0;
        keys[n] = kb[n];
        cmds[n] = cmd;
        n++;
    }
    int changed = cnf_set_commands(p, keys, cmds, n);
    jv_free(root);
    return changed;
}

/* Rewrite the "#>" lines from a dry-run and, if any moved, dry-run again
 * so the line numbers in its problems match the rewritten files. */
static int with_commands(cnf_profile_t *p, sb_t *dr, int code) {
    if (code < 0 || !dr->p || !apply_commands(p, dr->p)) return code;
    sb_free(dr);
    sb_init(dr);
    return dry_run(p, dr);
}

/* 10.5: answer 409 (and return 1) if a file we would write changed on disk
 * since it was loaded; 400 if the request lacks its mtime. */
static int conflicts(const cnf_profile_t *p, const jv_t *mt, http_resp_t *r) {
    sb_t b; sb_init(&b);
    int n = 0;
    sb_puts(&b, "{\"error\": \"changed on disk since loaded; reload them\", \"conflicts\": [");
    for (int i = 0; i < p->nfiles; i++) {
        cnf_file_t *f = p->files[i];
        if (!f->dirty) continue;
        const char *want = jv_str(jv_get(mt, f->rel));
        if (!want) {
            sb_free(&b);
            http_error(r, 400, "mtimes must give the loaded mtime of every file being changed");
            return 1;
        }
        if (_strtoui64(want, NULL, 10) != f->mtime) {
            if (n++) sb_puts(&b, ", ");
            sb_jstr(&b, f->rel);
        }
    }
    if (!n) { sb_free(&b); return 0; }
    sb_puts(&b, "]}");
    http_json(r, 409, sb_take(&b));
    return 1;
}

/* ---- Endpoints ------------------------------------------------------------ */

static void get_profiles(http_resp_t *r) {
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s" PLAT_SEP_S "*.cnf", g_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    typedef struct { char name[MAX_PATH]; cnf_file_t *f; } ent_t;
    ent_t *e = NULL;
    int n = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.cFileName[0] == '.' || (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            e = (ent_t *)realloc(e, (size_t)(n + 1) * sizeof *e);
            if (!e) exit(3);
            snprintf(e[n].name, sizeof e[n].name, "%s", fd.cFileName);
            char path[2 * MAX_PATH];
            snprintf(path, sizeof path, "%s" PLAT_SEP_S "%s", g_dir, fd.cFileName);
            e[n].f = cnf_load_file(path, g_dir);
            n++;
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"profiles\": [");
    for (int i = 0; i < n; i++) {
        char nm[MAX_PATH];
        snprintf(nm, sizeof nm, "%s", e[i].name);
        nm[strlen(nm) - 4] = 0;                       /* drop .cnf */
        sb_puts(&b, i ? ",\n  {" : "\n  {");
        sb_puts(&b, "\"name\": "); sb_jstr(&b, nm);
        sb_puts(&b, ", \"file\": "); sb_jstr(&b, e[i].name);
        sb_puts(&b, ", \"includes\": [");
        int first = 1;
        for (int j = 0; e[i].f && j < e[i].f->n; j++)
            if (e[i].f->lines[j].kind == LK_INCLUDE) {
                if (!first) sb_puts(&b, ", ");
                sb_jstr(&b, e[i].f->lines[j].include);
                first = 0;
            }
        sb_puts(&b, "], \"included_by\": [");
        first = 1;
        for (int k = 0; k < n; k++)
            for (int j = 0; e[k].f && j < e[k].f->n; j++)
                if (e[k].f->lines[j].kind == LK_INCLUDE &&
                    _stricmp(base_name(e[k].f->lines[j].include), e[i].name) == 0) {
                    if (!first) sb_puts(&b, ", ");
                    sb_jstr(&b, e[k].name);
                    first = 0;
                    break;
                }
        sb_puts(&b, "]}");
    }
    sb_puts(&b, "\n]}");
    for (int i = 0; i < n; i++) cnf_free_file(e[i].f);
    free(e);
    http_json(r, 200, sb_take(&b));
}

static void get_profile(const http_req_t *q, http_resp_t *r) {
    char name[128], err[512];
    if (!http_query(q, "name", name, sizeof name) || !valid_name(name)) {
        http_error(r, 400, "name= must be a profile name");
        return;
    }
    cnf_profile_t *p = cnf_load_profile(g_dir, name, err, sizeof err);
    if (!p) { http_error(r, 404, err); return; }
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"name\": "); sb_jstr(&b, name);
    sb_puts(&b, ", \"profile\": ");
    cnf_profile_json(p, &b);
    sb_puts(&b, "}");
    cnf_free_profile(p);
    http_json(r, 200, sb_take(&b));
}

/* Shared by validate and save: parse the body, load the profile, apply the
 * edits. Returns the profile (and the parsed body in *body), or NULL with
 * the response already set. */
static cnf_profile_t *load_edited(const http_req_t *q, http_resp_t *r, jv_t **body) {
    char err[512];
    *body = q->body ? jv_parse(q->body, q->body_len) : NULL;
    const char *name = jv_str(jv_get(*body, "name"));
    if (!*body || !name || !valid_name(name)) {
        http_error(r, 400, "body must be JSON with a profile \"name\"");
        return NULL;
    }
    cnf_profile_t *p = cnf_load_profile(g_dir, name, err, sizeof err);
    if (!p) { http_error(r, 404, err); return NULL; }
    if (apply_edits(p, jv_get(*body, "edits"), err, sizeof err) < 0) {
        http_error(r, 400, err);
        cnf_free_profile(p);
        return NULL;
    }
    return p;
}

static void changed_list(const cnf_profile_t *p, sb_t *b) {
    sb_puts(b, "[");
    int first = 1;
    for (int i = 0; i < p->nfiles; i++)
        if (p->files[i]->dirty) {
            if (!first) sb_puts(b, ", ");
            sb_jstr(b, p->files[i]->rel);
            first = 0;
        }
    sb_puts(b, "]");
}

static void post_validate(const http_req_t *q, http_resp_t *r) {
    jv_t *body;
    cnf_profile_t *p = load_edited(q, r, &body);
    if (!p) { jv_free(body); return; }
    sb_t dr; sb_init(&dr);
    int code = dry_run(p, &dr);
    /* The preview shows the "#>" lines a save would write - once there is
     * an edit to save, so an untouched profile shows no changes. */
    const jv_t *ed = jv_get(body, "edits");
    if (ed && ed->type == JV_ARR && ed->n) code = with_commands(p, &dr, code);
    if (code < 0 || !dr.p) {
        http_error(r, 500, "could not run cpmemu --dry-run");
    } else {
        sb_t b; sb_init(&b);
        sb_printf(&b, "{\"exit_code\": %d, \"changed\": ", code);
        changed_list(p, &b);
        sb_puts(&b, ", \"dryrun\": ");
        sb_puts(&b, dr.p);
        sb_puts(&b, ", \"profile\": ");
        cnf_profile_json(p, &b);
        sb_puts(&b, "}");
        http_json(r, 200, sb_take(&b));
    }
    sb_free(&dr);
    cnf_free_profile(p);
    jv_free(body);
}

static void post_save(const http_req_t *q, http_resp_t *r) {
    jv_t *body;
    cnf_profile_t *p = load_edited(q, r, &body);
    if (!p) { jv_free(body); return; }
    const jv_t *mt = jv_get(body, "mtimes");
    sb_t b; sb_init(&b);
    sb_t dr; sb_init(&dr);

    /* 10.5: refuse if a file we would write changed since it was loaded. */
    if (conflicts(p, mt, r)) goto out;

    /* Section 11: a profile cpmemu would refuse to start is not saved. */
    int code = dry_run(p, &dr);
    if (code < 0 || !dr.p) { http_error(r, 500, "could not run cpmemu --dry-run"); goto out; }
    if (code != 0) {
        sb_puts(&b, "{\"error\": \"the profile has errors; not saved\", \"dryrun\": ");
        sb_puts(&b, dr.p);
        sb_puts(&b, "}");
        http_json(r, 422, sb_take(&b));
        goto out;
    }
    /* The "#>" command lines (COMPANIONS.md section 9); they may touch a
     * file no edit did, so check that one for conflicts too. */
    code = with_commands(p, &dr, code);
    if (code < 0 || !dr.p) { http_error(r, 500, "could not run cpmemu --dry-run"); goto out; }
    if (conflicts(p, mt, r)) goto out;

    for (int i = 0; i < p->nfiles; i++) {
        cnf_file_t *f = p->files[i];
        if (!f->dirty) continue;
        size_t len;
        char *data = cnf_serialize(f, &len);
        char tmpp[MAX_PATH + 16];
        snprintf(tmpp, sizeof tmpp, "%s.~pe-save", f->path);
        int ok = write_file(tmpp, data, len) == 0 &&
                 MoveFileExA(tmpp, f->path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        free(data);
        if (!ok) {
            DeleteFileA(tmpp);
            sb_free(&b);
            char m[600];
            snprintf(m, sizeof m, "could not write %s", f->rel);
            http_error(r, 500, m);
            goto out;
        }
    }
    {
        char err[512];
        cnf_profile_t *now = cnf_load_profile(g_dir, jv_str(jv_get(body, "name")), err, sizeof err);
        sb_puts(&b, "{\"saved\": ");
        changed_list(p, &b);
        sb_puts(&b, ", \"dryrun\": ");
        sb_puts(&b, dr.p);
        if (now) {
            sb_puts(&b, ", \"profile\": ");
            cnf_profile_json(now, &b);
            cnf_free_profile(now);
        }
        sb_puts(&b, "}");
        http_json(r, 200, sb_take(&b));
    }
out:
    sb_free(&b);
    sb_free(&dr);
    cnf_free_profile(p);
    jv_free(body);
}

static void post_new(const http_req_t *q, http_resp_t *r) {
    jv_t *body = q->body ? jv_parse(q->body, q->body_len) : NULL;
    const char *name = jv_str(jv_get(body, "name"));
    const char *from = jv_str(jv_get(body, "from"));
    if (!from) from = "default";
    if (!name || !valid_name(name) || !valid_name(from)) {
        http_error(r, 400, "name and from must be profile names (letters, digits, _ and -)");
    } else {
        char src[MAX_PATH], dst[MAX_PATH];
        snprintf(src, sizeof src, "%s" PLAT_SEP_S "%s.cnf", g_dir, from);
        snprintf(dst, sizeof dst, "%s" PLAT_SEP_S "%s.cnf", g_dir, name);
        if (GetFileAttributesA(src) == INVALID_FILE_ATTRIBUTES) {
            http_error(r, 404, "the profile to copy does not exist");
        } else if (!CopyFileA(src, dst, TRUE)) {
            http_error(r, 409, "a profile with that name already exists");
        } else {
            sb_t b; sb_init(&b);
            sb_puts(&b, "{\"name\": "); sb_jstr(&b, name);
            sb_puts(&b, ", \"from\": "); sb_jstr(&b, from);
            sb_puts(&b, "}");
            http_json(r, 200, sb_take(&b));
        }
    }
    jv_free(body);
}

/* Intel HEX load range. */
static int hex_range(const char *path, unsigned *lo, unsigned *hi, unsigned *bytes) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[600];
    *lo = 0xFFFF; *hi = 0; *bytes = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned n, addr, type;
        if (line[0] != ':' || sscanf(line + 1, "%2x%4x%2x", &n, &addr, &type) != 3) continue;
        if (type == 1) break;
        if (type != 0 || n == 0) continue;
        if (addr < *lo) *lo = addr;
        if (addr + n - 1 > *hi) *hi = addr + n - 1;
        *bytes += n;
    }
    fclose(f);
    return *bytes ? 0 : -1;
}

static const char *disk_format(const char *name, unsigned long long size) {
    size_t n = strlen(name);
    if (n > 4 && _stricmp(name + n - 4, ".hdd") == 0) return "hard-disk image (WDI)";
    if (size == 256256ULL) return "8in single density (77 x 26 x 128)";
    if (size == 337568ULL) return "Altair 8in (77 x 32 x 137)";
    return NULL;
}

/* Walk root (rel = its path relative to the profiles folder), listing
 * disk images or diskmap files. Skips .unpacked trees (their files are a
 * CP/M disk's contents). */
static void walk_files(const char *root, const char *rel, int diskmaps, int depth,
                       sb_t *b, int *count) {
    if (depth > 4 || *count >= 500) return;
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s" PLAT_SEP_S "*", root);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const char *nm = fd.cFileName;
        if (nm[0] == '.') continue;
        char sub[MAX_PATH], srel[MAX_PATH];
        snprintf(sub, sizeof sub, "%s" PLAT_SEP_S "%s", root, nm);
        snprintf(srel, sizeof srel, "%s" PLAT_SEP_S "%s", rel, nm);
        size_t n = strlen(nm);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (n > 9 && _stricmp(nm + n - 9, ".unpacked") == 0) continue;
            walk_files(sub, srel, diskmaps, depth + 1, b, count);
            continue;
        }
        int want = diskmaps ? _stricmp(nm, "diskmap.json") == 0
                            : (n > 4 && (_stricmp(nm + n - 4, ".dsk") == 0 ||
                                         _stricmp(nm + n - 4, ".hdd") == 0));
        if (!want || *count >= 500) continue;
        unsigned long long size = ((unsigned long long)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        sb_puts(b, (*count)++ ? ",\n  {" : "\n  {");
        sb_puts(b, "\"path\": "); sb_jstr(b, srel);
        if (!diskmaps) {
            sb_printf(b, ", \"size\": %llu, \"format\": ", size);
            sb_jstr(b, disk_format(nm, size));
        }
        sb_puts(b, "}");
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}

static void get_files(const http_req_t *q, http_resp_t *r) {
    char kind[16];
    if (!http_query(q, "kind", kind, sizeof kind)) kind[0] = 0;
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"kind\": "); sb_jstr(&b, kind);
    sb_puts(&b, ", \"files\": [");
    int count = 0;
    char root[MAX_PATH];
    if (strcmp(kind, "rom") == 0) {
        char pat[MAX_PATH];
        snprintf(pat, sizeof pat, "%s" PLAT_SEP_S ".." PLAT_SEP_S "rom" PLAT_SEP_S "*.hex", g_dir);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                char path[MAX_PATH], rel[MAX_PATH];
                snprintf(path, sizeof path, "%s" PLAT_SEP_S ".." PLAT_SEP_S "rom" PLAT_SEP_S "%s", g_dir, fd.cFileName);
                snprintf(rel, sizeof rel, ".." PLAT_SEP_S "rom" PLAT_SEP_S "%s", fd.cFileName);
                unsigned lo, hi, bytes;
                sb_puts(&b, count++ ? ",\n  {" : "\n  {");
                sb_puts(&b, "\"path\": "); sb_jstr(&b, rel);
                if (hex_range(path, &lo, &hi, &bytes) == 0)
                    sb_printf(&b, ", \"first\": \"%04X\", \"last\": \"%04X\", \"bytes\": %u",
                              lo, hi, bytes);
                sb_puts(&b, "}");
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    } else if (strcmp(kind, "cart") == 0) {
        /* Sound cartridges: each folder in carts\ next to the profiles
         * folder (SOUND_CART is relative to the profile). */
        char pat[MAX_PATH];
        snprintf(pat, sizeof pat, "%s" PLAT_SEP_S ".." PLAT_SEP_S "carts" PLAT_SEP_S "*", g_dir);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.cFileName[0] == '.' || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    continue;
                char rel[MAX_PATH];
                snprintf(rel, sizeof rel, ".." PLAT_SEP_S "carts" PLAT_SEP_S "%s", fd.cFileName);
                sb_puts(&b, count++ ? ",\n  {" : "\n  {");
                sb_puts(&b, "\"path\": "); sb_jstr(&b, rel);
                sb_puts(&b, "}");
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
    } else if (strcmp(kind, "disk") == 0 || strcmp(kind, "diskmap") == 0) {
        snprintf(root, sizeof root, "%s" PLAT_SEP_S ".." PLAT_SEP_S "disks", g_dir);
        walk_files(root, ".." PLAT_SEP_S "disks", strcmp(kind, "diskmap") == 0, 0, &b, &count);
    } else {
        sb_free(&b);
        http_error(r, 400, "kind= must be rom, disk, diskmap or cart");
        return;
    }
    sb_puts(&b, "\n]}");
    http_json(r, 200, sb_take(&b));
}

#ifdef _WIN32
static void get_host(http_resp_t *r) {
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"platform\": \"windows\", \"com_ports\": [");
    HKEY k;
    int n = 0;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0,
                      KEY_READ, &k) == ERROR_SUCCESS) {
        for (DWORD i = 0;; i++) {
            char vname[256], data[64];
            DWORD vl = sizeof vname, dl = sizeof data - 1, type;
            if (RegEnumValueA(k, i, vname, &vl, NULL, &type, (BYTE *)data, &dl) != ERROR_SUCCESS)
                break;
            if (type != REG_SZ) continue;
            data[dl] = 0;
            if (n++) sb_puts(&b, ", ");
            sb_jstr(&b, data);
        }
        RegCloseKey(k);
    }
    sb_puts(&b, "], \"midi_out\": [");
    UINT nd = midiOutGetNumDevs();
    for (UINT i = 0; i < nd; i++) {
        MIDIOUTCAPSA caps;
        if (midiOutGetDevCapsA(i, &caps, sizeof caps) != MMSYSERR_NOERROR) continue;
        sb_printf(&b, "%s{\"index\": %u, \"name\": ", i ? ", " : "", i);
        sb_jstr(&b, caps.szPname);
        sb_puts(&b, "}");
    }
    sb_puts(&b, "]}");
    http_json(r, 200, sb_take(&b));
}
#else
/* Serial ports: the USB adapters (/dev/ttyUSBn, FTDI/CP210x/CH341/PL2303)
 * and USB CDC devices (/dev/ttyACMn). /dev/ttySn is left out: Linux makes
 * 4 to 32 of them whether or not the PC has the hardware. MIDI outputs:
 * none until the Linux MIDI backend exists (LINUX_PORT.md 6.7). */
static int str_cmp(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}
static void get_host(http_resp_t *r) {
    char *names[256];
    int n = 0;
    DIR *d = opendir("/dev");
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && n < 256)
            if (!strncmp(e->d_name, "ttyUSB", 6) || !strncmp(e->d_name, "ttyACM", 6)) {
                char full[300];
                snprintf(full, sizeof full, "/dev/%s", e->d_name);
                names[n++] = _strdup(full);
            }
        closedir(d);
    }
    qsort(names, (size_t)n, sizeof names[0], str_cmp);
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"platform\": \"linux\", \"com_ports\": [");
    for (int i = 0; i < n; i++) {
        if (i) sb_puts(&b, ", ");
        sb_jstr(&b, names[i]);
        free(names[i]);
    }
    sb_puts(&b, "], \"midi_out\": []}");
    http_json(r, 200, sb_take(&b));
}
#endif

/* POST /api/docs: open the HTML manuals' index in the browser. They sit in
 * docs\ beside cpmemu.exe (the package) or docs-html\ above it (the dev
 * tree). The editor opens them itself: a page served from http:// can't
 * link to file:// pages. */
static void post_docs(http_resp_t *r) {
    char dir[MAX_PATH], file[MAX_PATH + 16];
    snprintf(dir, sizeof dir, "%s", g_exe);
    char *s = strrchr(dir, PLAT_SEP);
    if (s) *s = 0;
    if (!docs_find(dir, dir, sizeof dir)) {
        http_error(r, 404, "no HTML docs found (docs" PLAT_SEP_S "index.html beside cpmemu" PLAT_EXE ")");
        return;
    }
    snprintf(file, sizeof file, "%s" PLAT_SEP_S "index.html", dir);
    if (docs_open(file, NULL) != 0) {
        http_error(r, 500, "could not open a web browser");
        return;
    }
    sb_t b; sb_init(&b);
    sb_puts(&b, "{\"opened\": ");
    sb_jstr(&b, file);
    sb_puts(&b, "}");
    http_json(r, 200, sb_take(&b));
}

static void get_static(const http_req_t *q, http_resp_t *r) {
    const char *path = strcmp(q->path, "/") == 0 ? "/index.html" : q->path;
    for (int i = 0; i < g_ui_nfiles; i++)
        if (strcmp(g_ui_files[i].path, path) == 0) {
            r->status = 200;
            r->ctype = g_ui_files[i].ctype;
            r->body = (char *)g_ui_files[i].data;
            r->len = g_ui_files[i].len;
            r->static_body = 1;
            return;
        }
    http_error(r, 404, "not found");
}

/* ---- Dispatch ------------------------------------------------------------- */

/* Loopback only, and only our own pages: a Host other than ours is DNS
 * rebinding, an Origin other than ours is another site's page. */
static int trusted(const http_req_t *q) {
    char a[64], b[64];
    snprintf(a, sizeof a, "127.0.0.1:%d", g_port);
    snprintf(b, sizeof b, "localhost:%d", g_port);
    if (_stricmp(q->host, a) != 0 && _stricmp(q->host, b) != 0) return 0;
    if (q->origin[0]) {
        char oa[80], ob[80];
        snprintf(oa, sizeof oa, "http://%s", a);
        snprintf(ob, sizeof ob, "http://%s", b);
        if (_stricmp(q->origin, oa) != 0 && _stricmp(q->origin, ob) != 0) return 0;
    }
    return 1;
}

void api_handle(const http_req_t *q, http_resp_t *r) {
    int get  = strcmp(q->method, "GET") == 0 || strcmp(q->method, "HEAD") == 0;
    int post = strcmp(q->method, "POST") == 0;
    if (!trusted(q)) { http_error(r, 403, "forbidden"); return; }
    if (post && _strnicmp(q->ctype, "application/json", 16) != 0) {
        http_error(r, 415, "POST bodies must be application/json");
        return;
    }
    const char *p = q->path;
    if (strncmp(p, "/api/", 5) != 0) {
        if (get) get_static(q, r); else http_error(r, 405, "method not allowed");
        return;
    }
    if      (get  && !strcmp(p, "/api/schema"))   {
        r->status = 200; r->ctype = "application/json";
        r->body = g_schema; r->len = strlen(g_schema); r->static_body = 1;
    }
    else if (get  && !strcmp(p, "/api/profiles")) get_profiles(r);
    else if (get  && !strcmp(p, "/api/profile"))  get_profile(q, r);
    else if (get  && !strcmp(p, "/api/files"))    get_files(q, r);
    else if (get  && !strcmp(p, "/api/host"))     get_host(r);
    else if (get  && !strcmp(p, "/api/ping"))     {      /* the page's "still here?" */
        static const char pong[] = "{\"ok\": true}";
        r->status = 200; r->ctype = "application/json";
        r->body = (char *)pong; r->len = sizeof pong - 1; r->static_body = 1;
    }
    else if (post && !strcmp(p, "/api/validate")) post_validate(q, r);
    else if (post && !strcmp(p, "/api/save"))     post_save(q, r);
    else if (post && !strcmp(p, "/api/new"))      post_new(q, r);
    else if (post && !strcmp(p, "/api/docs"))     post_docs(r);
    else http_error(r, 404, "no such endpoint (or wrong method)");
}

/* ---- --roundtrip ------------------------------------------------------------ */

int api_roundtrip(const char *dir) {
    char pat[MAX_PATH];
    snprintf(pat, sizeof pat, "%s" PLAT_SEP_S "*.cnf", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) { fprintf(stderr, "no .cnf files in %s\n", dir); return 1; }
    int files = 0, bad = 0;
    do {
        char path[2 * MAX_PATH];
        snprintf(path, sizeof path, "%s" PLAT_SEP_S "%s", dir, fd.cFileName);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        sb_t raw; sb_init(&raw);
        char chunk[4096];
        size_t got;
        while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) sb_putn(&raw, chunk, got);
        fclose(f);
        cnf_file_t *m = cnf_load_file(path, dir);
        size_t len = 0;
        char *out = m ? cnf_serialize(m, &len) : NULL;
        int same = out && len == raw.n && (len == 0 || memcmp(out, raw.p, len) == 0);
        if (!same) {
            size_t at = 0;
            while (out && at < len && at < raw.n && out[at] == raw.p[at]) at++;
            printf("roundtrip: %-28s DIFFERS at byte %zu\n", fd.cFileName, at);
            bad++;
        }
        files++;
        free(out);
        cnf_free_file(m);
        sb_free(&raw);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    printf("roundtrip: %d file(s), %d byte-identical, %d differ\n", files, files - bad, bad);
    return bad ? 1 : 0;
}
