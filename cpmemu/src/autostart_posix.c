/* autostart_posix.c - starting the display programs on Linux. Not built
 * yet: fork/exec with PR_SET_PDEATHSIG comes in phase 2 (LINUX_PORT.md
 * section 6.5). Until then each wanted program is logged with the command
 * to start it by hand. */

#include "autostart.h"
#include "companions.h"
#include "bglog.h"

void autostart_companions(void) {
    companion_t comp[COMP_MAX];
    int n = companions_resolve(comp, COMP_MAX);
    for (int i = 0; i < n; i++) {
        char cmd[700];
        if (!comp[i].autostart_key) continue;
        companions_command(&comp[i], cmd, sizeof cmd);
        bglog("autostart: not on Linux yet; start it by hand: %s", cmd);
    }
}

void autostart_shutdown(void) { }
