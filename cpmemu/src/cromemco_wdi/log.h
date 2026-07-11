/* log.h shim. Upstream uses an ESP-IDF-style logging API
 * (LOGE/LOGW/LOGI/LOGD with a TAG argument). We don't have that
 * facility; the FDC uses LOGW for "unknown command", "disk image
 * has unknown format", etc. - all conditions a developer wants
 * to see at console-level, not buried. Route everything to
 * stderr with a one-line "[TAG] ..." prefix, same as the TUART
 * shim's LOGE. */

#ifndef CPMEMU_CROMEMCO_FDC_LOG_H
#define CPMEMU_CROMEMCO_FDC_LOG_H

#include <stdio.h>

#define LOGE(tag, ...) do { \
    fprintf(stderr, "[%s] ", (tag));    \
    fprintf(stderr, __VA_ARGS__);       \
    fputc('\n', stderr);                \
} while (0)

#define LOGW(tag, ...) LOGE(tag, __VA_ARGS__)
#define LOGI(tag, ...) LOGE(tag, __VA_ARGS__)
#define LOGD(tag, ...) ((void)0)
/* The WDI also uses a plain LOG(tag, ...) for its init map dump; route it
 * to LOGD (quiet) so C8.1 doesn't spam - promote to LOGI if useful later. */
#define LOG(tag, ...)  LOGD(tag, __VA_ARGS__)

#ifndef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL
#endif

#endif
