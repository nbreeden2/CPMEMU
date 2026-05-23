/* log.h shim. Z80pack's log.h provides leveled LOG / LOGE / LOGW /
 * LOGI macros. The vendored TU-ART code only uses LOGE (error). Map
 * it to a one-line stderr write so the error survives without
 * pulling in Z80pack's whole logging framework. */

#ifndef CPMEMU_CROMEMCO_TUART_LOG_H
#define CPMEMU_CROMEMCO_TUART_LOG_H

#include <stdio.h>

#define LOGE(tag, ...) do { \
    fprintf(stderr, "[%s] ", (tag));      \
    fprintf(stderr, __VA_ARGS__);         \
    fputc('\n', stderr);                  \
} while (0)

/* The upstream code references LOG_LOCAL_LEVEL once via #ifdef; the
 * real definition lives in Z80pack's log.h. Stubbing as an empty
 * macro means the local-level conditional in cromemco-tu-art.c
 * compiles harmlessly. */
#ifndef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL
#endif

#endif
