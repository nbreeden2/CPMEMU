/* fif_diskmap.h — load a diskmap.json (drive-letter -> host path) and mount.
 *
 * Mirrors fifDirSrv 0.2.0  fdc/disk/fif/drive.py DriveMap.load()+process():
 * a JSON object mapping single-letter drives to host paths; each path is
 * stat'd and mounted as IMG (regular file .dsk/.hdd) or DIR (.unpacked
 * directory tree). The JSON/observer/timer machinery is replaced by a tiny
 * dependency-free object parser. LOCAL USE ONLY (see README.md).
 */

#ifndef FIFC_FIF_DISKMAP_H
#define FIFC_FIF_DISKMAP_H

#include "fif_disk.h"

/* Map a drive letter (A/B/C/D/I, case-insensitive) to its FIF unit-select
 * value (1/2/4/8/15), or 0 if not a recognized drive. */
int fif_drive_letter_unit(char letter);

/* Load diskmap.json at `path` and mount every listed drive on `dm`
 * (which must already be fif_drivemap_init'd). Unknown drive letters and
 * missing/unstattable paths are skipped. Returns the number of drives
 * mounted, or -1 if the file can't be read. */
int fif_drivemap_load_diskmap(fif_drivemap_t *dm, const char *path);

/* stat() a drive path. On Linux, if that fails, look for the last name in
 * its folder ignoring case (a diskmap written on Windows may say
 * hd-mbasic.unpacked for hd-MBASIC.unpacked) and, if found, correct `path`
 * in place (it must hold at least pathsz bytes). Returns stat()'s result. */
struct stat;
int fif_stat_ci(char *path, size_t pathsz, struct stat *st);

/* Reload: unmount everything, then re-read the diskmap and re-mount — for
 * DIR drives this re-runs build_directory so host-side file edits become
 * visible to CP/M (the /reload dev-loop primitive). Returns mounted count
 * (>=0) or -1 if the map can't be read. */
int fif_drivemap_reload(fif_drivemap_t *dm, const char *path);

/* Save the current mounts back to diskmap.json (the /save primitive). Writes
 * a `{ "A": "path", ... }` object for every non-LOCAL drive (paths are the
 * resolved/absolute forms). Returns 0 on success, -1 on I/O error. */
int fif_drivemap_save(fif_drivemap_t *dm, const char *path);

#endif /* FIFC_FIF_DISKMAP_H */
