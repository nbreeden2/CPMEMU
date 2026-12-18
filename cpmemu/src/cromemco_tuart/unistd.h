/* unistd.h shim for MSVC. The vendored cromemco-tu-art.c uses only
 * close() and write() from POSIX file I/O; MSVC has both in <io.h>
 * under the same names (deprecation warnings silenced repo-wide via
 * /D_CRT_SECURE_NO_WARNINGS). */

#ifndef CPMEMU_CROMEMCO_TUART_UNISTD_H
#define CPMEMU_CROMEMCO_TUART_UNISTD_H

#ifndef _WIN32
/* Linux: the real header. These stand-ins only translate for MSVC (and
 * pass through here, one to the next, down to the system header). */
#include_next <unistd.h>
#else

#include <io.h>

#endif /* _WIN32 */
#endif
