/* serial_midi_posix.c - MIDI output on Linux. Not built yet: the ALSA
 * backend comes in phase 3 (LINUX_PORT.md section 6.7). Until then a
 * midi: backend fails to open, and the channel is idle. */

#include "serial_midi.h"
#include <stdio.h>

serial_backend_t *serial_midi_new(const char *opts) {
    fprintf(stderr, "serial_midi: MIDI output is not supported on Linux "
                    "yet (%s)\n", opts ? opts : "");
    return NULL;
}
