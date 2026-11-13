#ifndef PE_JSON_H
#define PE_JSON_H

#include <stddef.h>
#include <stdarg.h>

/* ---- String builder ---------------------------------------------------- */

typedef struct {
    char  *p;
    size_t n, cap;
} sb_t;

void sb_init(sb_t *b);
void sb_free(sb_t *b);
void sb_putn(sb_t *b, const char *s, size_t n);
void sb_puts(sb_t *b, const char *s);
void sb_printf(sb_t *b, const char *fmt, ...);
/* A JSON string literal (with quotes); NULL writes null. */
void sb_jstr(sb_t *b, const char *s);
/* Take ownership of the buffer (NUL-terminated); b is reset. */
char *sb_take(sb_t *b);

/* ---- Parser ------------------------------------------------------------- */

typedef enum { JV_NULL, JV_BOOL, JV_NUM, JV_STR, JV_ARR, JV_OBJ } jv_type_t;

typedef struct jv {
    jv_type_t   type;
    int         b;          /* JV_BOOL                                   */
    double      num;        /* JV_NUM                                    */
    char       *str;        /* JV_STR                                    */
    struct jv **items;      /* JV_ARR items / JV_OBJ values              */
    char      **keys;       /* JV_OBJ keys                               */
    int         n;
} jv_t;

/* Parse `len` bytes. Returns NULL on a syntax error (or nesting > 64). */
jv_t       *jv_parse(const char *s, size_t len);
void        jv_free(jv_t *v);
/* Member of an object, or NULL. */
const jv_t *jv_get(const jv_t *obj, const char *key);
/* The string of v if it is a string, else NULL. */
const char *jv_str(const jv_t *v);

#endif
