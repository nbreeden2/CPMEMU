/* fif_os.h — small OS portability shim (MSVC + MinGW).
 *
 * MSVC's <sys/stat.h> lacks the POSIX S_ISDIR/S_ISREG macros (it exposes
 * _S_IFMT/_S_IFDIR/_S_IFREG instead), and has no <dirent.h>. This header
 * supplies the stat-mode macros when missing; directory enumeration uses the
 * CRT _findfirst/_findnext API (present in both toolchains) at the call site.
 * LOCAL USE ONLY (see README.md).
 */

#ifndef FIFC_FIF_OS_H
#define FIFC_FIF_OS_H

#include <sys/stat.h>

#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif

#endif /* FIFC_FIF_OS_H */
