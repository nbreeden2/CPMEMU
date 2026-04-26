#ifndef CPMEMU_SOUND_H
#define CPMEMU_SOUND_H

#include <stdint.h>

/* Sound card — a stripped-down "C64 audio section" S-100 card.
 *
 * One byte at one port (default 80h, configurable via SOUND_PORT in
 * CPMEMU.CNF):
 *
 *   write   0000_xxxx     — STOP  (lower nibble ignored)
 *           0001_nnnn     — PLAY song nnnn (0..15)
 *           anything with bits 7..5 set is ignored (must-be-zero)
 *
 *   read    0000_xxxx     — playback stopped
 *           0001_vvvv     — song vvvv playing
 *
 * See SOUND_CARD.md at the repo root for the full design.
 *
 * Step 1 (this build): pure bus stub. The card mirrors the most
 * recent valid write back on read; there is no TCP link to a player
 * yet, no actual audio. Verifiable end-to-end via MON> O 80 12 /
 * MON> I 80 and watching MON> R clear the state. */
void sound_init(uint8_t port);

#endif
