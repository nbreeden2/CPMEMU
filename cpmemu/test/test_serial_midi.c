/* Standalone test for the MIDI byte-stream parser (midi_parse.c) that
 * backs the `midi:` serial backend.
 *
 * Compiles the real parser and drives it with a capturing sink, then
 * checks the emitted short messages and SysEx buffers. No winmm, no
 * audio device — pure logic, deterministic.
 *
 * Build + run (from cpmemu/):
 *   cl /nologo /I src test\test_serial_midi.c src\midi_parse.c /Fe:build\test_serial_midi.exe
 *   build\test_serial_midi.exe
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "midi_parse.h"

/* ---- capturing sink ------------------------------------------------- */
static uint32_t shorts[64]; static int nshort;
static uint8_t  sysex_buf[256]; static int sysex_len; static int nsysex;

static void cap_short(void *ctx, uint32_t m) { (void)ctx; if (nshort < 64) shorts[nshort++] = m; }
static void cap_sysex(void *ctx, const uint8_t *d, int n) {
    (void)ctx; nsysex++; sysex_len = n;
    if (n > (int)sizeof sysex_buf) n = (int)sizeof sysex_buf;
    memcpy(sysex_buf, d, n);
}
static midi_sink_t cap = { NULL, cap_short, cap_sysex };

static midi_parser_t P;
static void reset_all(void) { nshort = 0; sysex_len = 0; nsysex = 0; midi_parser_reset(&P); }
static void feed(const uint8_t *b, int n) { for (int i = 0; i < n; i++) midi_parser_byte(&P, b[i], &cap); }

/* ---- checks --------------------------------------------------------- */
static int failures = 0;

static void chk_shorts(const char *name, const uint32_t *want, int wantn) {
    int ok = (nshort == wantn);
    for (int i = 0; ok && i < wantn; i++) if (shorts[i] != want[i]) ok = 0;
    if (ok) return;
    printf("FAIL %s\n  want %d:", name, wantn);
    for (int i = 0; i < wantn; i++) printf(" %06X", want[i]);
    printf("\n  got  %d:", nshort);
    for (int i = 0; i < nshort; i++) printf(" %06X", shorts[i]);
    printf("\n");
    failures++;
}

static void chk_sysex(const char *name, int want_count,
                      const uint8_t *want, int wantlen) {
    int ok = (nsysex == want_count);
    if (ok && want_count > 0) ok = (sysex_len == wantlen && memcmp(sysex_buf, want, wantlen) == 0);
    if (ok) return;
    printf("FAIL %s\n  want %d sysex, %d bytes\n  got  %d sysex, %d bytes\n",
           name, want_count, wantlen, nsysex, sysex_len);
    failures++;
}

int main(void) {
    /* 1. Note on: 90 3C 64 -> one short 0x64 3C 90. */
    reset_all();
    { uint8_t in[] = {0x90, 0x3C, 0x64};
      feed(in, sizeof in);
      uint32_t w[] = {0x00643C90u};
      chk_shorts("note-on", w, 1); }

    /* 2. Running status: 90 3C 64 3E 64 -> two note-ons under one status. */
    reset_all();
    { uint8_t in[] = {0x90, 0x3C, 0x64, 0x3E, 0x64};
      feed(in, sizeof in);
      uint32_t w[] = {0x00643C90u, 0x00643E90u};
      chk_shorts("running-status", w, 2); }

    /* 3. Program change: 1-data message, data1 stays zero. */
    reset_all();
    { uint8_t in[] = {0xC0, 0x50};
      feed(in, sizeof in);
      uint32_t w[] = {0x000050C0u};
      chk_shorts("program-change", w, 1); }

    /* 4. Pitch bend: 2-data. */
    reset_all();
    { uint8_t in[] = {0xE0, 0x00, 0x60};
      feed(in, sizeof in);
      uint32_t w[] = {0x006000E0u};
      chk_shorts("pitch-bend", w, 1); }

    /* 5. System Real-Time interleaved MID-message: 90 3C F8 64.
     *    F8 emits immediately; the note-on still completes after. */
    reset_all();
    { uint8_t in[] = {0x90, 0x3C, 0xF8, 0x64};
      feed(in, sizeof in);
      uint32_t w[] = {0x0000F8u, 0x00643C90u};
      chk_shorts("realtime-mid-message", w, 2); }

    /* 6. SysEx (GM reset): whole F0..F7 buffer, no short messages. */
    reset_all();
    { uint8_t in[] = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};
      feed(in, sizeof in);
      uint8_t sx[] = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};
      uint32_t none[] = {0};
      chk_shorts("sysex/no-shorts", none, 0);
      chk_sysex("sysex/buffer", 1, sx, sizeof sx); }

    /* 7. SysEx with a real-time byte interleaved: F0 7E F8 7F 09 01 F7.
     *    F8 emits as a short; the SysEx buffer excludes it. */
    reset_all();
    { uint8_t in[] = {0xF0, 0x7E, 0xF8, 0x7F, 0x09, 0x01, 0xF7};
      feed(in, sizeof in);
      uint32_t w[] = {0x0000F8u};
      uint8_t sx[] = {0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7};
      chk_shorts("sysex+realtime/short", w, 1);
      chk_sysex("sysex+realtime/buffer", 1, sx, sizeof sx); }

    /* 8. Tune Request (0-data common) then a stray data byte (ignored,
     *    no running status). */
    reset_all();
    { uint8_t in[] = {0xF6, 0x3C};
      feed(in, sizeof in);
      uint32_t w[] = {0x0000F6u};
      chk_shorts("tune-request", w, 1); }

    /* 9. reset() aborts an in-progress SysEx and clears status. */
    reset_all();
    { uint8_t in1[] = {0xF0, 0x41, 0x10};   /* start a SysEx */
      feed(in1, sizeof in1);
      midi_parser_reset(&P);                /* abort */
      uint8_t in2[] = {0x90, 0x3C, 0x64};   /* fresh note-on */
      feed(in2, sizeof in2);
      uint32_t w[] = {0x00643C90u};
      chk_shorts("reset-aborts-sysex/short", w, 1);
      chk_sysex("reset-aborts-sysex/none", 0, NULL, 0); }

    printf(failures ? "\n%d FAILURE(S)\n" : "\nALL PASS\n", failures);
    return failures ? 1 : 0;
}
