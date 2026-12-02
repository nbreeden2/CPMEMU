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

/* --show-companions [--json]: parse a config and list its companion
 * programs (COMPANIONS.md section 5): the command line that starts each
 * one and whether the profile autostarts it, or why it can't be started.
 * Arguments as tooling_dry_run. Returns 0, or 2 if the config has errors
 * or the profile is missing. */
int tooling_show_companions(const char *cnf_path, int is_profile, int json);

#endif
