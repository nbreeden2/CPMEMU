#include "disk_activity.h"
#include "cpu.h"

#include <stdio.h>
#include <string.h>

/* Activity record for the disk controllers (DISK_DISPLAY.md section 5).
 * Fixed tables only: hooks run once per sector, so they must never
 * allocate or do I/O. */

typedef struct {
    int         registered;
    const char *title;
    da_list_fn  list;
    int         selected;              /* -1 = none */
    int         head[DA_MAX_UNITS];    /* cylinder, -1 = never moved */
} da_ctrl_t;

static da_ctrl_t   g_ctrl[DA_NCTRL];
static da_rec_t    g_ring[DA_RING];
static unsigned    g_ring_next;        /* next slot to write */
static unsigned    g_ring_count;       /* valid records, <= DA_RING */
static da_totals_t g_totals;
static uint64_t    g_seq;              /* accesses recorded, ever */
static int         g_last_ctrl = -1;
static uint32_t    g_gen;              /* selection / head changes */
static int         g_init;

static void init_once(void) {
    if (g_init) return;
    g_init = 1;
    for (int c = 0; c < DA_NCTRL; c++) {
        g_ctrl[c].selected = -1;
        for (int u = 0; u < DA_MAX_UNITS; u++) g_ctrl[c].head[u] = -1;
    }
}

static int ok(int ctrl, int unit) {
    return ctrl >= 0 && ctrl < DA_NCTRL && unit >= 0 && unit < DA_MAX_UNITS;
}

void da_register(int ctrl, const char *title, da_list_fn list) {
    init_once();
    if (ctrl < 0 || ctrl >= DA_NCTRL) return;
    g_ctrl[ctrl].registered = 1;
    g_ctrl[ctrl].title = title;
    g_ctrl[ctrl].list = list;
}

int da_registered(int ctrl) {
    return ctrl >= 0 && ctrl < DA_NCTRL && g_ctrl[ctrl].registered;
}

int da_any_registered(void) {
    for (int c = 0; c < DA_NCTRL; c++)
        if (g_ctrl[c].registered) return 1;
    return 0;
}

void da_select(int ctrl, int unit) {
    init_once();
    if (!ok(ctrl, unit)) return;
    if (g_ctrl[ctrl].selected != unit || g_last_ctrl != ctrl) g_gen++;
    g_ctrl[ctrl].selected = unit;
    g_last_ctrl = ctrl;
}

void da_seek(int ctrl, int unit, int cyl) {
    init_once();
    if (!ok(ctrl, unit)) return;
    if (g_ctrl[ctrl].head[unit] != cyl) {
        g_ctrl[ctrl].head[unit] = cyl;
        g_totals.seeks++;
        g_gen++;
    }
}

void da_access(int ctrl, int unit, int op, int cyl, int head, int sec,
               int dma, int result) {
    init_once();
    if (!ok(ctrl, unit)) return;
    da_seek(ctrl, unit, cyl);
    da_select(ctrl, unit);

    da_rec_t *r = &g_ring[g_ring_next];
    r->cycles = cpu.cycles;
    r->ctrl   = (uint8_t)ctrl;
    r->unit   = (uint8_t)unit;
    r->op     = (uint8_t)op;
    r->head   = (uint8_t)head;
    r->result = (uint8_t)result;
    r->cyl    = (uint16_t)cyl;
    r->sec    = (uint16_t)sec;
    r->dma    = dma;
    g_ring_next = (g_ring_next + 1) % DA_RING;
    if (g_ring_count < DA_RING) g_ring_count++;
    g_seq++;

    if      (op == DA_READ)   g_totals.reads++;
    else if (op == DA_WRITE)  g_totals.writes++;
    else if (op == DA_FORMAT) g_totals.formats++;
}

int da_recent(da_rec_t *out, int max) {
    int n = (int)g_ring_count;
    if (n > max) n = max;
    /* oldest of the newest n first */
    unsigned start = (g_ring_next + DA_RING - (unsigned)n) % DA_RING;
    for (int i = 0; i < n; i++) out[i] = g_ring[(start + (unsigned)i) % DA_RING];
    return n;
}

uint64_t da_seq(void) { return g_seq; }

int da_since(uint64_t *seq, da_rec_t *out, int max, uint32_t *dropped) {
    uint64_t pending = g_seq - *seq;           /* accesses the reader hasn't had */
    int n = (int)(pending < (uint64_t)max ? pending : (uint64_t)max);
    if (n > (int)g_ring_count) n = (int)g_ring_count;
    uint64_t skipped = pending - (uint64_t)n;
    *dropped = (skipped > 0xFFFFFFFFull - *dropped) ? 0xFFFFFFFFu
                                                    : *dropped + (uint32_t)skipped;
    *seq = g_seq;
    return da_recent(out, n);                   /* the newest n */
}

int da_last_ctrl(void) { return g_last_ctrl; }

uint32_t da_state_gen(void) { return g_gen; }

void da_get_totals(da_totals_t *t) { *t = g_totals; }

int da_head(int ctrl, int unit) {
    init_once();
    return ok(ctrl, unit) ? g_ctrl[ctrl].head[unit] : -1;
}

int da_selected(int ctrl) {
    init_once();
    return (ctrl >= 0 && ctrl < DA_NCTRL) ? g_ctrl[ctrl].selected : -1;
}

const char *da_title(int ctrl) {
    return da_registered(ctrl) ? g_ctrl[ctrl].title : "";
}

int da_drives(int ctrl, da_drive_t *out, int max) {
    if (!da_registered(ctrl) || !g_ctrl[ctrl].list) return 0;
    return g_ctrl[ctrl].list(out, max);
}

/* ---- MON> DISK ----------------------------------------------------------- */

static const char *kind_name(const da_drive_t *d) {
    static char buf[24];
    switch (d->kind) {
    case DA_KIND_8IN:
    case DA_KIND_525:
        snprintf(buf, sizeof buf, "%s %s%s",
                 d->kind == DA_KIND_8IN ? "8\"" : "5.25\"",
                 d->heads > 1 ? "DS" : "SS",
                 d->secsize >= 256 ? "DD" : "SD");
        return buf;
    case DA_KIND_HARD: return "hard disk";
    default:           return "?";
    }
}

static const char *op_name(int op) {
    return op == DA_READ ? "R" : op == DA_WRITE ? "W" : op == DA_FORMAT ? "F" : "?";
}

/* The label a controller gives `unit`, for the access list. */
static void unit_label(int ctrl, int unit, char *out, size_t n) {
    da_drive_t d[DA_MAX_UNITS];
    int k = da_drives(ctrl, d, DA_MAX_UNITS);
    for (int i = 0; i < k; i++)
        if (d[i].unit == unit) { snprintf(out, n, "%s", d[i].label); return; }
    snprintf(out, n, "u%d", unit);
}

void da_report(void (*out)(const char *s), int n) {
    char line[200];
    init_once();
    if (!da_any_registered()) {
        out("No disk activity to show: needs FIF = internal, DCDD, CFDC or TARBELL.\r\n");
        return;
    }

    for (int c = 0; c < DA_NCTRL; c++) {
        if (!g_ctrl[c].registered) continue;
        snprintf(line, sizeof line, "%s\r\n", g_ctrl[c].title);
        out(line);
        out("  Drive  Kind        Cyl Hd Sec  Size  Head  Image\r\n");
        da_drive_t d[DA_MAX_UNITS];
        int k = da_drives(c, d, DA_MAX_UNITS);
        for (int i = 0; i < k; i++) {
            int h = da_head(c, d[i].unit);
            char head[8];
            if (h < 0) snprintf(head, sizeof head, "-");
            else       snprintf(head, sizeof head, "%d", h);
            snprintf(line, sizeof line,
                     "  %-5s  %-10s %4d %2d %3d  %4d  %4s  %s%s%s\r\n",
                     d[i].label, d[i].mounted ? kind_name(&d[i]) : "-",
                     d[i].cyls, d[i].heads, d[i].spt, d[i].secsize, head,
                     d[i].mounted ? d[i].name : "(empty)",
                     d[i].ro ? "  R/O" : "",
                     d[i].unit == g_ctrl[c].selected ? "  <- selected" : "");
            out(line);
        }
    }

    da_rec_t recs[DA_RING];
    int m = da_recent(recs, n);
    if (m == 0) {
        out("No accesses yet.\r\n");
    } else {
        snprintf(line, sizeof line, "Last %d accesses (newest last):\r\n", m);
        out(line);
        out("  Drive  Op  Cyl Hd Sec  DMA   Res      Cycle\r\n");
        for (int i = 0; i < m; i++) {
            char lab[12], dma[8];
            unit_label(recs[i].ctrl, recs[i].unit, lab, sizeof lab);
            if (recs[i].dma < 0) snprintf(dma, sizeof dma, "----");
            else                 snprintf(dma, sizeof dma, "%04X", (unsigned)recs[i].dma & 0xFFFF);
            snprintf(line, sizeof line, "  %-5s  %-2s %4u %2u %3u  %s  %02X  %12llu\r\n",
                     lab, op_name(recs[i].op), recs[i].cyl, recs[i].head,
                     recs[i].sec, dma, recs[i].result,
                     (unsigned long long)recs[i].cycles);
            out(line);
        }
    }

    /* Totals last: a summary at the bottom, and the line a client sees
     * even when the start of a long report scrolls out of its buffer. */
    snprintf(line, sizeof line,
             "Totals: %llu reads, %llu writes, %llu formats, %llu head moves\r\n",
             (unsigned long long)g_totals.reads,
             (unsigned long long)g_totals.writes,
             (unsigned long long)g_totals.formats,
             (unsigned long long)g_totals.seeks);
    out(line);
}
