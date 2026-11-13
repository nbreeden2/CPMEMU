#ifndef CPMEMU_TOOLING_H
#define CPMEMU_TOOLING_H

/* Profile tooling (PROFILE_EDITOR.md section 8). Each prints to stdout and
 * returns the process exit code. None starts the CPU, opens a socket or
 * calls card init. */

/* --dump-schema: every card descriptor, key and cross-card rule, as JSON. */
int tooling_dump_schema(void);

/* --dump-default-cnf: the generated default profile (profiles\default.cnf). */
int tooling_dump_default_cnf(void);

/* --dry-run: parse a config with the real parser and report, as JSON, every
 * key with its file and line, the port map, the memory map, errors and
 * warnings, and the exit code a real start would give. `cnf_path` is the
 * file to parse; `is_profile` says it was named by --profile (a missing
 * profile is an error, a missing CPMEMU.CNF is not). Returns that exit
 * code. */
int tooling_dry_run(const char *cnf_path, int is_profile);

#endif
