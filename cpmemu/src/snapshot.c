#include "snapshot.h"
#include "cpu.h"
#include "memory.h"
#include "config.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <direct.h>      /* _mkdir */
#include <sys/stat.h>    /* _stat */

/* Phase 1 snapshot format version. Bumps when the file layout
 * changes in a non-backward-compatible way. The manifest's
 * version= line carries this number; restore refuses anything it
 * doesn't understand. */
#define SNAPSHOT_VERSION 1

/* Fixed binary layout of cpu.bin (38 bytes). Format is host-
 * independent (explicit little-endian byte writes), so a snapshot
 * taken on this build will load on any future build that hasn't
 * bumped SNAPSHOT_VERSION. */
#define CPU_BIN_SIZE 38

/* ---- Path helpers ----------------------------------------------------- */

/* Build "<dir>/<name>" into out, returning out. dir may have a
 * trailing slash or backslash; the joiner inserts exactly one '/'
 * either way (Windows accepts both). */
static char *path_join(char *out, size_t cap,
                       const char *dir, const char *name) {
    size_t dlen = strlen(dir);
    int has_sep = dlen > 0 && (dir[dlen-1] == '/' || dir[dlen-1] == '\\');
    snprintf(out, cap, "%s%s%s", dir, has_sep ? "" : "/", name);
    return out;
}

/* Ensure `path` exists as a directory. Returns 0 on success or if it
 * already existed; -1 on failure (errno set). */
static int ensure_dir(const char *path) {
    if (_mkdir(path) == 0) return 0;
    if (errno == EEXIST) {
        /* Verify it's actually a directory, not a regular file. */
        struct _stat st;
        if (_stat(path, &st) == 0 && (st.st_mode & _S_IFDIR)) return 0;
        errno = ENOTDIR;
        return -1;
    }
    return -1;
}

/* ---- Little-endian write/read helpers -------------------------------- */
/* These keep the file format independent of the host's native byte
 * order even though cpmemu is currently Windows-x86 (little-endian).
 * Costs nothing on x86 and saves a round of debugging if the build
 * ever moves to a big-endian platform. */

static void put_u8 (FILE *f, uint8_t  v) { fputc(v, f); }
static void put_u16(FILE *f, uint16_t v) {
    fputc((int)(v & 0xff), f);
    fputc((int)((v >> 8) & 0xff), f);
}
static void put_u64(FILE *f, uint64_t v) {
    for (int i = 0; i < 8; i++) fputc((int)((v >> (8*i)) & 0xff), f);
}

static uint8_t get_u8(FILE *f) {
    int c = fgetc(f);
    return (uint8_t)(c < 0 ? 0 : c);
}
static uint16_t get_u16(FILE *f) {
    uint16_t lo = get_u8(f);
    uint16_t hi = get_u8(f);
    return (uint16_t)((hi << 8) | lo);
}
static uint64_t get_u64(FILE *f) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v |= ((uint64_t)get_u8(f)) << (8*i);
    }
    return v;
}

/* ---- CPU register file (de)serialization ----------------------------- */

static void write_cpu(FILE *f) {
    put_u16(f, cpu.pc);
    put_u16(f, cpu.sp);
    put_u8 (f, cpu.a);
    put_u8 (f, cpu.f);
    put_u16(f, (uint16_t)(((uint16_t)cpu.b << 8) | cpu.c));
    put_u16(f, (uint16_t)(((uint16_t)cpu.d << 8) | cpu.e));
    put_u16(f, (uint16_t)(((uint16_t)cpu.h << 8) | cpu.l));
    put_u16(f, cpu.ix);
    put_u16(f, cpu.iy);
    put_u16(f, (uint16_t)(((uint16_t)cpu.a_ << 8) | cpu.f_));
    put_u16(f, (uint16_t)(((uint16_t)cpu.b_ << 8) | cpu.c_));
    put_u16(f, (uint16_t)(((uint16_t)cpu.d_ << 8) | cpu.e_));
    put_u16(f, (uint16_t)(((uint16_t)cpu.h_ << 8) | cpu.l_));
    put_u8 (f, cpu.i);
    put_u8 (f, cpu.r);
    put_u8 (f, cpu.im);
    put_u8 (f, cpu.iff1);
    put_u8 (f, cpu.iff2);
    put_u8 (f, (uint8_t)(cpu.halted ? 1 : 0));
    put_u64(f, cpu.cycles);
}

static void read_cpu(FILE *f) {
    cpu.pc  = get_u16(f);
    cpu.sp  = get_u16(f);
    cpu.a   = get_u8(f);
    cpu.f   = get_u8(f);
    uint16_t bc = get_u16(f);  cpu.b  = (uint8_t)(bc >> 8); cpu.c  = (uint8_t)bc;
    uint16_t de = get_u16(f);  cpu.d  = (uint8_t)(de >> 8); cpu.e  = (uint8_t)de;
    uint16_t hl = get_u16(f);  cpu.h  = (uint8_t)(hl >> 8); cpu.l  = (uint8_t)hl;
    cpu.ix  = get_u16(f);
    cpu.iy  = get_u16(f);
    uint16_t af2 = get_u16(f); cpu.a_ = (uint8_t)(af2 >> 8); cpu.f_ = (uint8_t)af2;
    uint16_t bc2 = get_u16(f); cpu.b_ = (uint8_t)(bc2 >> 8); cpu.c_ = (uint8_t)bc2;
    uint16_t de2 = get_u16(f); cpu.d_ = (uint8_t)(de2 >> 8); cpu.e_ = (uint8_t)de2;
    uint16_t hl2 = get_u16(f); cpu.h_ = (uint8_t)(hl2 >> 8); cpu.l_ = (uint8_t)hl2;
    cpu.i   = get_u8(f);
    cpu.r   = get_u8(f);
    cpu.im  = get_u8(f);
    cpu.iff1 = get_u8(f);
    cpu.iff2 = get_u8(f);
    cpu.halted = (int)get_u8(f);
    cpu.cycles = get_u64(f);
}

/* ---- Manifest ---------------------------------------------------------- */

/* Write the manifest. Uses CRLF (matches host text-file convention)
 * so opening in Notepad on Windows shows it cleanly. */
static int write_manifest(const char *dir) {
    char p[1024];
    path_join(p, sizeof p, dir, "manifest.txt");
    FILE *f = fopen(p, "w");
    if (!f) {
        fprintf(stderr, "snapshot: cannot create %s: %s\n", p, strerror(errno));
        return -1;
    }
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    fprintf(f, "version=%d\n", SNAPSHOT_VERSION);
    fprintf(f, "cpmemu=%s\n", CPMEMU_VERSION);
    fprintf(f, "saved=%04d-%02d-%02dT%02d:%02d:%02d\n",
            tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
            tm->tm_hour, tm->tm_min, tm->tm_sec);
    fprintf(f, "phase=1\n");
    fprintf(f, "cards=\n");      /* Phase 2+ will populate */
    fclose(f);
    return 0;
}

/* Read manifest, validate version. Returns 0 on success, -1 on
 * version mismatch or read failure. Other manifest fields are
 * informational only in Phase 1 and aren't parsed. */
static int read_manifest(const char *dir) {
    char p[1024];
    path_join(p, sizeof p, dir, "manifest.txt");
    FILE *f = fopen(p, "r");
    if (!f) {
        fprintf(stderr, "snapshot: cannot read %s: %s\n", p, strerror(errno));
        return -1;
    }
    char line[256];
    int found_version = 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "version=", 8) == 0) {
            int v = atoi(line + 8);
            if (v != SNAPSHOT_VERSION) {
                fprintf(stderr,
                    "snapshot: incompatible version %d (this build "
                    "understands %d)\n", v, SNAPSHOT_VERSION);
                fclose(f);
                return -1;
            }
            found_version = 1;
        }
    }
    fclose(f);
    if (!found_version) {
        fprintf(stderr, "snapshot: %s missing version= line\n", p);
        return -1;
    }
    return 0;
}

/* ---- Public API ------------------------------------------------------- */

int snapshot_save(const char *path) {
    if (!path || !*path) {
        fprintf(stderr, "snapshot: missing path\n");
        return -1;
    }
    if (ensure_dir(path) != 0) {
        fprintf(stderr, "snapshot: cannot create folder %s: %s\n",
                path, strerror(errno));
        return -1;
    }
    if (write_manifest(path) != 0) return -1;

    /* CPU register file */
    char p[1024];
    path_join(p, sizeof p, path, "cpu.bin");
    FILE *f = fopen(p, "wb");
    if (!f) {
        fprintf(stderr, "snapshot: cannot create %s: %s\n", p, strerror(errno));
        return -1;
    }
    write_cpu(f);
    fclose(f);

    /* Full 64 K RAM dump - includes ROM regions and bank 0 only.
     * Phase 5 will extend this to all MMU banks. */
    path_join(p, sizeof p, path, "ram.bin");
    f = fopen(p, "wb");
    if (!f) {
        fprintf(stderr, "snapshot: cannot create %s: %s\n", p, strerror(errno));
        return -1;
    }
    size_t w = fwrite(g_mem, 1, MEM_SIZE, f);
    fclose(f);
    if (w != MEM_SIZE) {
        fprintf(stderr,
            "snapshot: short write to ram.bin (%zu / %d)\n",
            w, MEM_SIZE);
        return -1;
    }
    return 0;
}

int snapshot_restore(const char *path) {
    if (!path || !*path) {
        fprintf(stderr, "snapshot: missing path\n");
        return -1;
    }
    if (read_manifest(path) != 0) return -1;

    char p[1024];
    path_join(p, sizeof p, path, "cpu.bin");
    FILE *f = fopen(p, "rb");
    if (!f) {
        fprintf(stderr, "snapshot: cannot read %s: %s\n", p, strerror(errno));
        return -1;
    }
    read_cpu(f);
    fclose(f);

    path_join(p, sizeof p, path, "ram.bin");
    f = fopen(p, "rb");
    if (!f) {
        fprintf(stderr, "snapshot: cannot read %s: %s\n", p, strerror(errno));
        return -1;
    }
    size_t r = fread(g_mem, 1, MEM_SIZE, f);
    fclose(f);
    if (r != MEM_SIZE) {
        fprintf(stderr,
            "snapshot: short read from ram.bin (%zu / %d)\n",
            r, MEM_SIZE);
        return -1;
    }
    return 0;
}
