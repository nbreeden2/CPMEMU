#include "cromemco_d7a_card.h"
#include "s100.h"
#include "config.h"
#include "io.h"        /* io_add_wait - 5us analog settling delay */

#include <stdio.h>
#include <string.h>

/* Phase C7.1: pure loopback. Analog OUT stores the byte in
 * last_analog_out[N]; analog IN returns the same. Digital port
 * works the same way (OUT == IN). That's enough to verify
 * MON> CARD lists the card and that port wiring is correct
 * (OU 18 5A / IN 18 -> 5A; OU 1F 99 / IN 1F -> 99). The TCP
 * player wire and the audio mixing path land in C7.3+. */

#define D7A_NUM_ANALOG 7   /* channels 1..7 occupy port_base+1..+7 */

/* Real D+7A hardware imposes a 5us settling delay on every analog
 * port access - the CPU is held in WAIT state while the ADC settles
 * or the DAC slews. At 4 MHz, 5us = 20 T-states. Period software
 * (MUSIC.COM, SPEECH.COM, ...) counted on this in its sample-rate
 * timing loops; if we leave it out, those loops run ~50% faster
 * than on real iron and the audio comes out at the wrong pitch even
 * with CPU_SPEED=4. The digital port has no settling delay - the
 * latch is combinational. */
#define D7A_ANALOG_WAIT_TSTATES 20

static uint8_t g_port_base = 0x18;
static uint8_t g_digital;                    /* shared by IN and OUT in loopback */
static uint8_t g_analog[D7A_NUM_ANALOG];     /* indexed 0..6 for channels 1..7 */

static uint8_t d7a_port_in(uint8_t port) {
    uint8_t off = (uint8_t)(port - g_port_base);
    if (off == 0)              return g_digital;
    if (off <= D7A_NUM_ANALOG) {
        io_add_wait(D7A_ANALOG_WAIT_TSTATES);
        return g_analog[off - 1];
    }
    return 0xFF;
}

static void d7a_port_out(uint8_t port, uint8_t val) {
    uint8_t off = (uint8_t)(port - g_port_base);
    if (off == 0) {
        g_digital = val;
        return;
    }
    if (off <= D7A_NUM_ANALOG) {
        io_add_wait(D7A_ANALOG_WAIT_TSTATES);
        g_analog[off - 1] = val;
        return;
    }
}

static void d7a_reset(void) {
    g_digital = 0;
    memset(g_analog, 0, sizeof g_analog);
}

static s100_card_t d7a_card = {
    .name     = "Cromemco D+7A I/O",
    .port_in  = d7a_port_in,
    .port_out = d7a_port_out,
    .reset    = d7a_reset,
};

void cromemco_d7a_card_init(uint8_t port_base) {
    g_port_base = port_base;
    d7a_reset();

    uint8_t ports[8];
    for (int i = 0; i < 8; i++) ports[i] = (uint8_t)(port_base + i);
    s100_register(&d7a_card, ports, sizeof ports, 0, 0);

    log_status("d7a: port base=%02X (loopback - C7.1, no player yet)\n",
               port_base);
}
