/* Standalone test for the VT132 AUX-port relay in serial_cmd.c.
 *
 * Compiles the real serial_cmd.c against stubs for tty.c / control.c and
 * a capturing AUX backend, then feeds byte streams through the cmd
 * backend's tx() and checks the console/AUX partition.
 *
 * Build + run (from cpmemu/):
 *   cl /nologo /I src test\test_aux_relay.c src\serial_cmd.c /Fe:build\test_aux_relay.exe
 *   build\test_aux_relay.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "serial.h"

/* ---- capture buffers ------------------------------------------------ */
static uint8_t con_out[4096]; static int con_len = 0;
static uint8_t aux_out[4096]; static int aux_len = 0;

static void reset_capture(void) { con_len = 0; aux_len = 0; }

/* ---- stubs for tty.c / control.c symbols serial_cmd.c references ----- */
void    tty_tx(uint8_t ch)                    { con_out[con_len++] = ch; }
uint8_t tty_rx(void)                          { return 0; }
int     tty_rx_ready(void)                    { return 0; }
void    control_event_console_output(uint8_t b) { (void)b; }  /* mirrors tty_tx; not counted */

/* ---- capturing AUX backend ------------------------------------------ */
static void aux_tx(serial_backend_t *b, uint8_t v) { (void)b; aux_out[aux_len++] = v; }
static serial_backend_t test_aux = { .name = "test-aux", .tx = aux_tx };

/* ---- helpers -------------------------------------------------------- */
static int failures = 0;

static int chk(const char *name, const uint8_t *got, int gotlen,
               const uint8_t *want, int wantlen) {
    if (gotlen == wantlen && memcmp(got, want, gotlen) == 0) return 1;
    printf("FAIL %s\n  want:", name);
    for (int i = 0; i < wantlen; i++) printf(" %02X", want[i]);
    printf("\n  got :");
    for (int i = 0; i < gotlen; i++) printf(" %02X", got[i]);
    printf("\n");
    failures++;
    return 0;
}

static void feed(const uint8_t *bytes, int n) {
    serial_backend_t *cmd = serial_cmd_get();
    for (int i = 0; i < n; i++) cmd->tx(cmd, bytes[i]);
}

#define ENTER 0x1B,'[','?','3','8','h'
#define EXIT  0x1B,0x03

int main(void) {
    serial_backend_t *cmd = serial_cmd_get();
    serial_cmd_set_aux(&test_aux);

    /* 1. plain text, no escapes — all to console */
    reset_capture();
    { uint8_t in[] = {'A','B','C'};
      feed(in, sizeof in);
      uint8_t con[] = {'A','B','C'};
      chk("plain/con", con_out, con_len, con, sizeof con);
      chk("plain/aux", aux_out, aux_len, NULL, 0); }

    /* 2. enter, three data bytes incl GS, exit — data to aux, brackets eaten */
    reset_capture();
    { uint8_t in[] = {ENTER, 'G','S',0x1D, EXIT};
      feed(in, sizeof in);
      uint8_t aux[] = {'G','S',0x1D};
      chk("vec/con", con_out, con_len, NULL, 0);
      chk("vec/aux", aux_out, aux_len, aux, sizeof aux); }

    /* 3. tekClear inside AUX: ESC DC1, ESC FF — ESC is data (not ETX),
     *    forward both bytes each time */
    reset_capture();
    { uint8_t in[] = {ENTER, 0x1B,0x11, 0x1B,0x0C, EXIT};
      feed(in, sizeof in);
      uint8_t aux[] = {0x1B,0x11, 0x1B,0x0C};
      chk("tekclear/con", con_out, con_len, NULL, 0);
      chk("tekclear/aux", aux_out, aux_len, aux, sizeof aux); }

    /* 4. PLOT -m message path: aux text, drop to console, back to aux */
    reset_capture();
    { uint8_t in[] = {ENTER, 'X','Y', EXIT, 'H','i', ENTER, 'Z', EXIT};
      feed(in, sizeof in);
      uint8_t con[] = {'H','i'};
      uint8_t aux[] = {'X','Y','Z'};
      chk("msg/con", con_out, con_len, con, sizeof con);
      chk("msg/aux", aux_out, aux_len, aux, sizeof aux); }

    /* 5. incomplete enter prefix then mismatch — flush held prefix verbatim */
    reset_capture();
    { uint8_t in[] = {0x1B,'[','?','3','Q'};
      feed(in, sizeof in);
      uint8_t con[] = {0x1B,'[','?','3','Q'};
      chk("partial/con", con_out, con_len, con, sizeof con);
      chk("partial/aux", aux_out, aux_len, NULL, 0); }

    /* 6. double ESC before a valid enter — lone ESC to console, rest diverts */
    reset_capture();
    { uint8_t in[] = {0x1B, ENTER, 'A', EXIT};
      feed(in, sizeof in);
      uint8_t con[] = {0x1B};
      uint8_t aux[] = {'A'};
      chk("dupesc/con", con_out, con_len, con, sizeof con);
      chk("dupesc/aux", aux_out, aux_len, aux, sizeof aux); }

    /* 7. reset() while AUX-on returns stream to console */
    reset_capture();
    { uint8_t in1[] = {ENTER, 'Q'};
      feed(in1, sizeof in1);                 /* now AUX-on, 'Q' went to aux */
      cmd->reset(cmd);
      uint8_t in2[] = {'R'};
      feed(in2, sizeof in2);                 /* should hit console now */
      uint8_t con[] = {'R'};
      uint8_t aux[] = {'Q'};
      chk("reset/con", con_out, con_len, con, sizeof con);
      chk("reset/aux", aux_out, aux_len, aux, sizeof aux); }

    /* 8. no AUX wired — pure pass-through, enter sequence reaches console */
    reset_capture();
    serial_cmd_set_aux(NULL);
    { uint8_t in[] = {ENTER, 'A', EXIT};
      feed(in, sizeof in);
      uint8_t con[] = {ENTER, 'A', EXIT};
      chk("noaux/con", con_out, con_len, con, sizeof con);
      chk("noaux/aux", aux_out, aux_len, NULL, 0); }

    printf(failures ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", failures);
    return failures ? 1 : 0;
}
