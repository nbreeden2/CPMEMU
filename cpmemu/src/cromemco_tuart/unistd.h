/* unistd.h shim for MSVC. The vendored cromemco-tu-art.c uses only
 * close() and write() from POSIX file I/O; MSVC has both in <io.h>
 * under the same names (deprecation warnings silenced repo-wide via
 * /D_CRT_SECURE_NO_WARNINGS). */

#ifndef CPMEMU_CROMEMCO_TUART_UNISTD_H
#define CPMEMU_CROMEMCO_TUART_UNISTD_H

#include <io.h>

#endif
