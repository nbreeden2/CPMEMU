/* proctec_cuts.c - Processor Technology CUTS cassette interface
 * (VDM1_CARD.md section 5, phase 5).
 *
 * The board is a UART, a Kansas City Standard modem and two motor relays.
 * Ports, from CUTS_PORT (factory FA; the altair-vdm profile uses 06):
 *   +0  in:  UART status - 7 TBRE (1 = ready for a byte), 6 DR (a byte is
 *            waiting), 4 OE (overrun), 3 FE (framing error); 5, 2-0 open
 *       out: control latch U13 - 7 unit 1 motor, 6 unit 2 motor,
 *            5 speed (1 = 300 bps, 0 = 1200), 4 not used
 *   +1  in:  the received byte (clears DR)     out: the byte to record
 *
 * The emulation works on bytes, not sound: a tape is the byte stream the
 * UART would see, with the stretches of carrier and silence between, as
 * Solace's .SVT format holds it (Jim Battle; also read by MAME). A tape
 * is read into memory when loaded and written back when it is ejected,
 * replaced, saved in a snapshot or at exit, if it was recorded on.
 *
 * Time: a running unit's tape moves in emulated time (cpu.cycles at
 * CPU_SPEED, else the host clock). A data byte reaches the UART when the
 * tape has passed the whole byte (11 bits at the speed it was recorded
 * at). Read at the other speed it arrives as garbage with FE set.
 * CUTS_SPEED = fast instead hands over the next byte on the tape as soon
 * as the program polls the status with nothing waiting, and takes each
 * byte to record at once (the transmitter is always ready).
 *
 * Recording: with REC pressed (MON> TAPE n RECORD) and the motor on, the
 * tape passing the head is replaced: by each byte written to the data
 * port, and by carrier (the UART's idle tone) between them. The new
 * stretch is spliced into the tape when the motor stops. */

#include "proctec_cuts.h"
#include "s100.h"
#include "cpu.h"
#include "config.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#endif
#include "plat.h"

#define CUTS_SNAPSHOT_VERSION 1

#ifdef _WIN32
#define PATHSEP '\\'
#else
#define PATHSEP '/'
#endif

#define ST_TBRE  0x80
#define ST_DR    0x40
#define ST_OE    0x10
#define ST_FE    0x08
#define ST_OPEN  0x27            /* bits 5, 2-0: not driven, read as 1s */

#define LT_MOTOR1 0x80
#define LT_MOTOR2 0x40
#define LT_300    0x20

#define K_DATA    0
#define K_CARRIER 1
#define K_SILENCE 2

#define F_FE 1
#define F_OE 2

#define TENTH_US  100000.0
#define TAPE_MAX_US (30.0 * 60.0 * 1e6)   /* a 30-minute side */
#define LEADER_NULLS 50                   /* as CUTER writes them */

typedef struct {
    uint8_t kind;
    uint8_t byte;
    uint8_t flags;
    uint8_t b300;                /* recorded at 300 bps (else 1200) */
    double  dur;                 /* microseconds */
} item_t;

typedef struct {
    item_t *it;
    int     n, cap;
} list_t;

typedef struct {
    char   *name;                /* as given; NULL = no tape */
    char   *path;
    list_t  t;
    double *start;               /* start[k] = tape time of item k; start[n] = length */
    int     ro, changed;
    char   *labels;              /* the L lines, '\n' after each */
    double  pos;                 /* us from the start of the tape */
    int     cur;                 /* item at pos (start[cur] <= pos) */
    int     rec;                 /* REC pressed */
    int     recording;           /* a new stretch is being made */
    list_t  seg;
    double  seg_start, seg_end;
} unit_t;

static struct {
    int      installed;
    uint8_t  port;
    int      fast;
    char    *dir;
    uint8_t  latch;
    uint8_t  rx;
    int      dr, fe, oe;
    double   tx_busy_until;
    double   last_us;
    int      clk_mhz;
    unit_t   u[CUTS_UNITS];
} cuts;

/* ------------------------------------------------------------- time */

static double wall_us(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)f.QuadPart;
}

static double now_us(void) {
    int mhz = g_config.cpu_speed_mhz;
    return mhz > 0 ? (double)cpu.cycles / (double)mhz : wall_us();
}

static double byte_us(int b300) { return 11.0 * 1e6 / (b300 ? 300.0 : 1200.0); }

static int speed300(void) { return (cuts.latch & LT_300) != 0; }
static int motor(int i) { return (cuts.latch & (i == 0 ? LT_MOTOR1 : LT_MOTOR2)) != 0; }

/* ------------------------------------------------------------ lists */

static int list_add(list_t *l, int kind, uint8_t byte, uint8_t flags, int b300, double dur) {
    if (dur <= 0) return 0;
    /* Carrier and silence next to the same kind merge. */
    if (kind != K_DATA && l->n > 0 && l->it[l->n - 1].kind == kind) {
        l->it[l->n - 1].dur += dur;
        return 0;
    }
    if (l->n == l->cap) {
        int nc = l->cap ? l->cap * 2 : 256;
        item_t *p = (item_t *)realloc(l->it, sizeof(item_t) * (size_t)nc);
        if (!p) return -1;
        l->it = p;
        l->cap = nc;
    }
    item_t *it = &l->it[l->n++];
    it->kind = (uint8_t)kind;
    it->byte = byte;
    it->flags = flags;
    it->b300 = (uint8_t)(b300 != 0);
    it->dur = dur;
    return 0;
}

static void list_free(list_t *l) { free(l->it); l->it = NULL; l->n = l->cap = 0; }

static double tape_len(const unit_t *u) { return u->start ? u->start[u->t.n] : 0.0; }

/* Rebuild the start times and find the item at pos. */
static void reindex(unit_t *u) {
    free(u->start);
    u->start = (double *)malloc(sizeof(double) * (size_t)(u->t.n + 1));
    if (!u->start) return;
    double s = 0;
    for (int k = 0; k < u->t.n; k++) { u->start[k] = s; s += u->t.it[k].dur; }
    u->start[u->t.n] = s;
    int k = 0;
    while (k < u->t.n && u->start[k + 1] <= u->pos) k++;
    u->cur = k;
}

/* --------------------------------------------------------- playback */

static void deliver(const item_t *it) {
    int mismatch = (int)it->b300 != speed300();
    cuts.oe = cuts.dr || (it->flags & F_OE);
    cuts.fe = mismatch || (it->flags & F_FE);
    /* Read at the wrong speed the UART frames noise: a byte that is never
     * a null, so CUTER never finds its leader. */
    cuts.rx = mismatch ? (uint8_t)((it->byte ^ 0xA5) | 0x01) : it->byte;
    cuts.dr = 1;
}

/* Move a playing unit from pos to `to`, handing over each data byte whose
 * end the head passes (only unit 1's when both run). */
static void play_to(unit_t *u, double to, int feeds) {
    if (to > TAPE_MAX_US) to = TAPE_MAX_US;
    int n = u->t.n;
    int k = u->cur;
    while (k < n && u->start[k + 1] <= to) {
        if (u->t.it[k].kind == K_DATA && u->start[k + 1] > u->pos && feeds)
            deliver(&u->t.it[k]);
        k++;
    }
    u->cur = k;
    u->pos = to;
}

/* Fast: the next whole data byte at or after pos, at once. */
static void fast_feed(void) {
    if (!cuts.fast || cuts.dr) return;
    for (int i = 0; i < CUTS_UNITS; i++) {
        unit_t *u = &cuts.u[i];
        if (!motor(i) || !u->name || u->rec) continue;
        int k = u->cur;
        if (k < u->t.n && u->start[k] < u->pos - 1e-6) k++;
        while (k < u->t.n && u->t.it[k].kind != K_DATA) k++;
        if (k < u->t.n) {
            deliver(&u->t.it[k]);
            u->cur = k + 1;
            u->pos = u->start[k + 1];
        } else {
            u->cur = u->t.n;
            if (u->pos < tape_len(u)) u->pos = tape_len(u);
        }
        return;                         /* unit 1 first */
    }
}

/* -------------------------------------------------------- recording */

static void start_rec(unit_t *u) {
    if (u->recording || !u->name || u->ro) return;
    u->recording = 1;
    u->seg.n = 0;
    u->seg_start = u->seg_end = u->pos;
}

/* Replace [a, b) of the tape with seg. A data byte cut at either edge
 * leaves carrier; tape beyond the end is silence until recorded on. */
static void splice(unit_t *u, double a, double b, const list_t *seg) {
    list_t out = { 0 };
    double len = tape_len(u);
    for (int k = 0; k < u->t.n; k++) {
        double s = u->start[k], e = u->start[k + 1];
        const item_t *it = &u->t.it[k];
        if (e <= a) list_add(&out, it->kind, it->byte, it->flags, it->b300, it->dur);
        else if (s < a)
            list_add(&out, it->kind == K_DATA ? K_CARRIER : it->kind, 0, 0, it->b300, a - s);
    }
    if (a > len) list_add(&out, K_SILENCE, 0, 0, 0, a - len);
    for (int k = 0; k < seg->n; k++) {
        const item_t *it = &seg->it[k];
        list_add(&out, it->kind, it->byte, it->flags, it->b300, it->dur);
    }
    for (int k = 0; k < u->t.n; k++) {
        double s = u->start[k], e = u->start[k + 1];
        const item_t *it = &u->t.it[k];
        if (s >= b) list_add(&out, it->kind, it->byte, it->flags, it->b300, it->dur);
        else if (e > b)
            list_add(&out, it->kind == K_DATA ? K_CARRIER : it->kind, 0, 0, it->b300, e - b);
    }
    list_free(&u->t);
    u->t = out;
    reindex(u);
}

/* End the stretch being recorded (the motor stopped, PLAY, eject ...). */
static void stop_rec(unit_t *u) {
    if (!u->recording) return;
    u->recording = 0;
    if (u->pos > u->seg_end) {
        list_add(&u->seg, K_CARRIER, 0, 0, speed300(), u->pos - u->seg_end);
        u->seg_end = u->pos;
    }
    if (u->seg_end > u->seg_start) {
        splice(u, u->seg_start, u->seg_end, &u->seg);
        u->changed = 1;
    }
    if (u->pos < u->seg_end) u->pos = u->seg_end;
    reindex(u);
    u->seg.n = 0;
}

static void record_byte(unit_t *u, uint8_t v) {
    if (!u->recording) return;
    double bt = byte_us(speed300());
    double at = u->pos > u->seg_end ? u->pos : u->seg_end;
    if (at > u->seg_end)
        list_add(&u->seg, K_CARRIER, 0, 0, speed300(), at - u->seg_end);
    list_add(&u->seg, K_DATA, v, 0, speed300(), bt);
    u->seg_end = at + bt;
    if (u->seg_end > TAPE_MAX_US) u->seg_end = TAPE_MAX_US;
    if (cuts.fast) u->pos = u->seg_end;
}

/* Bring every running unit up to now. */
static void advance(void) {
    double now = now_us();
    int mhz = g_config.cpu_speed_mhz;
    if (mhz != cuts.clk_mhz) { cuts.clk_mhz = mhz; cuts.last_us = now; return; }
    double dt = now - cuts.last_us;
    cuts.last_us = now;
    if (dt <= 0) return;
    for (int i = 0; i < CUTS_UNITS; i++) {
        unit_t *u = &cuts.u[i];
        if (!motor(i) || !u->name || !u->start) continue;
        if (u->rec) {
            /* Recording, the tape moves in time in both modes, so the
             * carrier before a leader is on the tape however it is read
             * back; fast only stops the program waiting for each byte. */
            u->pos += dt;
            if (u->pos > TAPE_MAX_US) u->pos = TAPE_MAX_US;
        } else if (!cuts.fast) {
            play_to(u, u->pos + dt, i == 0 || !motor(0) || !cuts.u[0].name || cuts.u[0].rec);
        }
    }
}

/* --------------------------------------------------------- .SVT file */

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = toupper(c);
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* CUTER's block check (DOCRC): C = ~(byte - C). */
static uint8_t crc_step(uint8_t c, uint8_t b) { return (uint8_t)~(uint8_t)(b - c); }

static void add_block_bytes(list_t *l, const uint8_t *p, size_t n, int b300) {
    double bt = byte_us(b300);
    while (n > 0) {
        size_t m = n > 256 ? 256 : n;
        uint8_t c = 0;
        for (size_t i = 0; i < m; i++) {
            list_add(l, K_DATA, p[i], 0, b300, bt);
            c = crc_step(c, p[i]);
        }
        list_add(l, K_DATA, c, 0, b300, bt);
        p += m;
        n -= m;
    }
}

/* Read the bytes of an Intel .HEX or a Solace .ENT file as one run from
 * its lowest address; holes are 00, an address going back is an error. */
static int load_image(const char *path, uint8_t **out, size_t *outn, char *err, size_t es) {
    FILE *f = fopen(path, "r");
    if (!f) { snprintf(err, es, "cannot open %s", path); return -1; }
    uint8_t *buf = NULL;
    size_t n = 0, cap = 0;
    long base = -1, next = -1;
    char line[600];
    int ent = 0, rc = 0;
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        long addr = -1;
        uint8_t bytes[300];
        int nb = 0;
        if (*s == ':') {
            int v[300], m = 0;
            for (char *q = s + 1; hexval(q[0]) >= 0 && hexval(q[1]) >= 0 && m < 300; q += 2)
                v[m++] = hexval(q[0]) * 16 + hexval(q[1]);
            if (m < 5) continue;
            if (v[3] == 1) break;
            if (v[3] != 0) continue;
            addr = (v[1] << 8) | v[2];
            nb = v[0];
            if (nb > m - 5) nb = m - 5;
            for (int i = 0; i < nb; i++) bytes[i] = (uint8_t)v[4 + i];
        } else if (_strnicmp(s, "ENTER", 5) == 0 || _strnicmp(s, "EN ", 3) == 0) {
            ent = 1;
            continue;
        } else if (ent && hexval(*s) >= 0) {
            char *colon = strchr(s, ':');
            if (!colon) continue;
            addr = strtol(s, NULL, 16);
            char *q = colon + 1;
            int stop = 0;
            while (*q && nb < 300) {
                if (*q == '/') { stop = 1; break; }
                if (hexval(q[0]) >= 0 && hexval(q[1]) >= 0) {
                    bytes[nb++] = (uint8_t)(hexval(q[0]) * 16 + hexval(q[1]));
                    q += 2;
                } else q++;
            }
            if (stop && nb == 0) break;
        } else continue;
        if (nb == 0) continue;
        if (base < 0) { base = addr; next = addr; }
        if (addr < next) { snprintf(err, es, "%s: address %04lX goes back", path, addr); rc = -1; break; }
        size_t need = (size_t)(addr - base) + (size_t)nb;
        if (need > cap) {
            size_t nc = cap ? cap * 2 : 4096;
            while (nc < need) nc *= 2;
            uint8_t *p = (uint8_t *)realloc(buf, nc);
            if (!p) { rc = -1; snprintf(err, es, "out of memory"); break; }
            buf = p;
            cap = nc;
        }
        for (long a = next; a < addr; a++) buf[a - base] = 0;
        memcpy(buf + (addr - base), bytes, (size_t)nb);
        next = addr + nb;
        n = need;
    }
    fclose(f);
    if (rc == 0 && n == 0) { snprintf(err, es, "%s holds no data", path); rc = -1; }
    if (rc) { free(buf); return -1; }
    *out = buf;
    *outn = n;
    return 0;
}

static void dir_of(const char *path, char *out, size_t n) {
    snprintf(out, n, "%s", path);
    char *sep = NULL;
    for (char *p = out; *p; p++) if (*p == '/' || *p == '\\') sep = p;
    if (sep) sep[1] = 0; else out[0] = 0;
}

static void labels_add(unit_t *u, const char *text) {
    size_t old = u->labels ? strlen(u->labels) : 0, add = strlen(text);
    if (old + add > 1024) return;            /* Solace's limit */
    char *p = (char *)realloc(u->labels, old + add + 2);
    if (!p) return;
    memcpy(p + old, text, add);
    p[old + add] = '\n';
    p[old + add + 1] = 0;
    u->labels = p;
}

static void chomp(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t'))
        s[--n] = 0;
}

static int svt_read(unit_t *u, const char *path, char *err, size_t es) {
    FILE *f = fopen(path, "rb");
    if (!f) { snprintf(err, es, "cannot open %s", path); return -1; }
    char dir[600];
    dir_of(path, dir, sizeof dir);
    list_t l = { 0 };
    int b300 = 0, lineno = 0, rc = 0;
    char line[2048];
    u->ro = 0;
    free(u->labels);
    u->labels = NULL;
    /* Lines end in CR, LF or both (Solace writes CR). */
    int c = 0;
    while (rc == 0 && c != EOF) {
        size_t n = 0;
        while ((c = fgetc(f)) != EOF && c != '\r' && c != '\n')
            if (n < sizeof line - 1) line[n++] = (char)c;
        if (c == '\r') { int d = fgetc(f); if (d != '\n' && d != EOF) ungetc(d, f); }
        line[n] = 0;
        if (c == EOF && n == 0) break;
        lineno++;
        if (lineno == 1) {
            if (strncmp(line, "SVT", 3) != 0) {
                snprintf(err, es, "%s is not a Solace .SVT tape (no SVT1 line)", path);
                rc = -1;
            }
            continue;
        }
        char *s = line;
        while (*s == ' ' || *s == '\t') s++;
        if (*s == 'L' && (s[1] == ' ' || s[1] == 0)) { labels_add(u, s[1] ? s + 2 : ""); continue; }
        char *semi = strchr(s, ';');
        if (semi) *semi = 0;
        chomp(s);
        if (!*s) continue;
        if (strcmp(s, "READONLY") == 0) { u->ro = 1; continue; }
        char cmd = (char)toupper((unsigned char)*s);
        char *a = s + 1;
        while (*a == ' ' || *a == '\t') a++;
        if (cmd == 'B') {
            int v = atoi(a);
            if (v != 300 && v != 1200) { snprintf(err, es, "%s line %d: B must be 300 or 1200", path, lineno); rc = -1; break; }
            b300 = v == 300;
        } else if (cmd == 'S' || cmd == 'C') {
            list_add(&l, cmd == 'S' ? K_SILENCE : K_CARRIER, 0, 0, b300, atof(a) * TENTH_US);
        } else if (cmd == 'D') {
            uint8_t fl = 0;
            for (char *q = a; *q; ) {
                if (*q == ' ' || *q == '\t') { q++; continue; }
                if (*q == '#') { fl |= F_FE; q++; continue; }
                if (*q == '+') { fl |= F_OE; q++; continue; }
                if ((q[0] == 'M' || q[0] == 'm') && (q[1] == 'M' || q[1] == 'm')) {
                    list_add(&l, K_CARRIER, 0, 0, b300, byte_us(b300));
                    q += 2;
                    continue;
                }
                int h = hexval(q[0]), lo = q[1] ? hexval(q[1]) : -1;
                if (h < 0 || lo < 0) {
                    snprintf(err, es, "%s line %d: bad data '%c'", path, lineno, *q);
                    rc = -1;
                    break;
                }
                list_add(&l, K_DATA, (uint8_t)(h * 16 + lo), fl, b300, byte_us(b300));
                fl = 0;
                q += 2;
            }
        } else if (cmd == 'H') {
            /* H AAAAA TT LLLL SSSS XXXX: a leader, 01, CUTER's 16-byte
             * header and its check byte. \hh in the name is one byte. */
            uint8_t hd[16] = { 0 };
            int k = 0;
            char *q = a;
            while (*q && *q != ' ' && *q != '\t') {
                uint8_t ch = (uint8_t)*q++;
                if (ch == '\\' && hexval(q[0]) >= 0 && hexval(q[1]) >= 0) {
                    ch = (uint8_t)(hexval(q[0]) * 16 + hexval(q[1]));
                    q += 2;
                }
                if (k < 5) hd[k++] = ch;
            }
            unsigned type = 0, len = 0, ld = 0, ex = 0;
            if (sscanf(q, "%x %x %x %x", &type, &len, &ld, &ex) != 4) {
                snprintf(err, es, "%s line %d: H needs name, type, length, start, exec", path, lineno);
                rc = -1;
                break;
            }
            hd[6] = (uint8_t)type;
            hd[7] = (uint8_t)len;  hd[8] = (uint8_t)(len >> 8);
            hd[9] = (uint8_t)ld;   hd[10] = (uint8_t)(ld >> 8);
            hd[11] = (uint8_t)ex;  hd[12] = (uint8_t)(ex >> 8);
            double bt = byte_us(b300);
            for (int i = 0; i < LEADER_NULLS; i++) list_add(&l, K_DATA, 0, 0, b300, bt);
            list_add(&l, K_DATA, 1, 0, b300, bt);
            add_block_bytes(&l, hd, 16, b300);
        } else if (cmd == 'F') {
            char fp[900];
            if (a[0] && (a[0] == '/' || a[0] == '\\' || a[1] == ':'))
                snprintf(fp, sizeof fp, "%s", a);
            else
                snprintf(fp, sizeof fp, "%s%s", dir, a);
            uint8_t *img = NULL;
            size_t n2 = 0;
            if (load_image(fp, &img, &n2, err, es) != 0) { rc = -1; break; }
            add_block_bytes(&l, img, n2, b300);
            free(img);
        } else {
            snprintf(err, es, "%s line %d: unknown line '%s'", path, lineno, s);
            rc = -1;
        }
    }
    fclose(f);
    if (rc == 0 && lineno == 0) { snprintf(err, es, "%s is empty", path); rc = -1; }
    if (rc) { list_free(&l); return -1; }
    list_free(&u->t);
    u->t = l;
    return 0;
}

static int svt_write(unit_t *u) {
    FILE *f = fopen(u->path, "wb");
    if (!f) { fprintf(stderr, "cuts: cannot write the tape '%s'\n", u->path); return -1; }
    fprintf(f, "SVT1: Solace Virtual Tape Format 1\r\n");
    if (u->ro) fprintf(f, "READONLY\r\n");
    if (u->labels) {
        for (const char *p = u->labels; *p; ) {
            const char *e = strchr(p, '\n');
            size_t n = e ? (size_t)(e - p) : strlen(p);
            fprintf(f, "L %.*s\r\n", (int)n, p);
            p += n + (e ? 1 : 0);
        }
    }
    fprintf(f, "; written by cpmemu\r\n");
    int baud = -1, inD = 0, onl = 0;
    for (int k = 0; k < u->t.n; k++) {
        const item_t *it = &u->t.it[k];
        if (it->kind == K_DATA || (it->kind == K_CARRIER && it->dur < TENTH_US)) {
            int b = it->b300;
            if (it->kind == K_DATA && b != baud) {
                if (inD) { fprintf(f, "\r\n"); inD = 0; }
                fprintf(f, "B %d\r\n", b ? 300 : 1200);
                baud = b;
            }
            int reps = 1;
            if (it->kind == K_CARRIER) {
                reps = (int)floor(it->dur / byte_us(baud == 1) + 0.5);
                if (reps == 0) continue;
            }
            for (int r = 0; r < reps; r++) {
                if (!inD) { fprintf(f, "D "); inD = 1; onl = 0; }
                if (it->kind == K_CARRIER) fprintf(f, "MM");
                else fprintf(f, "%s%s%02X", it->flags & F_OE ? "+" : "",
                             it->flags & F_FE ? "#" : "", it->byte);
                if (++onl == 32) { fprintf(f, "\r\n"); inD = 0; }
            }
        } else {
            if (inD) { fprintf(f, "\r\n"); inD = 0; }
            /* Whole tenths; a sliver under 0.05 s (a rounded position)
             * is left out rather than written as a tenth. */
            long t = (long)floor(it->dur / TENTH_US + 0.5);
            if (t < 1) continue;
            fprintf(f, "%c %ld\r\n", it->kind == K_SILENCE ? 'S' : 'C', t);
        }
    }
    if (inD) fprintf(f, "\r\n");
    int bad = ferror(f);
    if (fclose(f) != 0 || bad) { fprintf(stderr, "cuts: error writing '%s'\n", u->path); return -1; }
    u->changed = 0;
    return 0;
}

/* -------------------------------------------------------------- units */

static void resolve(const char *name, char *out, size_t n) {
    int has_dir = strchr(name, '/') || strchr(name, '\\') || (name[0] && name[1] == ':');
    if (has_dir || !cuts.dir) snprintf(out, n, "%s", name);
    else snprintf(out, n, "%s%c%s", cuts.dir, PATHSEP, name);
    /* No extension: the .svt one. */
    const char *base = out;
    for (const char *p = out; *p; p++) if (*p == '/' || *p == '\\') base = p + 1;
    if (!strchr(base, '.') && strlen(out) + 4 < n) strcat(out, ".svt");
}

static int file_exists(const char *p) {
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static int file_writable(const char *p) {
    FILE *f = fopen(p, "r+b");
    if (!f) return 0;
    fclose(f);
    return 1;
}

static void flush_unit(unit_t *u) {
    int was = u->recording;
    stop_rec(u);
    if (u->name && u->changed && !u->ro) svt_write(u);
    if (was && motor((int)(u - cuts.u))) start_rec(u);
}

static void eject(unit_t *u) {
    stop_rec(u);
    if (u->name && u->changed && !u->ro) svt_write(u);
    free(u->name); free(u->path); free(u->start); free(u->labels);
    list_free(&u->t);
    list_free(&u->seg);
    int rec = u->rec;
    memset(u, 0, sizeof *u);
    u->rec = rec;                       /* the button stays where it was */
}

static int load(int i, const char *name, int make, char *err, size_t es) {
    unit_t *u = &cuts.u[i];
    char path[900];
    resolve(name, path, sizeof path);
    if (make) {
        if (file_exists(path)) {
            snprintf(err, es, "%s exists: LOAD it, or pick a new name", path);
            return -1;
        }
        if (cuts.dir) _mkdir(cuts.dir);
        eject(u);
        u->name = _strdup(name);
        u->path = _strdup(path);
        reindex(u);
        u->changed = 1;
        if (svt_write(u) != 0) {
            snprintf(err, es, "cannot make %s", path);
            eject(u);
            return -1;
        }
    } else {
        unit_t tmp = { 0 };
        if (svt_read(&tmp, path, err, es) != 0) return -1;
        int rec = u->rec;
        eject(u);
        *u = tmp;
        u->rec = rec;
        u->name = _strdup(name);
        u->path = _strdup(path);
        if (!file_writable(path)) u->ro = 1;
        u->pos = 0;
        reindex(u);
    }
    if (motor(i) && u->rec) start_rec(u);
    return 0;
}

/* ------------------------------------------------------------- ports */

static void latch_out(uint8_t v) {
    advance();
    uint8_t old = cuts.latch;
    cuts.latch = v;
    for (int i = 0; i < CUTS_UNITS; i++) {
        unit_t *u = &cuts.u[i];
        int was = (old & (i == 0 ? LT_MOTOR1 : LT_MOTOR2)) != 0;
        if (was && !motor(i)) stop_rec(u);
        if (!was && motor(i) && u->rec) start_rec(u);
    }
}

static uint8_t cuts_status(void) {
    uint8_t s = ST_OPEN;
    if (cuts.fast || now_us() >= cuts.tx_busy_until) s |= ST_TBRE;
    if (cuts.dr) s |= ST_DR;
    if (cuts.oe) s |= ST_OE;
    if (cuts.fe) s |= ST_FE;
    return s;
}

static uint8_t cuts_port_in(uint8_t port) {
    advance();
    if (port == cuts.port) {
        fast_feed();
        return cuts_status();
    }
    cuts.dr = 0;
    return cuts.rx;
}

static void cuts_port_out(uint8_t port, uint8_t val) {
    if (port == cuts.port) { latch_out(val); return; }
    advance();
    if (!cuts.fast) cuts.tx_busy_until = now_us() + byte_us(speed300());
    for (int i = 0; i < CUTS_UNITS; i++)
        if (motor(i)) record_byte(&cuts.u[i], val);
}

static void cuts_tick(void) { advance(); }

/* Power-on clear: both motors stop, the UART empties, 1200 bps. The
 * tapes stay in their units, where they were. */
static void cuts_reset(void) {
    advance();
    for (int i = 0; i < CUTS_UNITS; i++) stop_rec(&cuts.u[i]);
    cuts.latch = 0;
    cuts.dr = cuts.fe = cuts.oe = 0;
    cuts.rx = 0;
    cuts.tx_busy_until = 0;
}

static void cuts_shutdown(void) {
    for (int i = 0; i < CUTS_UNITS; i++) {
        unit_t *u = &cuts.u[i];
        stop_rec(u);
        if (u->name && u->changed && !u->ro) svt_write(u);
    }
}

static const char *cuts_status_line(void) {
    static char buf[400];
    int o = 0;
    for (int i = 0; i < CUTS_UNITS; i++) {
        cuts_info_t in;
        cuts_info(i + 1, &in);
        if (in.name)
            o += snprintf(buf + o, sizeof buf - (size_t)o, "unit %d %s %.1f s%s %s%s; ",
                          i + 1, in.name, in.pos_s, in.motor ? " motor on" : "",
                          in.rec ? "REC" : "PLAY", in.changed ? " changed" : "");
        else
            o += snprintf(buf + o, sizeof buf - (size_t)o, "unit %d empty%s; ", i + 1,
                          in.motor ? " (motor on)" : "");
    }
    snprintf(buf + o, sizeof buf - (size_t)o, "%d bps%s, status %02X",
             speed300() ? 300 : 1200, cuts.fast ? " (fast)" : "", cuts_status());
    return buf;
}

/* Snapshot: the latch, the UART and each unit's tape name, position and
 * button. The tape's contents are its file's, so changed tapes are
 * written first. */
static void put_u16(FILE *f, unsigned v) { fputc((int)(v & 0xFF), f); fputc((int)((v >> 8) & 0xFF), f); }

static void cuts_serialize(FILE *f) {
    advance();
    for (int i = 0; i < CUTS_UNITS; i++) flush_unit(&cuts.u[i]);
    put_u16(f, CUTS_SNAPSHOT_VERSION);
    fputc(cuts.latch, f);
    fputc(cuts.rx, f);
    fputc((cuts.dr ? 1 : 0) | (cuts.fe ? 2 : 0) | (cuts.oe ? 4 : 0), f);
    for (int i = 0; i < CUTS_UNITS; i++) {
        unit_t *u = &cuts.u[i];
        const char *nm = u->name ? u->name : "";
        size_t n = strlen(nm);
        put_u16(f, (unsigned)n);
        fwrite(nm, 1, n, f);
        uint64_t p = (uint64_t)u->pos;
        for (int b = 0; b < 8; b++) fputc((int)((p >> (8 * b)) & 0xFF), f);
        fputc(u->rec ? 1 : 0, f);
    }
}

static void cuts_deserialize(FILE *f) {
    int lo = fgetc(f), hi = fgetc(f);
    if (lo < 0 || hi < 0) return;
    if ((lo | (hi << 8)) != CUTS_SNAPSHOT_VERSION) {
        fprintf(stderr, "cuts: snapshot version %d unsupported; state unchanged\n", lo | (hi << 8));
        return;
    }
    int l = fgetc(f), rx = fgetc(f), fl = fgetc(f);
    if (l < 0 || rx < 0 || fl < 0) return;
    for (int i = 0; i < CUTS_UNITS; i++) stop_rec(&cuts.u[i]);
    cuts.latch = (uint8_t)l;
    cuts.rx = (uint8_t)rx;
    cuts.dr = fl & 1; cuts.fe = (fl >> 1) & 1; cuts.oe = (fl >> 2) & 1;
    cuts.tx_busy_until = 0;
    for (int i = 0; i < CUTS_UNITS; i++) {
        int a = fgetc(f), b = fgetc(f);
        if (a < 0 || b < 0) return;
        size_t n = (size_t)(a | (b << 8));
        char nm[1024];
        if (n >= sizeof nm || fread(nm, 1, n, f) != n) return;
        nm[n] = 0;
        uint64_t p = 0;
        for (int k = 0; k < 8; k++) { int c = fgetc(f); if (c < 0) return; p |= (uint64_t)c << (8 * k); }
        int rec = fgetc(f);
        if (rec < 0) return;
        unit_t *u = &cuts.u[i];
        u->rec = rec & 1;
        char err[600];
        if (!n) eject(u);
        else if (!u->name || strcmp(u->name, nm) != 0) {
            if (load(i, nm, 0, err, sizeof err) != 0)
                fprintf(stderr, "cuts: snapshot tape for unit %d: %s\n", i + 1, err);
        }
        if (u->name) {
            stop_rec(u);
            u->pos = (double)p;
            reindex(u);
            if (motor(i) && u->rec) start_rec(u);
        }
    }
    cuts.last_us = now_us();
}

static s100_card_t cuts_card = {
    .name        = "ProcTech CUTS",
    .reset       = cuts_reset,
    .shutdown    = cuts_shutdown,
    .tick        = cuts_tick,
    .port_in     = cuts_port_in,
    .port_out    = cuts_port_out,
    .status      = cuts_status_line,
    .serialize   = cuts_serialize,
    .deserialize = cuts_deserialize,
};

/* ---------------------------------------------------------------- API */

int cuts_installed(void) { return cuts.installed; }
const char *cuts_tapes_dir(void) { return cuts.dir; }
int cuts_speed300(void) { return speed300(); }
int cuts_fast(void) { return cuts.fast; }
uint8_t cuts_status_byte(void) { return cuts_status(); }

void cuts_info(int unit, cuts_info_t *o) {
    memset(o, 0, sizeof *o);
    if (unit < 1 || unit > CUTS_UNITS) return;
    advance();
    unit_t *u = &cuts.u[unit - 1];
    o->name = u->name;
    o->path = u->path;
    o->pos_s = u->pos / 1e6;
    double len = tape_len(u);
    if (u->recording && u->seg_end > len) len = u->seg_end;
    o->len_s = len / 1e6;
    o->motor = motor(unit - 1);
    o->rec = u->rec;
    o->changed = u->changed || (u->recording && u->seg.n > 0);
    o->readonly = u->ro;
}

int cuts_tape_op(int unit, const char *op, const char *arg, char *err, size_t es) {
    err[0] = 0;
    if (!cuts.installed) { snprintf(err, es, "no CUTS card (CUTS = off)"); return -1; }
    if (unit < 1 || unit > CUTS_UNITS) { snprintf(err, es, "unit is 1 or 2"); return -1; }
    advance();
    int i = unit - 1;
    unit_t *u = &cuts.u[i];
    if (!arg) arg = "";
    if (!_stricmp(op, "LOAD") || !_stricmp(op, "NEW")) {
        if (!*arg) { snprintf(err, es, "%s needs a file name", op); return -1; }
        return load(i, arg, !_stricmp(op, "NEW"), err, es);
    }
    if (!_stricmp(op, "PLAY")) {
        stop_rec(u);
        u->rec = 0;
        return 0;
    }
    if (!_stricmp(op, "RECORD") || !_stricmp(op, "REC")) {
        if (u->name && u->ro) { snprintf(err, es, "the tape is write-protected"); return -1; }
        u->rec = 1;
        if (motor(i)) start_rec(u);
        return 0;
    }
    if (!u->name) { snprintf(err, es, "no tape in unit %d", unit); return -1; }
    if (!_stricmp(op, "EJECT")) { eject(u); return 0; }
    if (!_stricmp(op, "REWIND") || !_stricmp(op, "POS")) {
        double s = 0;
        if (!_stricmp(op, "POS")) {
            char *end;
            s = strtod(arg, &end);
            if (!*arg || end == arg || s < 0) { snprintf(err, es, "POS needs seconds"); return -1; }
        }
        int was = u->recording;
        stop_rec(u);
        u->pos = s * 1e6 > TAPE_MAX_US ? TAPE_MAX_US : s * 1e6;
        reindex(u);
        if (was) start_rec(u);
        return 0;
    }
    snprintf(err, es, "unknown tape operation '%s'", op);
    return -1;
}

/* ---------------------------------------------------------------- init */

void cuts_init(void) {
    memset(&cuts, 0, sizeof cuts);
    cuts.port = g_config.cuts_port;
    cuts.fast = g_config.cuts_fast;
    if (g_config.cuts_tapes_dir) {
        cuts.dir = _strdup(g_config.cuts_tapes_dir);
    } else {
        /* Default: the tapes folder beside cpmemu.exe. */
        char buf[600];
        DWORD n = GetModuleFileNameA(NULL, buf, sizeof buf);
        if (n > 0 && n < sizeof buf) {
            char *sep = NULL;
            for (char *p = buf; *p; p++) if (*p == '\\' || *p == '/') sep = p;
            if (sep) { strcpy(sep + 1, "tapes"); cuts.dir = _strdup(buf); }
        }
    }
    cuts.clk_mhz = g_config.cpu_speed_mhz;
    cuts.last_us = now_us();
    uint8_t ports[2] = { cuts.port, (uint8_t)(cuts.port + 1) };
    s100_register(&cuts_card, ports, 2, 0, 0);
    cuts.installed = 1;
    for (int i = 0; i < CUTS_UNITS; i++) {
        const char *t = g_config.cuts_tape[i];
        if (!t || !*t || !_stricmp(t, "none")) continue;
        char err[600];
        if (load(i, t, 0, err, sizeof err) != 0)
            fprintf(stderr, "cuts: CUTS_TAPE%d: %s (unit %d left empty)\n", i + 1, err, i + 1);
    }
    log_status("cuts: ports %02X-%02X, %s speed, tapes in %s",
               cuts.port, cuts.port + 1, cuts.fast ? "fast" : "real",
               cuts.dir ? cuts.dir : "(none)");
}
