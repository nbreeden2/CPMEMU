#ifndef CPMEMU_SOUND_H
#define CPMEMU_SOUND_H

#include <stdint.h>

/* Sound card — a stripped-down "C64 audio section" S-100 card.
 *
 * Bus side (one byte at one S-100 port, default B0h):
 *   write   0000_xxxx     — STOP  (bit 5 and lower nibble ignored)
 *           0001_nnnn     — PLAY song nnnn (0..15) ONCE; auto-stops at end
 *           0011_nnnn     — PLAY song nnnn LOOP; repeats until STOP
 *           anything with bits 7..6 set is ignored (must-be-zero)
 *   read    0000_xxxx     — playback stopped or once-mode song ended
 *           0001_vvvv     — song vvvv playing in once mode
 *           0011_vvvv     — song vvvv playing in loop mode
 *
 * Audio side (TCP client connecting out to sound-player):
 *   PLAY/STOP/PING frames in, NOW_PLAYING/NOW_STOPPED/PONG frames
 *   out. PLAY payload is [u8 song, u8 flags] (flags bit 0 = loop).
 *   NOW_PLAYING payload mirrors that. The card's read register is
 *   driven entirely by the player's acknowledgement frames — cpmemu
 *   does not infer state. If the player is unreachable, writes are
 *   dropped and reads return 0x00. End-of-song in once mode arrives
 *   as a NOW_STOPPED initiated by the player without any 8080 write.
 *   See SOUND_CARD.md §6.1 for the wire format.
 *
 * bus_port:  S-100 port number (configurable; 0xB0 default)
 * tcp_host:  IPv4 dotted-quad or hostname for sound-player
 * tcp_port:  TCP port on tcp_host
 */
void sound_init(uint8_t bus_port, const char *tcp_host, uint16_t tcp_port);

/* Cart-introspection (SOUND_CARD.md §6.1, frames CART_QUERY /
 * CART_INFO). Used by MON> CART to show what the running player has
 * loaded. */

#define SOUND_CART_MAX_SLOTS 16
#define SOUND_CART_NAME_MAX  32

#define SOUND_FMT_UNKNOWN 0
#define SOUND_FMT_MIDI    1
#define SOUND_FMT_SID     2
#define SOUND_FMT_WAV     3

typedef struct {
    uint8_t slot;                       /* 0..15 */
    uint8_t format;                     /* SOUND_FMT_* */
    char    name[SOUND_CART_NAME_MAX + 1]; /* NUL-terminated, ASCII */
} sound_cart_slot_t;

typedef struct {
    int                connected;       /* 1 if the player responded */
    int                n_slots;         /* count actually populated */
    sound_cart_slot_t  slots[SOUND_CART_MAX_SLOTS];
} sound_cart_info_t;

/* Synchronously query the player; blocks up to ~500ms. Returns 0 on
 * success (out is filled), -1 on no-player / timeout / parse failure
 * (out is zeroed). */
int sound_query_cart(sound_cart_info_t *out);

#endif
