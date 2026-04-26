#ifndef CPMEMU_SOUND_H
#define CPMEMU_SOUND_H

#include <stdint.h>

/* Sound card — a stripped-down "C64 audio section" S-100 card.
 *
 * Bus side (one byte at one S-100 port, default 80h):
 *   write   0000_xxxx     — STOP  (lower nibble ignored)
 *           0001_nnnn     — PLAY song nnnn (0..15)
 *           anything with bits 7..5 set is ignored (must-be-zero)
 *   read    0000_xxxx     — playback stopped
 *           0001_vvvv     — song vvvv playing
 *
 * Audio side (TCP client connecting out to sound-player):
 *   PLAY/STOP/PING frames in, NOW_PLAYING/NOW_STOPPED/PONG frames
 *   out. The card's read register is driven entirely by the player's
 *   acknowledgement frames — cpmemu does not infer state. If the
 *   player is unreachable, writes are dropped and reads return 0x00.
 *   See SOUND_CARD.md §6.1 for the wire format.
 *
 * bus_port:  S-100 port number (configurable; 0x80 default)
 * tcp_host:  IPv4 dotted-quad or hostname for sound-player
 * tcp_port:  TCP port on tcp_host
 */
void sound_init(uint8_t bus_port, const char *tcp_host, uint16_t tcp_port);

#endif
