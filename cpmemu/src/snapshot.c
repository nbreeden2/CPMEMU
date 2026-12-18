#include "snapshot.h"
#include "cpu.h"
#include "memory.h"
#include "config.h"
#include "s100.h"
#include "disk_timing.h"
#include "fif.h"

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#ifdef _WIN32
#include <direct.h>      /* _mkdir */
#endif
#include "plat.h"
#include <sys/stat.h>    /* _stat */

/* Snapshot manifest format version. Bumps when the manifest layout
 * changes in a way old restores can't safely ignore (the cards=
 * line existed in v1 but was always empty; v2 may actually list
 * cards). Restore refuses anything it doesn't understand. */
#define SNAPSHOT_VERSION 2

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

/* ---- MMU bank save/restore ------------------------------------------- */
/* The Z80pack-style MMU has up to MMU_MAXSEG banks of MMU_SEGSIZ bytes
 * each. Bank 0 is the bank-0 view that lives in g_mem (already
 * snapshotted as ram.bin); banks 1..MMU_MAXSEG-1 are in g_banks[]
 * and only matter for CP/M 3-style banked code.
 *
 * mmu.bin layout (additive; no SNAPSHOT_VERSION bump):
 *   u8   version  (1)
 *   u8   g_selbnk
 *   u8   bank_mask    bits 1..MMU_MAXSEG-1 set iff that bank has any
 *                     non-zero byte. Sparse: a profile that doesn't
 *                     use the MMU writes bank_mask=0 and the file
 *                     contains just the 3 header bytes.
 *   per set bit:  MMU_SEGSIZ raw bytes of the bank
 *
 * On restore: missing mmu.bin -> g_selbnk = 0 and all g_banks[] zero.
 * Present + version != 1 -> warn and skip (leave banks unchanged). */

#define MMU_SNAPSHOT_VERSION 1

static int bank_is_nonzero(int i) {
    const uint8_t *b = g_banks[i];
    for (int j = 0; j < MMU_SEGSIZ; j++) {
        if (b[j]) return 1;
    }
    return 0;
}

static int write_mmu(const char *dir) {
    char p[1024];
    path_join(p, sizeof p, dir, "mmu.bin");
    FILE *f = fopen(p, "wb");
    if (!f) {
        fprintf(stderr, "snapshot: cannot create %s: %s\n", p, strerror(errno));
        return -1;
    }
    /* Decide which banks to write. Bit 0 of bank_mask is unused (bank 0
     * is in g_mem). Bits 1..MMU_MAXSEG-1 mark non-empty banks. */
    uint8_t bank_mask = 0;
    for (int i = 1; i < MMU_MAXSEG; i++) {
        if (bank_is_nonzero(i)) bank_mask |= (uint8_t)(1u << i);
    }
    fputc(MMU_SNAPSHOT_VERSION, f);
    fputc(g_selbnk, f);
    fputc(bank_mask, f);
    for (int i = 1; i < MMU_MAXSEG; i++) {
        if (bank_mask & (1u << i)) {
            size_t w = fwrite(g_banks[i], 1, MMU_SEGSIZ, f);
            if (w != MMU_SEGSIZ) {
                fprintf(stderr,
                    "snapshot: short write to mmu.bin bank %d (%zu / %d)\n",
                    i, w, MMU_SEGSIZ);
                fclose(f);
                return -1;
            }
        }
    }
    fclose(f);
    return 0;
}

static int read_mmu(const char *dir) {
    char p[1024];
    path_join(p, sizeof p, dir, "mmu.bin");
    FILE *f = fopen(p, "rb");
    if (!f) {
        /* Missing mmu.bin (old snapshot or no-banks profile): default
         * to bank 0 and zero the alternate banks so we don't carry
         * stale data from before the restore. */
        g_selbnk = 0;
        for (int i = 1; i < MMU_MAXSEG; i++) {
            memset(g_banks[i], 0, MMU_SEGSIZ);
        }
        return 0;
    }
    int version = fgetc(f);
    if (version != MMU_SNAPSHOT_VERSION) {
        fprintf(stderr,
            "snapshot: mmu.bin version %d unsupported; banks unchanged\n",
            version);
        fclose(f);
        return 0;
    }
    int sel = fgetc(f);
    int mask = fgetc(f);
    if (sel < 0 || mask < 0) {
        fprintf(stderr, "snapshot: mmu.bin truncated header\n");
        fclose(f);
        return 0;
    }
    g_selbnk = (uint8_t)sel;
    for (int i = 1; i < MMU_MAXSEG; i++) {
        if (mask & (1u << i)) {
            size_t r = fread(g_banks[i], 1, MMU_SEGSIZ, f);
            if (r != MMU_SEGSIZ) {
                fprintf(stderr,
                    "snapshot: mmu.bin short read at bank %d (%zu / %d)\n",
                    i, r, MMU_SEGSIZ);
                fclose(f);
                return 0;
            }
        } else {
            memset(g_banks[i], 0, MMU_SEGSIZ);
        }
    }
    fclose(f);
    return 0;
}

/* Write the manifest with the cards= line populated from the
 * provided comma-separated names. Uses CRLF (host text-file
 * convention) so Notepad-on-Windows renders cleanly. */
static int write_manifest(const char *dir, const char *cards_csv) {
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
    fprintf(f, "cards=%s\n", cards_csv ? cards_csv : "");
    fclose(f);
    return 0;
}

/* Read manifest, validate version. Returns 0 on success, -1 on
 * version mismatch or read failure. Caller passes out buffers for
 * the cards= line (may be NULL to discard). cards_out is filled
 * with the raw comma-separated value (no leading/trailing space).
 *
 * Accepts versions 1 and 2: v1 had an unused cards= placeholder,
 * v2 actually uses it. Restoring a v1 snapshot in v2 code is a
 * no-op for the card-restore loop. */
static int read_manifest(const char *dir,
                         char *cards_out, size_t cards_cap) {
    if (cards_out && cards_cap) cards_out[0] = 0;
    char p[1024];
    path_join(p, sizeof p, dir, "manifest.txt");
    FILE *f = fopen(p, "r");
    if (!f) {
        fprintf(stderr, "snapshot: cannot read %s: %s\n", p, strerror(errno));
        return -1;
    }
    char line[1024];
    int found_version = 0;
    while (fgets(line, sizeof line, f)) {
        /* Strip trailing newline/whitespace. */
        size_t n = strlen(line);
        while (n > 0 && (line[n-1] == '\n' || line[n-1] == '\r' ||
                         line[n-1] == ' '  || line[n-1] == '\t')) {
            line[--n] = 0;
        }
        if (strncmp(line, "version=", 8) == 0) {
            int v = atoi(line + 8);
            if (v != 1 && v != SNAPSHOT_VERSION) {
                fprintf(stderr,
                    "snapshot: incompatible version %d (this build "
                    "understands 1 and %d)\n", v, SNAPSHOT_VERSION);
                fclose(f);
                return -1;
            }
            found_version = 1;
        } else if (strncmp(line, "cards=", 6) == 0 && cards_out) {
            snprintf(cards_out, cards_cap, "%s", line + 6);
        }
    }
    fclose(f);
    if (!found_version) {
        fprintf(stderr, "snapshot: %s missing version= line\n", p);
        return -1;
    }
    return 0;
}

/* Walk the registered S-100 cards and serialize each one that has
 * a hook. Writes "card-<NAME>.bin" into dir for each. Builds a
 * comma-separated names list in cards_out for the manifest's cards=
 * line. Returns 0 on success, -1 on the first per-card write
 * failure. */
static int save_cards(const char *dir,
                      char *cards_out, size_t cards_cap) {
    cards_out[0] = 0;
    size_t cards_used = 0;
    int n = s100_card_count();
    for (int i = 0; i < n; i++) {
        const s100_card_t *c = s100_card_at(i);
        if (!c || !c->serialize || !c->name) continue;

        char fname[64];
        snprintf(fname, sizeof fname, "card-%s.bin", c->name);
        char p[1024];
        path_join(p, sizeof p, dir, fname);
        FILE *f = fopen(p, "wb");
        if (!f) {
            fprintf(stderr,
                "snapshot: cannot create %s: %s\n", p, strerror(errno));
            return -1;
        }
        c->serialize(f);
        fclose(f);

        /* Append name to the CSV. */
        size_t add = strlen(c->name) + (cards_used > 0 ? 1 : 0);
        if (cards_used + add + 1 > cards_cap) {
            fprintf(stderr, "snapshot: cards= list overflow\n");
            return -1;
        }
        if (cards_used > 0) {
            cards_out[cards_used++] = ',';
        }
        memcpy(cards_out + cards_used, c->name, strlen(c->name));
        cards_used += strlen(c->name);
        cards_out[cards_used] = 0;
    }
    return 0;
}

/* Restore card state from the cards= list parsed out of the
 * manifest. For each name, find the registered card and call its
 * deserialize hook. Silently skips:
 *   - cards listed in manifest but not registered now (e.g., the
 *     card was disabled in this profile)
 *   - cards registered now but not in manifest (e.g., the card is
 *     new since the snapshot; left in its current state)
 *   - card-<NAME>.bin files missing on disk (e.g., manifest names
 *     a card whose section file was deleted)
 * Returns 0; per-card issues print a warning but don't fail the
 * whole restore. */
static int restore_cards(const char *dir, const char *cards_csv) {
    if (!cards_csv || !*cards_csv) return 0;

    char buf[1024];
    snprintf(buf, sizeof buf, "%s", cards_csv);
    char *p = buf;
    while (*p) {
        char *comma = strchr(p, ',');
        if (comma) *comma = 0;

        /* Trim whitespace around the name. */
        while (*p == ' ' || *p == '\t') p++;
        char *end = p + strlen(p);
        while (end > p && (end[-1] == ' ' || end[-1] == '\t')) *--end = 0;

        if (*p) {
            /* Find the registered card by name. */
            const s100_card_t *target = NULL;
            int n = s100_card_count();
            for (int i = 0; i < n; i++) {
                const s100_card_t *c = s100_card_at(i);
                if (c && c->name && strcmp(c->name, p) == 0) {
                    target = c;
                    break;
                }
            }
            if (!target) {
                fprintf(stderr,
                    "snapshot: card '%s' in manifest is not registered; "
                    "skipping its state\n", p);
            } else if (!target->deserialize) {
                fprintf(stderr,
                    "snapshot: card '%s' has no deserialize hook; "
                    "skipping its state\n", p);
            } else {
                char fname[64];
                snprintf(fname, sizeof fname, "card-%s.bin", p);
                char path[1024];
                path_join(path, sizeof path, dir, fname);
                FILE *f = fopen(path, "rb");
                if (!f) {
                    fprintf(stderr,
                        "snapshot: %s missing for card '%s'; "
                        "skipping its state\n", path, p);
                } else {
                    target->deserialize(f);
                    fclose(f);
                }
            }
        }

        if (!comma) break;
        p = comma + 1;
    }
    return 0;
}

/* ---- Public API ------------------------------------------------------- */

int snapshot_save(const char *path) {
    if (!path || !*path) {
        fprintf(stderr, "snapshot: missing path\n");
        return -1;
    }
    /* A timed disk operation still pending completes now (DISK_DISPLAY.md
     * 11): its result is what the next instruction would have seen anyway,
     * just early, and the snapshot then holds no half-done command. */
    dt_flush_all();
    if (ensure_dir(path) != 0) {
        fprintf(stderr, "snapshot: cannot create folder %s: %s\n",
                path, strerror(errno));
        return -1;
    }

    /* Per-card sections first so we know what to list in the
     * manifest's cards= line. Each card with a serialize hook
     * gets its own card-<NAME>.bin in the folder. */
    char cards_csv[1024];
    if (save_cards(path, cards_csv, sizeof cards_csv) != 0) return -1;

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

    /* Bank 0 view (always-mapped lower 64 K). */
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

    /* MMU banks 1..MMU_MAXSEG-1 plus the current bank selector. */
    if (write_mmu(path) != 0) return -1;

    /* Manifest LAST so the cards= line accurately reflects what
     * actually got written. */
    if (write_manifest(path, cards_csv) != 0) return -1;
    return 0;
}

int snapshot_restore(const char *path) {
    if (!path || !*path) {
        fprintf(stderr, "snapshot: missing path\n");
        return -1;
    }

    char cards_csv[1024];
    if (read_manifest(path, cards_csv, sizeof cards_csv) != 0) return -1;

    /* A timed disk operation still in flight belongs to the old machine. */
    fif_timing_cancel();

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

    /* MMU banks 1+. Missing mmu.bin (Phase 1/2 snapshot) -> banks
     * get zeroed and g_selbnk reset to 0. */
    read_mmu(path);

    /* Restore per-card state. Cards listed in the manifest get
     * their state pulled in; cards not listed are left in their
     * current state (intentional - they may be new since the
     * snapshot). */
    restore_cards(path, cards_csv);
    return 0;
}
