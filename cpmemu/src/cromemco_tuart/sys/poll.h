/* sys/poll.h shim. The vendored cromemco-tu-art.c #includes this
 * transitively but doesn't actually call poll() from any code path
 * we compile. Empty header satisfies the include. */

#ifndef CPMEMU_CROMEMCO_TUART_SYS_POLL_H
#define CPMEMU_CROMEMCO_TUART_SYS_POLL_H

#ifndef _WIN32
/* Linux: the real header. These stand-ins only translate for MSVC (and
 * pass through here, one to the next, down to the system header). */
#include_next <sys/poll.h>
#else

#endif /* _WIN32 */
#endif
