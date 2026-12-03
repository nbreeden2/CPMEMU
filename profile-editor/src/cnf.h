#ifndef PE_CNF_H
#define PE_CNF_H

/* cnf.h - the comment-preserving line model of a .cnf profile
 * (PROFILE_EDITOR.md section 10.4).
 *
 * A file is a list of lines; each keeps its exact text and line ending, so
 * an unedited file serializes back byte-for-byte. Lines are classified the
 * way cpmemu's config.c reads them: blank, comment (# or ;), [SECTION],
 * INCLUDE, key = value, or invalid (no '='). A key line also records the
 * spans of its key, value and inline comment, and its resolved key name
 * (with the [SECTION] prefix applied the way config.c does). */

#include <stdint.h>
#include "json.h"

typedef enum { LK_BLANK, LK_COMMENT, LK_SECTION, LK_INCLUDE, LK_KEY, LK_INVALID } line_kind_t;

typedef struct {
    char        *text;      /* the line, without its terminator           */
    char         eol[3];    /* "\r\n", "\n" or "" (last line, no newline) */
    line_kind_t  kind;
    int          key_s, key_e;      /* LK_KEY: key span in text           */
    int          val_s, val_e;      /* LK_KEY: value span (may be empty)  */
    int          cmt_s;             /* LK_KEY: inline comment start, -1   */
    char         section[64];       /* active [SECTION] prefix ("SIO2_")  */
    char        *full_key;          /* LK_KEY: resolved key, upper case   */
    char        *include;           /* LK_INCLUDE: the path as written    */
} cnf_line_t;

typedef struct cnf_file {
    char        *path;      /* absolute                                    */
    char        *rel;       /* relative to the profiles folder (display)   */
    cnf_line_t  *lines;
    int          n, cap;
    uint64_t     mtime;     /* last write time when loaded (FILETIME)      */
    int          dirty;     /* changed since loaded                        */
    int          writable;  /* inside the profiles folder                  */
} cnf_file_t;

/* A profile: its top file and every file it INCLUDEs, in first-visit
 * order. Keys are read in parse order (an INCLUDE splices in its file), so
 * the effective value of a key is its last occurrence in that order. */
typedef struct {
    char        *dir;       /* the profiles folder (absolute)              */
    cnf_file_t **files;     /* files[0] is the top file                    */
    int          nfiles;
} cnf_profile_t;

/* Load one file. Returns NULL if it can't be read. */
cnf_file_t *cnf_load_file(const char *path, const char *profiles_dir);
void        cnf_free_file(cnf_file_t *f);
/* The file's exact bytes (lines + their terminators). Caller frees. */
char       *cnf_serialize(const cnf_file_t *f, size_t *len);

/* Load `name` (profiles\<name>.cnf) and its INCLUDE tree (depth 8). On
 * failure returns NULL and puts a reason in err. */
cnf_profile_t *cnf_load_profile(const char *profiles_dir, const char *name,
                                char *err, size_t errlen);
void           cnf_free_profile(cnf_profile_t *p);
cnf_file_t    *cnf_find_file(const cnf_profile_t *p, const char *rel);

/* Where a key's effective (last, in parse order) definition is. */
typedef struct { cnf_file_t *file; int line; } cnf_ref_t;
int cnf_effective(const cnf_profile_t *p, const char *full_key, cnf_ref_t *out);

/* Edits. `group_of` maps a resolved key to its card-instance group name
 * (from the schema) so a new key lands in its card's block; it may return
 * NULL for an unknown key. `title_of` gives a card title for a new block
 * comment (may be NULL). Each returns 0 or -1 with a reason in err. */
typedef const char *(*cnf_group_fn)(const char *full_key, void *ctx);
int cnf_set(cnf_profile_t *p, cnf_file_t *target, const char *full_key,
            const char *value, cnf_group_fn group_of, void *ctx,
            char *err, size_t errlen);
int cnf_remove(cnf_profile_t *p, cnf_file_t *target, const char *full_key,
               char *err, size_t errlen);

/* Companion command comments (COMPANIONS.md section 9): remove every
 * "#>" line from the profile's writable files, then write "#> cmds[i]"
 * on the line after the effective definition of keys[i] (a card's on/off
 * key), in order. A file whose text comes out the same is left alone;
 * others are marked dirty. Ordinary "#" comments are never touched.
 * Returns how many files changed. */
int cnf_set_commands(cnf_profile_t *p, const char *const *keys,
                     const char *const *cmds, int n);

/* The line model as JSON (one object per file). */
void cnf_profile_json(const cnf_profile_t *p, sb_t *out);

/* Absolute path of an INCLUDE argument, relative to the including file's
 * folder (as config.c resolves it). Caller frees. */
char *cnf_include_path(const cnf_file_t *from, const char *inc);

/* Resolve a key the way config.c does: a bare key gets the section
 * prefix unless it already starts with it. Upper-cases. Caller frees. */
char *cnf_resolve_key(const char *raw_key, const char *section_prefix);

#endif
