#ifndef CPMEMU_SNAPSHOT_H
#define CPMEMU_SNAPSHOT_H

/* Phase 1: emulator state snapshot/restore — CPU + 64 K RAM only.
 *
 * A snapshot lives in a folder (not a single file). The folder
 * contains:
 *   manifest.txt   key=value text, includes format version, save
 *                  timestamp, cpmemu version, list of card sections.
 *                  In Phase 1 the cards= line is empty.
 *   cpu.bin        38-byte binary dump of the Z80 register file
 *                  (PC, SP, AF, BC, DE, HL, IX, IY, shadow set,
 *                  I, R, IM, IFF1/IFF2, halted, cycles), explicit
 *                  little-endian byte order.
 *   ram.bin        65,536-byte raw dump of g_mem[].
 *
 * Phase 2+ will add card-<NAME>.bin entries with per-card internal
 * state and populate the manifest's cards= list.
 *
 * Path may be relative (resolved against cpmemu's current working
 * directory) or absolute. The folder is created if missing; any
 * existing contents are overwritten without prompt.
 */

/* Save the current emulator state. Returns 0 on success, -1 on
 * failure (with an error message on stderr). */
int snapshot_save(const char *path);

/* Restore emulator state from a snapshot folder previously written
 * by snapshot_save(). Validates the manifest version and refuses to
 * load anything newer than this build understands. Returns 0 on
 * success, -1 on failure (with an error message on stderr; CPU and
 * RAM may be partially written if a read fails midway). */
int snapshot_restore(const char *path);

#endif
