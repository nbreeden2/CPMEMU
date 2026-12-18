/* unistd.h shim. Maps POSIX file I/O (open/read/write/lseek/close)
 * to MSVC's _open/_read/etc via <io.h>.
 *
 * Critical: force _O_BINARY on every open(). Z80pack assumes a
 * POSIX world where text-vs-binary mode doesn't exist; on Windows,
 * a default-text open() on a disk-image file would have CRLF
 * translation applied to every read/write and corrupt sectors. We
 * shadow the O_RDONLY / O_RDWR / O_CREAT macros so the open() calls
 * in cromemco-fdc.c quietly get binary mode without patching
 * upstream. */

#ifndef CPMEMU_CROMEMCO_FDC_UNISTD_H
#define CPMEMU_CROMEMCO_FDC_UNISTD_H

#ifndef _WIN32
/* Linux: the real header. These stand-ins only translate for MSVC (and
 * pass through here, one to the next, down to the system header). */
#include_next <unistd.h>
#else

#include <io.h>
#include <fcntl.h>

#undef  O_RDONLY
#define O_RDONLY (_O_RDONLY | _O_BINARY)

#undef  O_RDWR
#define O_RDWR   (_O_RDWR   | _O_BINARY)

#undef  O_CREAT
#define O_CREAT  _O_CREAT

/* MSVC has no fsync(); _commit(fd) flushes a descriptor to disk. The FDC
 * itself doesn't call fsync, but the Cromemco WDI card's <unistd.h> angle-
 * include resolves to this shim (first on the /I path), so it's mapped here
 * too. */
#define fsync _commit

#endif /* _WIN32 */
#endif
