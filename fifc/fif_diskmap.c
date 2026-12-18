/* fif_diskmap.c — load a diskmap.json and mount drives.
 *
 * Mirrors fifDirSrv 0.2.0 drive.py load()+process() (sans JSON lib / timer /
 * observer). LOCAL USE ONLY (see README.md).
 */

#include "fif_diskmap.h"
#include "fif_os.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dirent.h>
#include <strings.h>
#endif

int fif_stat_ci(char *path, size_t pathsz, struct stat *st) {
    if (stat(path, st) == 0) return 0;
#ifndef _WIN32
    char dir[600];
    snprintf(dir, sizeof dir, "%s", path);
    size_t n = strlen(dir);
    while (n > 1 && dir[n - 1] == '/') dir[--n] = '\0';    /* trailing / */
    char *slash = strrchr(dir, '/');
    const char *name = slash ? slash + 1 : dir;
    const char *parent = slash ? (slash == dir ? "/" : dir) : ".";
    if (slash) *slash = '\0';
    DIR *d = opendir(parent);
    if (!d) return -1;
    struct dirent *e;
    char found[600] = "";
    while ((e = readdir(d)) != NULL) {
        if (strcasecmp(e->d_name, name) == 0) {
            if (slash) snprintf(found, sizeof found, "%s/%s",
                                slash == dir ? "" : dir, e->d_name);
            else       snprintf(found, sizeof found, "%s", e->d_name);
            break;
        }
    }
    closedir(d);
    if (!found[0] || strlen(found) >= pathsz || stat(found, st) != 0) return -1;
    memcpy(path, found, strlen(found) + 1);
    return 0;
#else
    (void)pathsz;
    return -1;
#endif
}

int fif_drive_letter_unit(char letter) {
    switch (letter) {
    case 'A': case 'a': return 1;
    case 'B': case 'b': return 2;
    case 'C': case 'c': return 4;
    case 'D': case 'd': return 8;
    case 'I': case 'i': return 15;
    default: return 0;
    }
}

/* Read a JSON string starting at *p (which must point at the opening quote)
 * into out; advances *p past the closing quote. Handles \\, \", \/ and the
 * common \n/\t/\r escapes. Returns 0 on success, -1 on malformed input. */
static int read_jstring(const char **p, char *out, size_t outsz) {
    const char *s = *p;
    if (*s != '"') return -1;
    s++;
    size_t o = 0;
    while (*s && *s != '"') {
        char c = *s++;
        if (c == '\\' && *s) {
            char e = *s++;
            switch (e) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            case '\\': c = '\\'; break;
            case '"': c = '"'; break;
            case '/': c = '/'; break;
            default: c = e; break;   /* pass through unknown escapes */
            }
        }
        if (o < outsz - 1) out[o++] = c;
    }
    if (*s != '"') return -1;
    out[o] = '\0';
    *p = s + 1;
    return 0;
}

int fif_drivemap_load_diskmap(fif_drivemap_t *dm, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    if (sz < 0) { fclose(f); return -1; }
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -1; }
    size_t n = fread(buf, 1, (size_t)sz, f);
    buf[n] = '\0';
    fclose(f);

    /* Directory of the diskmap file: drive paths in the map are resolved
     * relative to it (matches fdcServer running from the diskmap's folder). */
    char base[512];
    snprintf(base, sizeof base, "%s", path);
    char *sep = strrchr(base, '/');
    char *bsl = strrchr(base, '\\');
    if (bsl && (!sep || bsl > sep)) sep = bsl;
    if (sep) *sep = '\0'; else snprintf(base, sizeof base, ".");

    int mounted = 0;
    const char *p = buf;

    /* Walk "key": "value" pairs. We don't validate full JSON structure; the
     * diskmap is a flat object of single-letter keys to path strings. */
    while ((p = strchr(p, '"')) != NULL) {
        char key[8], val[300];
        if (read_jstring(&p, key, sizeof key) != 0) break;

        /* skip whitespace + ':' */
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != ':') continue;               /* not a key -> resync */
        p++;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p != '"') continue;
        if (read_jstring(&p, val, sizeof val) != 0) break;

        int unit = (key[0] && key[1] == '\0') ? fif_drive_letter_unit(key[0]) : 0;
        if (unit == 0) continue;               /* not a drive letter */

        /* resolve the drive path against the diskmap's directory */
        char resolved[600];
#ifndef _WIN32
        /* Linux: a diskmap written on Windows may use \ separators. */
        for (char *q = val; *q; q++) if (*q == '\\') *q = '/';
#endif
        int absolute = (val[0] && val[1] == ':') || val[0] == '\\' || val[0] == '/';
        if (absolute) snprintf(resolved, sizeof resolved, "%s", val);
        else          snprintf(resolved, sizeof resolved, "%s/%s", base, val);

        struct stat st;
        if (fif_stat_ci(resolved, sizeof resolved, &st) != 0) continue; /* missing -> LOCAL */

        int wprot = 0;  /* (read-only detection could use access(); skip) */
        fif_result_t r;
        if (S_ISDIR(st.st_mode))
            r = fif_mount_dir(dm, unit, resolved, wprot);
        else if (S_ISREG(st.st_mode))
            r = fif_mount_image(dm, unit, resolved, wprot);
        else
            continue;

        if (r == FIF_OK) mounted++;
    }

    free(buf);
    return mounted;
}

int fif_drivemap_reload(fif_drivemap_t *dm, const char *path) {
    fif_drivemap_close(dm);            /* unmount all, free buffers */
    fif_drivemap_init(dm);             /* reset the fixed A/B/C/D/I units */
    return fif_drivemap_load_diskmap(dm, path);
}

int fif_drivemap_save(fif_drivemap_t *dm, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;

    /* Base dir of the diskmap, derived exactly as the loader does. An image
     * that lives under it is written back RELATIVE (so the map stays portable
     * - copy the folder elsewhere and the paths still resolve); out-of-tree
     * images keep their absolute path. Separators are normalized to '/'. */
    char base[512];
    snprintf(base, sizeof base, "%s", path);
    char *sep = strrchr(base, '/');
    char *bsl = strrchr(base, '\\');
    if (bsl && (!sep || bsl > sep)) sep = bsl;
    if (sep) *sep = '\0'; else snprintf(base, sizeof base, ".");
    size_t blen = strlen(base);

    fputc('{', f);
    int first = 1;
    for (int i = 0; i < FIF_NUM_DRIVES; i++) {
        fif_drive_t *d = &dm->drives[i];
        if (d->type == FIF_DT_LOCAL || d->path[0] == '\0') continue;

        const char *outp = d->path;
        if (blen > 0 && strncmp(d->path, base, blen) == 0 &&
            (d->path[blen] == '/' || d->path[blen] == '\\')) {
            outp = d->path + blen + 1;          /* strip "<base>/" */
        }

        if (!first) fputc(',', f);
        first = 0;
        fprintf(f, " \"%c\": \"", d->drive);
        for (const char *p = outp; *p; p++) {   /* normalize '\' -> '/', JSON-escape '"' */
            char c = (*p == '\\') ? '/' : *p;
            if (c == '"') fputc('\\', f);
            fputc(c, f);
        }
        fputc('"', f);
    }
    fputs(" }\n", f);
    fclose(f);
    return 0;
}
