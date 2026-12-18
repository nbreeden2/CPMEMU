/* cnf.c - comment-preserving line model of .cnf profiles (see cnf.h). */

#include "cnf.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "plat.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CNF_MAX_INCLUDE_DEPTH 8         /* = config.c */

static char *dupn(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) exit(3);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}
static char *str_dup(const char *s) { return dupn(s, strlen(s)); }

static int is_ws(char c) { return c == ' ' || c == '\t'; }

/* ---- One line ------------------------------------------------------------ */

char *cnf_resolve_key(const char *raw, const char *prefix) {
    size_t pl = strlen(prefix), rl = strlen(raw);
    int has = pl && _strnicmp(raw, prefix, pl) == 0;
    char *k = (char *)malloc(pl + rl + 1);
    if (!k) exit(3);
    if (pl && !has) { memcpy(k, prefix, pl); memcpy(k + pl, raw, rl + 1); }
    else memcpy(k, raw, rl + 1);
    for (char *q = k; *q; q++) *q = (char)toupper((unsigned char)*q);
    return k;
}

/* Classify line l (its text set), given the active section prefix, which
 * a [SECTION] line updates. Mirrors config.c parse_one(). */
static void classify(cnf_line_t *l, char section[64]) {
    const char *t = l->text;
    int n = (int)strlen(t);
    int s = 0, e = n;
    while (s < e && is_ws(t[s])) s++;
    while (e > s && (is_ws(t[e - 1]) || t[e - 1] == '\r')) e--;

    free(l->full_key); l->full_key = NULL;
    free(l->include);  l->include = NULL;
    l->key_s = l->key_e = l->val_s = l->val_e = l->cmt_s = -1;
    strcpy(l->section, section);

    if (s == e) { l->kind = LK_BLANK; return; }
    if (t[s] == '#' || t[s] == ';') { l->kind = LK_COMMENT; return; }

    /* INCLUDE <path>: the word, then space or end. */
    if (e - s >= 7 && _strnicmp(t + s, "INCLUDE", 7) == 0 &&
        (s + 7 == e || is_ws(t[s + 7]))) {
        int a = s + 7;
        while (a < e && is_ws(t[a])) a++;
        int b = e;
        for (int i = a + 1; i < e; i++)          /* inline comment */
            if ((t[i] == '#' || t[i] == ';') && is_ws(t[i - 1])) { b = i; break; }
        while (b > a && is_ws(t[b - 1])) b--;
        l->kind = LK_INCLUDE;
        l->include = dupn(t + a, (size_t)(b - a));
        return;
    }

    if (t[s] == '[') {
        const char *close = memchr(t + s, ']', (size_t)(e - s));
        if (!close) { l->kind = LK_INVALID; return; }
        int a = s + 1, b = (int)(close - t);
        while (a < b && is_ws(t[a])) a++;
        while (b > a && is_ws(t[b - 1])) b--;
        if (b - a + 2 > 64) { l->kind = LK_INVALID; return; }
        for (int i = 0; i < b - a; i++)
            section[i] = (char)toupper((unsigned char)t[a + i]);
        if (b > a) { section[b - a] = '_'; section[b - a + 1] = 0; }
        else section[0] = 0;
        l->kind = LK_SECTION;
        return;
    }

    const char *eq = memchr(t + s, '=', (size_t)(e - s));
    if (!eq) { l->kind = LK_INVALID; return; }
    int q = (int)(eq - t);
    int ke = q;
    while (ke > s && is_ws(t[ke - 1])) ke--;
    l->kind  = LK_KEY;
    l->key_s = s;
    l->key_e = ke;
    int vs = q + 1;
    while (vs < e && is_ws(t[vs])) vs++;
    int ve = e;
    for (int i = vs + 1; i < e; i++)              /* not the first char */
        if ((t[i] == '#' || t[i] == ';') && is_ws(t[i - 1])) {
            l->cmt_s = i;
            ve = i;
            while (ve > vs && is_ws(t[ve - 1])) ve--;
            break;
        }
    l->val_s = vs;
    l->val_e = ve;
    char *raw = dupn(t + s, (size_t)(ke - s));
    l->full_key = cnf_resolve_key(raw, section);
    free(raw);
}

static void reclassify_file(cnf_file_t *f) {
    char section[64] = "";
    for (int i = 0; i < f->n; i++) classify(&f->lines[i], section);
}

/* ---- Files --------------------------------------------------------------- */

static void insert_line(cnf_file_t *f, int at, const char *text) {
    if (f->n == f->cap) {
        f->cap = f->cap ? f->cap * 2 : 64;
        f->lines = (cnf_line_t *)realloc(f->lines, (size_t)f->cap * sizeof *f->lines);
        if (!f->lines) exit(3);
    }
    memmove(&f->lines[at + 1], &f->lines[at], (size_t)(f->n - at) * sizeof *f->lines);
    memset(&f->lines[at], 0, sizeof f->lines[at]);
    f->lines[at].text = str_dup(text);
    /* A new line takes the file's own line ending (no mixed endings);
     * CRLF for a file that has none yet. Loading overwrites this. */
    const char *eol = "\r\n";
    for (int i = 0; i < f->n; i++)
        if (i != at && f->lines[i].eol[0]) { eol = f->lines[i].eol; break; }
    if (at < f->n && f->lines[at + 1].eol[0]) eol = f->lines[at + 1].eol;
    strcpy(f->lines[at].eol, eol);
    f->n++;
}

static void delete_line(cnf_file_t *f, int at) {
    cnf_line_t *l = &f->lines[at];
    free(l->text); free(l->full_key); free(l->include);
    memmove(&f->lines[at], &f->lines[at + 1], (size_t)(f->n - at - 1) * sizeof *f->lines);
    f->n--;
}

static uint64_t file_mtime(const char *path) {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExA(path, GetFileExInfoStandard, &a)) return 0;
    return ((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) | a.ftLastWriteTime.dwLowDateTime;
#else
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (uint64_t)st.st_mtim.tv_sec * 1000000000u + (uint64_t)st.st_mtim.tv_nsec;
#endif
}

static char *full_path(const char *p) {
    char buf[MAX_PATH];
    DWORD n = GetFullPathNameA(p, sizeof buf, buf, NULL);
    if (n == 0 || n >= sizeof buf) return str_dup(p);
    return str_dup(buf);
}

/* Path of `p` relative to dir, if inside it ("x.cnf", "sub\x.cnf"). */
static const char *inside(const char *p, const char *dir) {
    size_t n = strlen(dir);
    if (_strnicmp(p, dir, n) == 0 && (p[n] == '\\' || p[n] == '/')) return p + n + 1;
    return NULL;
}

cnf_file_t *cnf_load_file(const char *path, const char *profiles_dir) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    sb_t b; sb_init(&b);
    char chunk[4096];
    size_t got;
    while ((got = fread(chunk, 1, sizeof chunk, fp)) > 0) sb_putn(&b, chunk, got);
    fclose(fp);

    cnf_file_t *f = (cnf_file_t *)calloc(1, sizeof *f);
    if (!f) exit(3);
    f->path = full_path(path);
    char *dir = full_path(profiles_dir);
    const char *rel = inside(f->path, dir);
    f->writable = rel != NULL;
    f->rel = str_dup(rel ? rel : f->path);
    free(dir);
    f->mtime = file_mtime(f->path);

    const char *s = b.p ? b.p : "", *end = s + b.n;
    while (s < end) {
        const char *nl = memchr(s, '\n', (size_t)(end - s));
        const char *te = nl ? nl : end;
        int crlf = nl && te > s && te[-1] == '\r';
        char *text = dupn(s, (size_t)(te - s - crlf));
        insert_line(f, f->n, text);
        free(text);
        strcpy(f->lines[f->n - 1].eol, nl ? (crlf ? "\r\n" : "\n") : "");
        s = nl ? nl + 1 : end;
    }
    sb_free(&b);
    reclassify_file(f);
    return f;
}

void cnf_free_file(cnf_file_t *f) {
    if (!f) return;
    for (int i = 0; i < f->n; i++) {
        free(f->lines[i].text); free(f->lines[i].full_key); free(f->lines[i].include);
    }
    free(f->lines); free(f->path); free(f->rel);
    free(f);
}

char *cnf_serialize(const cnf_file_t *f, size_t *len) {
    sb_t b; sb_init(&b);
    for (int i = 0; i < f->n; i++) {
        sb_puts(&b, f->lines[i].text);
        sb_puts(&b, f->lines[i].eol);
    }
    if (len) *len = b.n;
    return sb_take(&b);
}

/* ---- Profiles ------------------------------------------------------------ */

char *cnf_include_path(const cnf_file_t *from, const char *inc) {
    if ((inc[0] && inc[1] == ':') || inc[0] == '\\' || inc[0] == '/') return full_path(inc);
    const char *sep = NULL;
    for (const char *q = from->path; *q; q++) if (*q == '\\' || *q == '/') sep = q;
    size_t dl = sep ? (size_t)(sep - from->path) + 1 : 0;
    char *j = (char *)malloc(dl + strlen(inc) + 1);
    if (!j) exit(3);
    memcpy(j, from->path, dl);
    strcpy(j + dl, inc);
    char *fp = full_path(j);
    free(j);
    return fp;
}

static cnf_file_t *find_path(const cnf_profile_t *p, const char *path) {
    for (int i = 0; i < p->nfiles; i++)
        if (_stricmp(p->files[i]->path, path) == 0) return p->files[i];
    return NULL;
}

static int load_tree(cnf_profile_t *p, cnf_file_t *f, int depth, char *err, size_t errlen) {
    if (depth > CNF_MAX_INCLUDE_DEPTH) {
        snprintf(err, errlen, "INCLUDE nesting deeper than %d at %s",
                 CNF_MAX_INCLUDE_DEPTH, f->rel);
        return -1;
    }
    for (int i = 0; i < f->n; i++) {
        if (f->lines[i].kind != LK_INCLUDE || !f->lines[i].include[0]) continue;
        char *ip = cnf_include_path(f, f->lines[i].include);
        cnf_file_t *g = find_path(p, ip);
        if (!g) {
            g = cnf_load_file(ip, p->dir);
            if (!g) {
                snprintf(err, errlen, "%s line %d: INCLUDE file not found: %s",
                         f->rel, i + 1, f->lines[i].include);
                free(ip);
                return -1;
            }
            p->files = (cnf_file_t **)realloc(p->files,
                                              (size_t)(p->nfiles + 1) * sizeof *p->files);
            if (!p->files) exit(3);
            p->files[p->nfiles++] = g;
            if (load_tree(p, g, depth + 1, err, errlen) < 0) { free(ip); return -1; }
        }
        free(ip);
    }
    return 0;
}

cnf_profile_t *cnf_load_profile(const char *dir, const char *name, char *err, size_t errlen) {
    char path[MAX_PATH];
    snprintf(path, sizeof path, "%s" PLAT_SEP_S "%s.cnf", dir, name);
    cnf_file_t *top = cnf_load_file(path, dir);
    if (!top) { snprintf(err, errlen, "profile not found: %s.cnf", name); return NULL; }
    cnf_profile_t *p = (cnf_profile_t *)calloc(1, sizeof *p);
    if (!p) exit(3);
    p->dir = full_path(dir);
    p->files = (cnf_file_t **)malloc(sizeof *p->files);
    if (!p->files) exit(3);
    p->files[0] = top;
    p->nfiles = 1;
    if (load_tree(p, top, 0, err, errlen) < 0) { cnf_free_profile(p); return NULL; }
    return p;
}

void cnf_free_profile(cnf_profile_t *p) {
    if (!p) return;
    for (int i = 0; i < p->nfiles; i++) cnf_free_file(p->files[i]);
    free(p->files); free(p->dir);
    free(p);
}

cnf_file_t *cnf_find_file(const cnf_profile_t *p, const char *rel) {
    for (int i = 0; i < p->nfiles; i++)
        if (_stricmp(p->files[i]->rel, rel) == 0) return p->files[i];
    return NULL;
}

/* Walk keys in parse order (INCLUDEs spliced in, like config.c). */
typedef void (*visit_fn)(cnf_file_t *f, int line, void *ctx);
static void walk(const cnf_profile_t *p, cnf_file_t *f, int depth, visit_fn fn, void *ctx) {
    if (depth > CNF_MAX_INCLUDE_DEPTH) return;
    for (int i = 0; i < f->n; i++) {
        if (f->lines[i].kind == LK_KEY) fn(f, i, ctx);
        else if (f->lines[i].kind == LK_INCLUDE && f->lines[i].include[0]) {
            char *ip = cnf_include_path(f, f->lines[i].include);
            cnf_file_t *g = find_path(p, ip);
            free(ip);
            if (g) walk(p, g, depth + 1, fn, ctx);
        }
    }
}

typedef struct { const char *key; cnf_ref_t ref; int found; } eff_ctx_t;
static void eff_visit(cnf_file_t *f, int line, void *c) {
    eff_ctx_t *e = (eff_ctx_t *)c;
    if (_stricmp(f->lines[line].full_key, e->key) == 0) {
        e->ref.file = f; e->ref.line = line; e->found = 1;
    }
}

int cnf_effective(const cnf_profile_t *p, const char *key, cnf_ref_t *out) {
    eff_ctx_t e = { key, { NULL, -1 }, 0 };
    walk(p, p->files[0], 0, eff_visit, &e);
    if (e.found && out) *out = e.ref;
    return e.found;
}

/* ---- Companion command comments (COMPANIONS.md section 9) ---------------- */

static int is_cmd_comment(const char *t) {
    while (is_ws(*t)) t++;
    return t[0] == '#' && t[1] == '>';
}

/* The lines `f` would have: no "#>" lines, then each command after the
 * line that holds its key's effective definition. new_at[k] = the text of
 * line k, owned by f or by cmds (not copied). */
static int planned(const cnf_profile_t *p, const cnf_file_t *f, const char *const *keys,
                   const char *const *cmds, int n, const char **out, char **made) {
    int *at = (int *)malloc((size_t)(n ? n : 1) * sizeof *at);
    if (!at) exit(3);
    for (int i = 0; i < n; i++) {
        cnf_ref_t r;
        at[i] = cnf_effective(p, keys[i], &r) && r.file == f ? r.line : -1;
    }
    int m = 0;
    for (int j = 0; j < f->n; j++) {
        if (is_cmd_comment(f->lines[j].text)) continue;
        out[m++] = f->lines[j].text;
        for (int i = 0; i < n; i++)
            if (at[i] == j) out[m++] = made[i];
    }
    free(at);
    return m;
}

/* Two lines the same, except that "#>" command lines may differ in a
 * program's ".exe" and in \ vs / (cpmemu's cmd_canon does the same): a
 * profile written on Windows isn't rewritten just for opening on Linux. */
static int same_line(const char *a, const char *b) {
    if (!is_cmd_comment(a) || !is_cmd_comment(b)) return strcmp(a, b) == 0;
    for (;;) {
        if (*a == '.' && _strnicmp(a, ".exe", 4) == 0 && (a[4] == ' ' || !a[4])) a += 4;
        if (*b == '.' && _strnicmp(b, ".exe", 4) == 0 && (b[4] == ' ' || !b[4])) b += 4;
        char ca = *a == '\\' ? '/' : *a, cb = *b == '\\' ? '/' : *b;
        if (ca != cb) return 0;
        if (!ca) return 1;
        a++; b++;
    }
}

int cnf_set_commands(cnf_profile_t *p, const char *const *keys, const char *const *cmds,
                     int n) {
    char **made = (char **)calloc((size_t)(n ? n : 1), sizeof *made);
    if (!made) exit(3);
    for (int i = 0; i < n; i++) {
        size_t len = strlen(cmds[i]) + 4;
        made[i] = (char *)malloc(len);
        if (!made[i]) exit(3);
        snprintf(made[i], len, "#> %s", cmds[i]);
    }
    int changed = 0;
    for (int fi = 0; fi < p->nfiles; fi++) {
        cnf_file_t *f = p->files[fi];
        if (!f->writable) continue;
        const char **want = (const char **)malloc((size_t)(f->n + n + 1) * sizeof *want);
        if (!want) exit(3);
        int m = planned(p, f, keys, cmds, n, want, made);
        int same = m == f->n;
        for (int j = 0; same && j < m; j++) same = same_line(want[j], f->lines[j].text);
        free(want);
        if (same) continue;

        /* Take the old ones out, then put each command after its key's
         * line (found again, since the line numbers moved). Back to front
         * keeps the earlier positions valid. */
        for (int j = f->n - 1; j >= 0; j--)
            if (is_cmd_comment(f->lines[j].text)) delete_line(f, j);
        reclassify_file(f);
        for (int i = n - 1; i >= 0; i--) {
            cnf_ref_t r;
            if (!cnf_effective(p, keys[i], &r) || r.file != f) continue;
            /* After any commands already placed for the same key line. */
            int k = r.line + 1;
            insert_line(f, k, made[i]);
        }
        reclassify_file(f);
        f->dirty = 1;
        changed++;
    }
    for (int i = 0; i < n; i++) free(made[i]);
    free(made);
    return changed;
}

/* ---- Edits --------------------------------------------------------------- */

/* A value cpmemu reads back exactly: printable ASCII, no surrounding
 * spaces, nothing the parser would take as an inline comment. */
static const char *bad_value(const char *v) {
    size_t n = strlen(v);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)v[i];
        if (c < 0x20 || c > 0x7E) return "values must be printable ASCII";
        if ((c == '#' || c == ';') && i > 0 && is_ws(v[i - 1]))
            return "a space before # or ; would start a comment";
    }
    if (n && (is_ws(v[0]) || is_ws(v[n - 1]))) return "no leading or trailing spaces";
    return NULL;
}

static int last_key_line(const cnf_file_t *f, const char *key) {
    int at = -1;
    for (int i = 0; i < f->n; i++)
        if (f->lines[i].kind == LK_KEY && _stricmp(f->lines[i].full_key, key) == 0) at = i;
    return at;
}

static void replace_value(cnf_file_t *f, int i, const char *value) {
    cnf_line_t *l = &f->lines[i];
    const char *t = l->text;
    int vs = l->val_s, ve = l->val_e;
    int oldlen = ve - vs, newlen = (int)strlen(value);
    sb_t b; sb_init(&b);
    sb_putn(&b, t, (size_t)vs);
    if (vs > 0 && t[vs - 1] == '=' && newlen) sb_puts(&b, " ");   /* "KEY =" */
    sb_puts(&b, value);
    if (l->cmt_s >= 0) {
        /* Keep the inline comment's column where the value allows. */
        int gap = l->cmt_s - ve - (newlen - oldlen);
        if (gap < 1) gap = 1;
        for (int k = 0; k < gap; k++) sb_putn(&b, " ", 1);
        sb_puts(&b, t + l->cmt_s);
    } else {
        sb_puts(&b, t + ve);
    }
    free(l->text);
    l->text = sb_take(&b);
}

/* "KEY = value" laid out like `like` (indent, key column, '=' spacing). */
static char *format_key(const char *raw_key, const char *value, const cnf_line_t *like) {
    sb_t b; sb_init(&b);
    if (like && like->kind == LK_KEY) {
        const char *t = like->text;
        const char *eq = strchr(t + like->key_e, '=');
        int eqcol = eq ? (int)(eq - t) : like->key_e + 1;
        sb_putn(&b, t, (size_t)like->key_s);                       /* indent */
        sb_puts(&b, raw_key);
        int pad = eqcol - like->key_s - (int)strlen(raw_key);
        if (pad < 1) pad = 1;
        for (int k = 0; k < pad; k++) sb_putn(&b, " ", 1);
        sb_puts(&b, "=");
        int sp = eq ? like->val_s - eqcol - 1 : 1;
        if (sp < 1) sp = 1;
        for (int k = 0; k < sp; k++) sb_putn(&b, " ", 1);
    } else {
        sb_puts(&b, raw_key);
        sb_puts(&b, " = ");
    }
    sb_puts(&b, value);
    return sb_take(&b);
}

/* The key as written inside section `sec` ("SIO2_"): bare if it carries
 * that prefix; NULL if it can't be written there (config.c would add the
 * prefix to it). */
static const char *raw_in_section(const char *key, const char *sec) {
    size_t n = strlen(sec);
    if (!n) return key;
    return _strnicmp(key, sec, n) == 0 ? key + n : NULL;
}

static int insert_key(cnf_file_t *f, const char *key, const char *value,
                      cnf_group_fn group_of, void *ctx) {
    const char *group = group_of ? group_of(key, ctx) : NULL;

    /* 1. After the last key of the same card instance whose section can
     *    hold this key. */
    int anchor = -1;
    if (group)
        for (int i = 0; i < f->n; i++) {
            const cnf_line_t *l = &f->lines[i];
            if (l->kind != LK_KEY || !raw_in_section(key, l->section)) continue;
            const char *g = group_of(l->full_key, ctx);
            if (g && strcmp(g, group) == 0) anchor = i;
        }
    if (anchor >= 0) {
        const cnf_line_t *l = &f->lines[anchor];
        char *text = format_key(raw_in_section(key, l->section), value, l);
        insert_line(f, anchor + 1, text);
        free(text);
        return 0;
    }

    /* 2. Inside a [SECTION] whose prefix the key carries: after its last
     *    non-blank line. */
    int best = -1;
    size_t bestlen = 0;
    for (int i = 0; i < f->n; i++)
        if (f->lines[i].kind == LK_SECTION) {
            char sec[64] = "";
            classify(&f->lines[i], sec);        /* sec = this header's prefix */
            size_t n = strlen(sec);
            if (n && n > bestlen && _strnicmp(key, sec, n) == 0) { best = i; bestlen = n; }
        }
    if (best >= 0) {
        int end = best;
        const cnf_line_t *like = NULL;
        for (int i = best + 1; i < f->n && f->lines[i].kind != LK_SECTION; i++) {
            if (f->lines[i].kind != LK_BLANK) end = i;
            if (f->lines[i].kind == LK_KEY) like = &f->lines[i];
        }
        char *text = format_key(key + bestlen, value, like);
        insert_line(f, end + 1, text);
        free(text);
        return 0;
    }

    /* 3. The flat part of the file: before the first [SECTION] (and the
     *    comments directly above it), else at the end. */
    int at = f->n, first_sec = -1;
    for (int i = 0; i < f->n; i++)
        if (f->lines[i].kind == LK_SECTION) { first_sec = i; break; }
    if (first_sec >= 0) {
        at = first_sec;
        while (at > 0 && f->lines[at - 1].kind == LK_COMMENT) at--;
        while (at > 0 && f->lines[at - 1].kind == LK_BLANK) at--;
    } else {
        while (at > 0 && f->lines[at - 1].kind == LK_BLANK) at--;
    }
    const cnf_line_t *like = NULL;
    for (int i = 0; i < at; i++)
        if (f->lines[i].kind == LK_KEY && !f->lines[i].section[0]) like = &f->lines[i];
    if (at > 0 && !f->lines[at - 1].eol[0]) {
        const char *eol = "\r\n";
        for (int i = 0; i < f->n; i++) if (f->lines[i].eol[0]) { eol = f->lines[i].eol; break; }
        strcpy(f->lines[at - 1].eol, eol);
    }
    char *text = format_key(key, value, like);
    insert_line(f, at, text);
    free(text);
    return 0;
}

/* The file holding the last (parse-order) key of `group`: a new key goes
 * where its card's block is, even when that block is in an INCLUDE. */
typedef struct { const char *group; cnf_group_fn fn; void *ctx; cnf_file_t *file; } grp_ctx_t;
static void grp_visit(cnf_file_t *f, int line, void *c) {
    grp_ctx_t *g = (grp_ctx_t *)c;
    const char *k = g->fn(f->lines[line].full_key, g->ctx);
    if (k && strcmp(k, g->group) == 0 && f->writable) g->file = f;
}

int cnf_set(cnf_profile_t *p, cnf_file_t *target, const char *key, const char *value,
            cnf_group_fn group_of, void *ctx, char *err, size_t errlen) {
    const char *why = bad_value(value);
    if (why) { snprintf(err, errlen, "%s: %s", key, why); return -1; }
    int line = -1;
    if (!target) {
        cnf_ref_t r;
        if (cnf_effective(p, key, &r)) {
            target = r.file;
            line = r.line;
        } else {
            target = p->files[0];
            const char *group = group_of ? group_of(key, ctx) : NULL;
            if (group) {
                grp_ctx_t g = { group, group_of, ctx, NULL };
                walk(p, p->files[0], 0, grp_visit, &g);
                if (g.file) target = g.file;
            }
        }
    } else {
        line = last_key_line(target, key);
    }
    if (!target->writable) {
        snprintf(err, errlen, "%s: %s is outside the profiles folder", key, target->rel);
        return -1;
    }
    if (line >= 0) replace_value(target, line, value);
    else insert_key(target, key, value, group_of, ctx);
    reclassify_file(target);
    target->dirty = 1;
    return 0;
}

int cnf_remove(cnf_profile_t *p, cnf_file_t *target, const char *key, char *err, size_t errlen) {
    if (!target) {
        cnf_ref_t r;
        if (!cnf_effective(p, key, &r)) { snprintf(err, errlen, "%s is not set", key); return -1; }
        target = r.file;
    }
    if (!target->writable) {
        snprintf(err, errlen, "%s: %s is outside the profiles folder", key, target->rel);
        return -1;
    }
    int removed = 0;
    for (int i = target->n - 1; i >= 0; i--)
        if (target->lines[i].kind == LK_KEY && _stricmp(target->lines[i].full_key, key) == 0) {
            delete_line(target, i);
            removed++;
        }
    if (!removed) { snprintf(err, errlen, "%s is not set in %s", key, target->rel); return -1; }
    reclassify_file(target);
    target->dirty = 1;
    return 0;
}

/* ---- JSON ---------------------------------------------------------------- */

static const char *kind_name(line_kind_t k) {
    static const char *n[] = { "blank", "comment", "section", "include", "key", "invalid" };
    return n[k];
}

typedef struct { sb_t *out; int first; const cnf_profile_t *p; } keys_ctx_t;
static void keys_visit(cnf_file_t *f, int line, void *c) {
    keys_ctx_t *k = (keys_ctx_t *)c;
    cnf_ref_t r;
    /* Emit each key once, at its effective definition. */
    if (!cnf_effective(k->p, f->lines[line].full_key, &r) || r.file != f || r.line != line) return;
    const cnf_line_t *l = &f->lines[line];
    char *v = dupn(l->text + l->val_s, (size_t)(l->val_e - l->val_s));
    sb_puts(k->out, k->first ? "\n    " : ",\n    ");
    sb_puts(k->out, "{\"key\": "); sb_jstr(k->out, l->full_key);
    sb_puts(k->out, ", \"value\": "); sb_jstr(k->out, v);
    sb_puts(k->out, ", \"file\": "); sb_jstr(k->out, f->rel);
    sb_printf(k->out, ", \"line\": %d}", line + 1);
    free(v);
    k->first = 0;
}

void cnf_profile_json(const cnf_profile_t *p, sb_t *out) {
    sb_puts(out, "{\n  \"files\": [");
    for (int i = 0; i < p->nfiles; i++) {
        const cnf_file_t *f = p->files[i];
        sb_puts(out, i ? ",\n    {" : "\n    {");
        sb_puts(out, "\"file\": "); sb_jstr(out, f->rel);
        sb_printf(out, ", \"mtime\": \"%llu\", \"writable\": %s, \"lines\": [",
                  (unsigned long long)f->mtime, f->writable ? "true" : "false");
        for (int j = 0; j < f->n; j++) {
            const cnf_line_t *l = &f->lines[j];
            sb_puts(out, j ? ",\n      {" : "\n      {");
            sb_printf(out, "\"n\": %d, \"kind\": \"%s\", \"text\": ", j + 1, kind_name(l->kind));
            sb_jstr(out, l->text);
            if (l->kind == LK_KEY) {
                char *rk = dupn(l->text + l->key_s, (size_t)(l->key_e - l->key_s));
                char *v  = dupn(l->text + l->val_s, (size_t)(l->val_e - l->val_s));
                sb_puts(out, ", \"key\": "); sb_jstr(out, l->full_key);
                sb_puts(out, ", \"raw_key\": "); sb_jstr(out, rk);
                sb_puts(out, ", \"value\": "); sb_jstr(out, v);
                sb_puts(out, ", \"comment\": ");
                sb_jstr(out, l->cmt_s >= 0 ? l->text + l->cmt_s : NULL);
                free(rk); free(v);
            }
            if (l->kind == LK_INCLUDE) { sb_puts(out, ", \"include\": "); sb_jstr(out, l->include); }
            if (l->section[0]) {
                char sec[64];
                strcpy(sec, l->section);
                sec[strlen(sec) - 1] = 0;           /* drop the '_' */
                sb_puts(out, ", \"section\": "); sb_jstr(out, sec);
            }
            sb_puts(out, "}");
        }
        sb_puts(out, "\n    ]}");
    }
    sb_puts(out, "\n  ],\n  \"keys\": [");
    keys_ctx_t k = { out, 1, p };
    walk(p, p->files[0], 0, keys_visit, &k);
    sb_puts(out, "\n  ]\n}");
}
