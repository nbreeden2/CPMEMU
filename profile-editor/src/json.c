/* json.c - a string builder and a small JSON parser for profile-editor. */

#include "json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- String builder ---------------------------------------------------- */

void sb_init(sb_t *b) { b->p = NULL; b->n = b->cap = 0; }

void sb_free(sb_t *b) { free(b->p); sb_init(b); }

static void sb_reserve(sb_t *b, size_t more) {
    if (b->n + more + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->n + more + 1) cap *= 2;
    char *p = (char *)realloc(b->p, cap);
    if (!p) { fprintf(stderr, "profile-editor: out of memory\n"); exit(3); }
    b->p = p;
    b->cap = cap;
}

void sb_putn(sb_t *b, const char *s, size_t n) {
    sb_reserve(b, n);
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

void sb_puts(sb_t *b, const char *s) { sb_putn(b, s, strlen(s)); }

void sb_printf(sb_t *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need < 0) return;
    sb_reserve(b, (size_t)need);
    va_start(ap, fmt);
    vsnprintf(b->p + b->n, (size_t)need + 1, fmt, ap);
    va_end(ap);
    b->n += (size_t)need;
}

void sb_jstr(sb_t *b, const char *s) {
    if (!s) { sb_puts(b, "null"); return; }
    sb_putn(b, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        char esc[8];
        switch (*p) {
        case '"':  sb_putn(b, "\\\"", 2); break;
        case '\\': sb_putn(b, "\\\\", 2); break;
        case '\n': sb_putn(b, "\\n", 2);  break;
        case '\r': sb_putn(b, "\\r", 2);  break;
        case '\t': sb_putn(b, "\\t", 2);  break;
        default:
            if (*p < 0x20) {
                snprintf(esc, sizeof esc, "\\u%04x", *p);
                sb_puts(b, esc);
            } else {
                sb_putn(b, (const char *)p, 1);
            }
        }
    }
    sb_putn(b, "\"", 1);
}

char *sb_take(sb_t *b) {
    if (!b->p) sb_reserve(b, 0), b->p[0] = 0;
    char *p = b->p;
    sb_init(b);
    return p;
}

/* ---- Parser ------------------------------------------------------------- */

typedef struct { const char *s, *e; int depth; } ps_t;

static void ws(ps_t *p) {
    while (p->s < p->e && (*p->s == ' ' || *p->s == '\t' || *p->s == '\r' || *p->s == '\n'))
        p->s++;
}

static jv_t *mk(jv_type_t t) {
    jv_t *v = (jv_t *)calloc(1, sizeof *v);
    if (!v) exit(3);
    v->type = t;
    return v;
}

static void push(jv_t *v, char *key, jv_t *item) {
    if ((v->n & (v->n - 1)) == 0) {           /* grow at powers of two */
        int cap = v->n ? v->n * 2 : 4;
        v->items = (jv_t **)realloc(v->items, (size_t)cap * sizeof *v->items);
        if (v->type == JV_OBJ)
            v->keys = (char **)realloc(v->keys, (size_t)cap * sizeof *v->keys);
        if (!v->items || (v->type == JV_OBJ && !v->keys)) exit(3);
    }
    if (v->type == JV_OBJ) v->keys[v->n] = key;
    v->items[v->n++] = item;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char *pstring(ps_t *p) {
    if (p->s >= p->e || *p->s != '"') return NULL;
    p->s++;
    sb_t b; sb_init(&b);
    while (p->s < p->e && *p->s != '"') {
        char c = *p->s++;
        if ((unsigned char)c < 0x20) { sb_free(&b); return NULL; }
        if (c != '\\') { sb_putn(&b, &c, 1); continue; }
        if (p->s >= p->e) { sb_free(&b); return NULL; }
        c = *p->s++;
        switch (c) {
        case '"': case '\\': case '/': sb_putn(&b, &c, 1); break;
        case 'b': sb_putn(&b, "\b", 1); break;
        case 'f': sb_putn(&b, "\f", 1); break;
        case 'n': sb_putn(&b, "\n", 1); break;
        case 'r': sb_putn(&b, "\r", 1); break;
        case 't': sb_putn(&b, "\t", 1); break;
        case 'u': {
            if (p->e - p->s < 4) { sb_free(&b); return NULL; }
            unsigned u = 0;
            for (int i = 0; i < 4; i++) {
                int h = hexval(p->s[i]);
                if (h < 0) { sb_free(&b); return NULL; }
                u = (u << 4) | (unsigned)h;
            }
            p->s += 4;
            char out[4];
            if (u < 0x80) { out[0] = (char)u; sb_putn(&b, out, 1); }
            else if (u < 0x800) {
                out[0] = (char)(0xC0 | (u >> 6)); out[1] = (char)(0x80 | (u & 0x3F));
                sb_putn(&b, out, 2);
            } else {
                out[0] = (char)(0xE0 | (u >> 12)); out[1] = (char)(0x80 | ((u >> 6) & 0x3F));
                out[2] = (char)(0x80 | (u & 0x3F));
                sb_putn(&b, out, 3);
            }
            break;
        }
        default: sb_free(&b); return NULL;
        }
    }
    if (p->s >= p->e) { sb_free(&b); return NULL; }
    p->s++;                                    /* closing quote */
    return sb_take(&b);
}

static jv_t *pvalue(ps_t *p);

static jv_t *pcontainer(ps_t *p, int obj) {
    if (++p->depth > 64) return NULL;
    jv_t *v = mk(obj ? JV_OBJ : JV_ARR);
    p->s++;                                    /* { or [ */
    ws(p);
    char close = obj ? '}' : ']';
    if (p->s < p->e && *p->s == close) { p->s++; p->depth--; return v; }
    for (;;) {
        char *key = NULL;
        ws(p);
        if (obj) {
            key = pstring(p);
            ws(p);
            if (!key || p->s >= p->e || *p->s != ':') { free(key); jv_free(v); return NULL; }
            p->s++;
        }
        jv_t *item = pvalue(p);
        if (!item) { free(key); jv_free(v); return NULL; }
        push(v, key, item);
        ws(p);
        if (p->s < p->e && *p->s == ',') { p->s++; continue; }
        if (p->s < p->e && *p->s == close) { p->s++; break; }
        jv_free(v);
        return NULL;
    }
    p->depth--;
    return v;
}

static jv_t *pvalue(ps_t *p) {
    ws(p);
    if (p->s >= p->e) return NULL;
    char c = *p->s;
    if (c == '{') return pcontainer(p, 1);
    if (c == '[') return pcontainer(p, 0);
    if (c == '"') {
        char *s = pstring(p);
        if (!s) return NULL;
        jv_t *v = mk(JV_STR);
        v->str = s;
        return v;
    }
    size_t left = (size_t)(p->e - p->s);
    if (left >= 4 && !memcmp(p->s, "true", 4))  { p->s += 4; jv_t *v = mk(JV_BOOL); v->b = 1; return v; }
    if (left >= 5 && !memcmp(p->s, "false", 5)) { p->s += 5; return mk(JV_BOOL); }
    if (left >= 4 && !memcmp(p->s, "null", 4))  { p->s += 4; return mk(JV_NULL); }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char buf[64];
        size_t n = 0;
        while (p->s < p->e && n + 1 < sizeof buf &&
               strchr("+-0123456789.eE", *p->s))
            buf[n++] = *p->s++;
        buf[n] = 0;
        char *end;
        double d = strtod(buf, &end);
        if (*end) return NULL;
        jv_t *v = mk(JV_NUM);
        v->num = d;
        return v;
    }
    return NULL;
}

jv_t *jv_parse(const char *s, size_t len) {
    ps_t p = { s, s + len, 0 };
    jv_t *v = pvalue(&p);
    ws(&p);
    if (v && p.s != p.e) { jv_free(v); return NULL; }
    return v;
}

void jv_free(jv_t *v) {
    if (!v) return;
    for (int i = 0; i < v->n; i++) {
        jv_free(v->items[i]);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v->str);
    free(v);
}

const jv_t *jv_get(const jv_t *obj, const char *key) {
    if (!obj || obj->type != JV_OBJ) return NULL;
    for (int i = 0; i < obj->n; i++)
        if (strcmp(obj->keys[i], key) == 0) return obj->items[i];
    return NULL;
}

const char *jv_str(const jv_t *v) {
    return (v && v->type == JV_STR) ? v->str : NULL;
}
