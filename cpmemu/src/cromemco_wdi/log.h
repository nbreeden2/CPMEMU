/* log.h shim for the vendored Cromemco WDI. Upstream uses an ESP-IDF
 * style logging API (LOGE/LOGW/LOGI/LOGD + TAG). We map it to stderr by
 * severity:
 *   LOGE - genuine faults (disk write error, illegal address, DMA
 *          overflow). Keep visible.
 *   LOGW - config/edge warnings (missing hd image, unknown geometry,
 *          unexpected port read). Keep visible.
 *   LOGI - per-operation tracing (every SEEK / READ / WRITE / COMMAND /
 *          sector-pulse count). Invaluable during bring-up, but it
 *          FLOODS the console once an OS is actually running (Cromix
 *          does thousands of disk ops), so route it to no-op. Flip it to
 *          LOGE if you need the trace back for debugging.
 *   LOGD / LOG - already quiet. */

#ifndef CPMEMU_CROMEMCO_WDI_LOG_H
#define CPMEMU_CROMEMCO_WDI_LOG_H

#include <stdio.h>

#define LOGE(tag, ...) do { \
    fprintf(stderr, "[%s] ", (tag));    \
    fprintf(stderr, __VA_ARGS__);       \
    fputc('\n', stderr);                \
} while (0)

#define LOGW(tag, ...) LOGE(tag, __VA_ARGS__)
#define LOGI(tag, ...) ((void)0)     /* per-op trace - quiet in production */
#define LOGD(tag, ...) ((void)0)
#define LOG(tag, ...)  ((void)0)

#ifndef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL
#endif

#endif
