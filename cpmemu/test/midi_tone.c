/* Audible manual test for the `midi:` serial backend.
 *
 * Opens the Windows default MIDI synth through the REAL backend
 * (serial_midi.c -> midi_parse.c -> winmm) and plays a short melody, so
 * you can confirm cpmemu's MIDI path actually makes sound. Turn up your
 * speakers; you should hear a C-major scale followed by a chord.
 *
 * This is a MANUAL test (needs winmm + a working audio device) — the
 * silent, self-checking parser regression test is test_serial_midi.c.
 *
 * Build + run (from cpmemu/):
 *   cl /nologo /I src test\midi_tone.c src\serial_midi.c src\midi_parse.c /Fe:build\midi_tone.exe /link winmm.lib
 *   build\midi_tone.exe
 *
 * Optional arg: a device index (see the list it prints) to target a
 * specific synth, e.g.  build\midi_tone.exe 0
 */
#include "serial_midi.h"
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static serial_backend_t *B;

static void emit(const unsigned char *b, int n) { for (int i = 0; i < n; i++) B->tx(B, b[i]); }

static void note(int key, int ms) {
    unsigned char on[]  = {0x90, (unsigned char)key, 0x64};
    unsigned char off[] = {0x80, (unsigned char)key, 0x00};
    emit(on, 3);
    Sleep(ms);
    emit(off, 3);
}

int main(int argc, char **argv) {
    char opts[16] = "";
    if (argc > 1) snprintf(opts, sizeof opts, "%s", argv[1]);  /* device index */

    B = serial_midi_new(opts);
    if (!B) { printf("could not open a MIDI device\n"); return 1; }
    printf("playing a scale + chord through %s ...\n", B->name);

    /* Program change to 80 = GM "Lead 1 (square)" — fits the chiptune
     * theme; edit to 0 for grand piano if you prefer. */
    { unsigned char pc[] = {0xC0, 80}; emit(pc, sizeof pc); }

    /* Ascending C-major scale. */
    int scale[] = {60, 62, 64, 65, 67, 69, 71, 72};
    for (int i = 0; i < 8; i++) note(scale[i], 220);

    Sleep(150);

    /* C-major chord (note-ons under one running status), held, released. */
    { unsigned char c[]    = {0x90, 60, 0x64, 64, 0x64, 67, 0x64}; emit(c, sizeof c); }
    Sleep(900);
    { unsigned char coff[] = {0x80, 60, 0x00, 64, 0x00, 67, 0x00}; emit(coff, sizeof coff); }

    Sleep(300);
    if (B->reset)    B->reset(B);      /* silence anything still ringing */
    if (B->shutdown) B->shutdown(B);
    printf("done\n");
    return 0;
}
