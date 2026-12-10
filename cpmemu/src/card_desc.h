#ifndef CPMEMU_CARD_DESC_H
#define CPMEMU_CARD_DESC_H

#include <stdint.h>

/* Card descriptors: the self-description of every card cpmemu can install
 * (PROFILE_EDITOR.md §5). One card_desc_t per card type says which ports
 * the board implements, how much of the address its decoder looks at,
 * which CNF keys configure it, and who has checked those hardware facts.
 *
 * Descriptors are data only. The parser (config.c) and the card code
 * still do the real work; two checks keep them honest:
 *   - tests\config\keys.py (run by build.bat) fails the build if a key
 *     the parser accepts has no descriptor entry, or the other way round.
 *   - card_desc_check_registered() runs at startup and prints a "desc:"
 *     line if an installed card claims ports its descriptor doesn't list.
 *
 * All descriptors live in card_desc.c. */

typedef enum {
    DECODE_FULL,      /* decodes A0-A7: only its implemented ports           */
    DECODE_BLOCK16,   /* decodes A4-A7: answers the whole 16-port block      */
    DECODE_BLOCK8,    /* decodes A3-A7: 8-port block                         */
    DECODE_BLOCK4,    /* decodes A2-A7: 4-port block                         */
    DECODE_NONE       /* emulator construct, no real board                   */
} decode_t;

typedef enum {
    KT_BOOL,          /* on/off, yes/no, true/false, 1/0                     */
    KT_ENUM,          /* one of `choices` ("a|b|c")                          */
    KT_INT,           /* decimal, min..max                                   */
    KT_HEX8,          /* hex byte, min..max                                  */
    KT_HEX16,         /* hex word                                            */
    KT_STRING,        /* free text                                           */
    KT_PATH,          /* file or directory                                   */
    KT_HOST,          /* IPv4 host                                           */
    KT_HOSTPORT,      /* host:port                                           */
    KT_BACKEND,       /* serial backend spec (cmd, tcp-listen:N, com:, ...)  */
    KT_DRIVES         /* drive-letter list, e.g. "A,C"                       */
} key_type_t;

/* key_desc_t.flags */
#define KF_ENABLE    0x01  /* installs the card (on/off, or a backend != off) */
#define KF_REQUIRED  0x02  /* a loaded config must set it (FIF)               */
#define KF_REL_CNF   0x04  /* relative paths resolve against the CNF's folder */
#define KF_ALIAS     0x08  /* legacy spelling of `alias_of`                   */
#define KF_GLOBAL    0x10  /* only meaningful outside a [section]             */

/* A key name containing '@' is per instance: '@' stands for the instance
 * name, so "@_CHA" is SIO2_CHA on instance SIO2 and SIO2B_CHA on SIO2B. */
typedef struct {
    const char *key;
    key_type_t  type;
    const char *def;          /* default as CNF text; NULL = none / unset    */
    const char *choices;      /* KT_ENUM: "a|b|c"                            */
    long        min, max;     /* KT_INT / KT_HEX8                            */
    unsigned    flags;
    const char *alias_of;     /* KF_ALIAS: the canonical key                 */
    const char *help;         /* one line, for the editor + generated docs   */
    const char *suggest;      /* no default: the value most setups want
                                 ("127.0.0.1:13750"); the editor offers it    */
} key_desc_t;

/* port_role_t.rw */
#define PR_R   1
#define PR_W   2
#define PR_RW  3

/* port_role_t.flags */
#define PR_OPTIONAL  0x01  /* only claimed in some configurations (see help) */
#define PR_SHARED    0x02  /* in the card's share_group (e.g. port 40h)      */

typedef struct {
    uint8_t     offset;       /* from the instance base                      */
    uint8_t     count;        /* consecutive ports with this role (0 = 1)    */
    uint8_t     rw;
    uint8_t     flags;
    uint8_t     inst_mask;    /* bit i = present on instance i; 0 = all      */
    const char *role;
} port_role_t;

typedef struct {
    const char *name;         /* instance name = its key prefix ("SIO2B")    */
    int         base;         /* default base the role offsets add to;
                                 -1 = none, the profile must set <name>_BASE */
    const char *s100_name;    /* s100_card_t.name if not the card's own      */
} card_inst_t;

typedef struct {
    const char        *id;          /* "SIO2"                                */
    const char        *title;       /* "IMSAI SIO-2 serial"                  */
    const char        *maker;       /* "IMSAI", "Cromemco", "emulator", ...  */
    const char        *s100_name;   /* s100_card_t.name it registers as      */
    decode_t           decode;
    uint8_t            base_step;   /* base strap granularity; 0 = fixed     */
    const char        *share_group; /* ports flagged PR_SHARED, or NULL      */
    const card_inst_t *inst;  int n_inst;
    const port_role_t *ports; int n_ports;
    const key_desc_t  *keys;  int n_keys;
    const char        *verified;    /* who/when checked the facts; ""=no     */
    const char        *notes;       /* user-facing: shown in default.cnf,
                                       the schema and the editor        */
} card_desc_t;

/* Starting values the profile editor writes when a card instance is
 * switched on (TUART0A -> TUART0A_CHA = cmd). Editor-only: cpmemu never
 * applies them. */
typedef struct { const char *inst, *key, *value; } card_start_t;
int                 card_desc_start_count(void);
const card_start_t *card_desc_start_at(int i);

int                card_desc_count(void);
const card_desc_t *card_desc_at(int idx);
const card_desc_t *card_desc_find(const char *id);

/* Index of the instance called `name` in descriptor `d`, or -1. */
int card_desc_inst_index(const card_desc_t *d, const char *name);

/* The base instance `inst` of `d` sits at: the profile's <name>_BASE (or
 * legacy alias) if set, else the descriptor default. -1 = neither. */
int card_desc_effective_base(const card_desc_t *d, int inst);

/* NULL if `base` is a base the board's jumpers can produce, else a short
 * reason ("must be a multiple of 10h (the card decodes a 16-port block)"). */
const char *card_desc_base_problem(const card_desc_t *d, int base);

/* Compare what each installed card claimed on the bus with its
 * descriptor. Prints one "desc:" line per mismatch to stderr; silent
 * when they agree. Call after every card has registered. Returns the
 * mismatch count. */
int card_desc_check_registered(void);

#endif
