#ifndef CPMEMU_IMSAI_VIO_H
#define CPMEMU_IMSAI_VIO_H

#include <stddef.h>
#include <stdint.h>

/* IMSAI VIO video board (VIO_CARD.md). A memory-mapped 4K block and no
 * I/O ports:
 *
 *   base + 000-7FF  video refresh RAM (2K; 80x24 uses 000-77F)
 *   base + 7FF      command port: a write also latches D0-D4
 *   base + 800-FFF  VIOROM firmware (ROM), "VI0" in its last 3 bytes
 *
 * Latch bits: 0 /W80 (1 = 40 columns), 1 /L24 (1 = 12 lines),
 * 3-2 MD1-MD0 (00 blank, 01 upper 128 + reverse, 10 lower 128 + reverse,
 * 11 all 256), 4 VIDREV (whole-screen reverse).
 *
 * Call imsai_vio_init after the boot ROM (ROM=) is loaded and after
 * s100_init. It loads the firmware, marks it ROM and registers the
 * screen RAM watch. Returns 0, or -1 with a message for the user in
 * err (the caller prints it and exits 2): the firmware file failed to
 * load, lies outside the board's ROM window, or the boot ROM already
 * occupies the board's 4K block. */
int imsai_vio_init(char *err, size_t errlen);

/* Reload the firmware after a power cycle cleared the ROM marks
 * (machine_power_on). No-op when the card is not installed. */
void imsai_vio_power_on(void);

/* The `vio:` serial backend: the VIO keyboard. Input = keys typed in
 * vio-display, then the cpmemu console's keys; output is dropped. A
 * singleton, usable before imsai_vio_init (io_init picks backends first). */
struct serial_backend;
struct serial_backend *imsai_vio_kbd_backend(void);

/* Live state for MON> and the control port. */
uint8_t  imsai_vio_latch(void);
uint16_t imsai_vio_base(void);

#endif
