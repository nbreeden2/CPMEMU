/* fif_local_glue.h — in-process bridge from cpmemu's FIF port-FDh handler
 * to the C disk core (Path A, FIF=local).
 *
 * cpmemu's fif.c assembles a 7-byte Data Descriptor (DD) in CP/M RAM exactly
 * as for the TCP transport; instead of base64/CRC-framing it over a socket to
 * fdcServer, the FIF=local path calls fif_local_execute_dd() which reads the
 * DD, runs fif_execute_command(), and writes the result + (for READ) the
 * sector bytes straight back to emulated RAM.
 *
 * fifc stays free of cpmemu headers: the embedder supplies two host-memory
 * hooks (cpmemu forwards them to memory.h's inlines; tests mock them).
 * LOCAL USE ONLY (see README.md).
 */

#ifndef FIFC_FIF_LOCAL_GLUE_H
#define FIFC_FIF_LOCAL_GLUE_H

#include <stdint.h>
#include <stddef.h>

/* Provided by the embedder (cpmemu adapter, or a test). */
uint8_t fif_host_mem_read(uint16_t addr);
void    fif_host_mem_write(uint16_t addr, uint8_t val);

/* Create the drive map and mount everything in diskmap.json. Returns the
 * number of drives mounted (>=0), or -1 if the map can't be read (the map is
 * still created so all drives are LOCAL/IGNORED). Call once at startup. */
int  fif_local_init(const char *diskmap_path);

/* Tear down the drive map. */
void fif_local_shutdown(void);

/* 1 once fif_local_init has created a drive map (FIF=local is active). */
int  fif_local_active(void);

/* Execute the DD registered at dd_addr: read it from emulated RAM, dispatch
 * through fif_execute_command, and write the result byte (+ READ data) back. */
void fif_local_execute_dd(uint16_t dd_addr);

/* The same for a DD captured earlier (cpmemu's disk timing reads the DD
 * at OUT FDh and runs it when the modelled drive is done). The result
 * byte still goes to dd_addr + 1; WRITE data is read from RAM now. */
void fif_local_execute_ddbytes(uint16_t dd_addr, const uint8_t dd[7]);

/* Query the LIVE directory model of a mounted .unpacked (DIR) drive: is
 * `name` ("NAME.EXT", case-insensitive 8.3) present for user `user`? The
 * directory is re-parsed on every CP/M write, so this reflects both mount-
 * time staging and files CP/M produced mid-session. `letter` is a drive
 * letter (A..P/I, case-insensitive). Returns 1 if present, 0 if absent, or
 * -1 if that drive isn't a mounted DIR drive (IMG / unmounted / bad letter).
 * Powers the turnkey .EXIST/.EXISTNOT asserts (and later .IFEXIST). */
int fif_local_file_exists(char letter, int user, const char *name);

/* ---- mount control (turnkey .MOUNT/.UNMOUNT/.RELOAD/.SAVE) ------------ *
 * These wrap the fifc mount primitives against the in-process drive map.
 * `path` resolves like a diskmap entry: relative to the diskmap.json's
 * directory unless absolute. SAFETY: re-mounting / reloading a drive CP/M
 * has already selected triggers the disk-change ([B1]) halt — mount/reload
 * a drive letter CP/M has not yet logged in. */

/* Mount `path` on `letter` (DIR if a directory, IMG if a regular file).
 * Returns 0 ok, -1 bad drive letter, -2 path missing/not a dir-or-file,
 * -3 the mount itself failed (won't fit / can't scan). */
int fif_local_mount(char letter, const char *path, int write_protected);

/* Detach any backend on `letter` (-> LOCAL). 0 ok, -1 bad letter. */
int fif_local_unmount(char letter);

/* Re-mount `letter`'s CURRENT backend in place (DIR: rebuild the synthetic
 * directory so host-side edits show up). 0 ok, -1 bad letter, -2 nothing
 * mounted, -3 re-mount failed. */
int fif_local_reload(char letter);

/* Reload the WHOLE diskmap (unmount all + re-read it). Returns the mounted
 * count (>=0) or -1 if the map can't be read. */
int fif_local_reload_all(void);

/* Write the current mounts back to the diskmap.json. 0 ok, -1 on error. */
int fif_local_save(void);

/* Drive backend kind: 2 = DIR (.unpacked), 1 = IMG (.dsk/.hdd),
 * 0 = LOCAL/unmounted, -1 = bad drive letter. */
int fif_local_drive_type(char letter);

/* Describe drive slot `idx` (0..4 = A,B,C,D,I) for the disk activity view:
 * letter, FIF unit number (1,2,4,8,15), backend kind (as fif_local_drive_type),
 * tracks and sectors per track of its geometry, write protect, and its path
 * ("" when unmounted). Returns 0 ok, -1 bad index or internal backend off. */
int fif_local_drive_geom(int idx, char *letter, int *unit, int *type,
                         int *tracks, int *sectors, int *wp,
                         char *path, size_t pathsz);

/* Copy drive `letter`'s current backend path (IMG image file or DIR root) into
 * `out`. 0 ok, -1 bad drive letter, -2 nothing mounted (out set to ""). */
int fif_local_drive_path(char letter, char *out, size_t outsz);

/* Copy the diskmap.json's own directory (where relative image paths resolve,
 * i.e. the folder to list for available images) into `out`. 0 ok, -1 if the
 * internal backend isn't active. Empty string means the current directory. */
int fif_local_diskmap_dir(char *out, size_t outsz);

/* ---- artifact host paths (turnkey .GET/.PUT, DIR drives) -------------- *
 * Build the host path "<root>/<user>/<NAME>" for a file on a mounted DIR
 * drive (the .unpacked convention: CP/M files are host files under numbered
 * user dirs). `name` is upper-cased. Returns 0 ok, -1 if `letter` isn't a
 * mounted DIR drive. The file need NOT exist (caller checks). */
int fif_local_host_path(char letter, int user, const char *name,
                        char *out, size_t outsz);

#endif /* FIFC_FIF_LOCAL_GLUE_H */
