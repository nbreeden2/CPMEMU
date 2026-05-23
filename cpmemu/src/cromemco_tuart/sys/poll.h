/* sys/poll.h shim. The vendored cromemco-tu-art.c #includes this
 * transitively but doesn't actually call poll() from any code path
 * we compile. Empty header satisfies the include. */

#ifndef CPMEMU_CROMEMCO_TUART_SYS_POLL_H
#define CPMEMU_CROMEMCO_TUART_SYS_POLL_H

#endif
