#ifndef _WIN32
#include_next <sys/time.h>
#endif
/* empty stub: MSVC lacks <sys/time.h>; the WDI includes it but
 * does not use gettimeofday/timeval. */
