/*
 * d7a-player - sibling process for the Cromemco D+7A I/O card.
 *
 * cpmemu's cromemco_d7a_card sends ANALOG_OUT / DIGITAL_OUT / etc.
 * messages over TCP to this process; we render them as audio
 * (analog channels mixed and played live), digital-port LEDs, and
 * an analog-input slider widget. See D7A_CARD.md for the full
 * design and wire protocol.
 *
 * Phase C7.7 status: + analog input sliders. Widget now has three
 * sections in a 480x380 window:
 *   OUT LEDs    - cpmemu drives, player displays
 *   IN buttons  - user clicks, player sends DIGITAL_IN
 *   ADC sliders - user drags, player sends ANALOG_IN per channel
 *
 * Skip the window entirely with show_widget = off in the cnf if
 * you only want headless audio playback.
 *
 * Startup beep behind --beep CLI flag.
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"   /* ../common: POSIX stand-ins on Linux */

#include <SDL3/SDL.h>
#include "winpos.h"   /* ../common: reopen where last left */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define DEFAULT_PORT  13753
#define PROTO_VERSION 1

#define FRAME_RESET        0x01
#define FRAME_DIGITAL_OUT  0x02
#define FRAME_DIGITAL_IN   0x03
#define FRAME_ANALOG_OUT   0x04
#define FRAME_ANALOG_IN    0x05
#define FRAME_HELLO        0x06

/* ======================================================================
 * Config (loaded from d7a-player.cnf next to the exe). Defaults match
 * D7A_CARD.md Section 12. Parsed fields used in C7.5a:
 *   - cfg_sample_rate    : SDL audio device sample rate
 *   - cfg_audio_buffer_ms: device buffer depth (informational; SDL picks the
 *                          actual buffer based on the spec, but we use this
 *                          when sizing audio writes in C7.5b)
 * Parsed-but-deferred to C7.5b:
 *   - cfg_audio_left[]   : DAC channel mix-set for left output
 *   - cfg_audio_right[]  : DAC channel mix-set for right output
 *   - cfg_audio_lowpass_hz: optional one-pole IIR LPF cutoff (-1 = off)
 *   - cfg_dac_mode_default / cfg_dac_mode[7]: bipolar vs unipolar (future)
 * ====================================================================== */
static int cfg_sample_rate     = 8000;
static int cfg_audio_buffer_ms = 50;
static int cfg_audio_left[7]   = { 1, 3, 0, 0, 0, 0, 0 };  /* PLAYZ80/SAY default */
static int cfg_audio_left_n    = 2;
static int cfg_audio_right[7]  = { 1, 3, 0, 0, 0, 0, 0 };
static int cfg_audio_right_n   = 2;
static int cfg_audio_lowpass_hz = -1;     /* -1 = off */
static int cfg_show_widget      = 1;      /* 0 = headless audio only */

/* DAC byte interpretation per D+7A hardware jumper position:
 *   bipolar  - signed two's complement 8-bit, -2.5V to +2.5V,
 *              silence = 0x00 (this is what PLAYZ80/SAY assume)
 *   unipolar - unsigned offset 8-bit,         0V   to +5V,
 *              silence = 0x80 (for AC audio in unipolar with DC-
 *              blocking cap), 0x00 = rail bottom
 * 1 = bipolar, 0 = unipolar. Default bipolar since the period
 * audio software targets it. */
static int cfg_dac_bipolar      = 1;

/* How the channel list in audio_left/right gets combined into one
 * S16 sample.
 *   avg   - average the channels, treating each as an 8-bit voice
 *           (per the dac_mode interpretation above). Models a
 *           passive summing network with unity weights - what
 *           PLAYZ80 and SAY use (two independent voices, each
 *           bipolar two's-complement, hardware mixes them into a
 *           single speaker).
 *   hi_lo - two channels: first = LOW byte, second = HIGH byte of
 *           a signed 16-bit value. Provided for any program that
 *           uses the trick of two 8-bit DACs weighted 256:1 to get
 *           16-bit resolution.
 * Default avg because that's the period-correct model for the
 * dominant audio programs (PLAYZ80/SAY). */
#define AUDIO_FORMAT_AVG   0
#define AUDIO_FORMAT_HI_LO 1
static int cfg_audio_format = AUDIO_FORMAT_AVG;

/* ======================================================================
 * Serial analog-input bridge (live ADC board -> ANALOG_IN).
 *
 * Reads the adc10-f103-firmware binary stream (23-byte "A5 5A" frames,
 * 10x uint16 LE codes 0..4095 + checksum; see
 * D:\VisualStudio\adc10-f103-firmware\PROTOCOL.md and the reference
 * decoder cpmemu/test/adcmon-d7a.ps1) from a host COM port and drives
 * the seven D+7A analog inputs with it - the live-input counterpart of
 * the manual ADC sliders.
 *
 * Enabled with --serial COMx[:BAUD]. When active, the serial stream
 * fully owns the sliders (drag disabled, thumbs follow live input).
 *
 *   serial_map  : which ADC channel (0..9) feeds each D+7A input A1..A7.
 *                 Default 1:1 (A1<-CH0, A2<-CH1, ... A7<-CH6).
 *   serial_mode : bipolar (two's complement, ~1.65V = 0x00 center, the
 *                 JS-1 joystick model) or unipolar (one-sided 0..+2.54V).
 * ====================================================================== */
static int    ser_mode          = 0;       /* 1 once --serial given */
#ifdef _WIN32
static HANDLE ser_handle        = INVALID_HANDLE_VALUE;
#endif
static char   ser_name[64]      = "";      /* "COM8" - for messages */
static char   ser_path[80]      = "";      /* "\\.\COM8" - for CreateFile */
static DWORD  ser_baud          = 115200;
static int    cfg_serial_bipolar = 1;      /* 1 = two's complement (JS-1) */
static int    cfg_serial_map[7]  = {0,1,2,3,4,5,6};  /* A1..A7 <- ADC ch */

/* ======================================================================
 * Globals
 *
 * g_last_dac[] and g_last_digital are written by the main thread
 * (from ANALOG_OUT / DIGITAL_OUT messages in apply_frame) and read
 * by the SDL audio thread (in audio_callback). On x86/x64 byte
 * reads/writes are atomic so no torn reads are possible; an audio
 * sample may see an old value for one tick before the new write
 * propagates, which is audibly imperceptible (~125us at 8 kHz).
 * No locks needed.
 * ====================================================================== */
static SOCKET g_listener = INVALID_SOCKET;
static volatile LONG g_shutdown = 0;
static SDL_AudioStream *g_audio_stream = NULL;

/* Audio thread + stop flag. The thread paces itself at cfg_sample_rate
 * using SDL_DelayPrecise so each sample reads g_last_dac[] at the
 * correct wall-clock time (rather than the callback model which
 * burst-produces a whole buffer's worth of samples in microseconds
 * all reading approximately the same g_last_dac snapshot - that
 * yielded aliasing/noise instead of audio). */
static volatile int      g_audio_thread_stop = 0;

static volatile uint8_t g_last_dac[7] = {0x80,0x80,0x80,0x80,0x80,0x80,0x80};
static volatile uint8_t g_last_digital = 0;

/* User-driven digital-IN byte. Edited by mouse clicks on the
 * widget buttons; sent to cpmemu via DIGITAL_IN frame whenever
 * a bit toggles. */
static uint8_t g_digital_in_buttons = 0;

/* User-driven ADC values (also written by the serial bridge when
 * --serial is active). Sent to cpmemu via ANALOG_IN(channel, byte)
 * frames on every change. These bytes are TWO'S COMPLEMENT - what the
 * CPU reads on IN: 0x00 = 0V (centered), 0x7F = +2.54V, 0x80 = -2.56V,
 * 20mV/step (see the d7aio skill). Initial 0x00 = centered. */
static uint8_t g_adc_sliders[7] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00};

/* Which slider (0..6) the user is currently dragging, or -1 if not
 * dragging. Set in MOUSE_BUTTON_DOWN, updated in MOUSE_MOTION,
 * cleared in MOUSE_BUTTON_UP. */
static int g_drag_slider = -1;

/* The active client socket, set by the main loop on accept(),
 * cleared on disconnect. UI code uses this to send DIGITAL_IN
 * frames when a button is clicked. NULL/INVALID when no client
 * is connected - clicks are still allowed and update the buttons
 * locally, but no frame is sent. */
static SOCKET g_active_client = INVALID_SOCKET;

/* SDL window + renderer for the digital widget. NULL when
 * show_widget = off. */
static SDL_Window   *g_window   = NULL;
static SDL_Renderer *g_renderer = NULL;

/* IIR LPF state - audio thread only. lpf_alpha computed at init
 * from cfg_audio_lowpass_hz; 1.0 = passthrough (filter disabled). */
static float lpf_state_left  = 0.0f;
static float lpf_state_right = 0.0f;
static float lpf_alpha       = 1.0f;

static int g_beep_on_start = 0;  /* --beep CLI flag */
static int g_tone_mode     = 0;  /* --tone: audio thread emits synthetic sine */

/* Per-message verbose logging. OFF by default - at 8 kHz the
 * windows console printf throughput is too slow to keep up with
 * PLAYZ80's stream, and the lag back-pressures the TCP recv path
 * enough that cpmemu's send() times out and audio frames get
 * dropped. Net result without this gate: audible noise instead
 * of music. Enable with --verbose for protocol debugging. */
static int g_verbose = 0;
static int g_analog_msg_count = 0;     /* periodic summary instead */

/* Audio-thread actual-rate counter. Incremented every sample,
 * sampled and zeroed every ~2s by the main loop's summary path. */
static volatile int g_audio_samples = 0;

#ifdef _WIN32
static BOOL WINAPI console_ctrl_handler(DWORD ctrl) {
    if (ctrl == CTRL_C_EVENT || ctrl == CTRL_BREAK_EVENT ||
        ctrl == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_shutdown, 1);
        if (g_listener != INVALID_SOCKET) closesocket(g_listener);
        return TRUE;
    }
    return FALSE;
}
#else
/* Linux: Ctrl-C, SIGTERM (cpmemu closing it) and SIGHUP end the loop. */
static void stop_signal(int sig) { (void)sig; g_shutdown = 1; }
#endif

/* ======================================================================
 * Config parser - simple line-based key = value. Comments start with
 * '#' or ';'. Lists (audio_left = 1, 3) are comma-separated decimal
 * channel numbers 1-7.
 * ====================================================================== */

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' ||
                       end[-1] == '\r' || end[-1] == '\n')) end--;
    *end = 0;
    return s;
}

static int parse_channel_list(const char *val, int *out, int max_n) {
    int n = 0;
    const char *p = val;
    while (*p && n < max_n) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (!*p) break;
        char *end;
        long v = strtol(p, &end, 10);
        if (end == p || v < 1 || v > 7) {
            fprintf(stderr, "config: bad channel '%s' (want 1-7)\n", p);
            return -1;
        }
        out[n++] = (int)v;
        p = end;
    }
    return n;
}

static int load_config(const char *path) {
    FILE *fp = fopen(path, "r");
    if (!fp) {
        printf("config: %s not found, using defaults\n", path);
        fflush(stdout);
        return 0;
    }
    char line[256];
    int lineno = 0;
    while (fgets(line, sizeof line, fp)) {
        lineno++;
        char *p = trim(line);
        if (*p == 0 || *p == '#' || *p == ';') continue;
        char *eq = strchr(p, '=');
        if (!eq) {
            fprintf(stderr, "config: line %d: missing '='\n", lineno);
            continue;
        }
        *eq = 0;
        char *key = trim(p);
        char *val = trim(eq + 1);

        if (strcmp(key, "sample_rate") == 0) {
            int v = atoi(val);
            if (v < 1000 || v > 192000) {
                fprintf(stderr, "config: bad sample_rate '%s' (want 1000-192000)\n", val);
                continue;
            }
            cfg_sample_rate = v;
        } else if (strcmp(key, "audio_buffer_ms") == 0) {
            int v = atoi(val);
            if (v < 1 || v > 5000) {
                fprintf(stderr, "config: bad audio_buffer_ms '%s' (want 1-5000)\n", val);
                continue;
            }
            cfg_audio_buffer_ms = v;
        } else if (strcmp(key, "audio_left") == 0) {
            int tmp[7];
            int n = parse_channel_list(val, tmp, 7);
            if (n >= 0) {
                memcpy(cfg_audio_left, tmp, sizeof tmp);
                cfg_audio_left_n = n;
            }
        } else if (strcmp(key, "audio_right") == 0) {
            int tmp[7];
            int n = parse_channel_list(val, tmp, 7);
            if (n >= 0) {
                memcpy(cfg_audio_right, tmp, sizeof tmp);
                cfg_audio_right_n = n;
            }
        } else if (strcmp(key, "audio_lowpass_hz") == 0) {
            if (strcmp(val, "off") == 0 || strcmp(val, "0") == 0) {
                cfg_audio_lowpass_hz = -1;
            } else {
                int v = atoi(val);
                if (v < 1 || v > 96000) {
                    fprintf(stderr, "config: bad audio_lowpass_hz '%s' (want 'off' or 1-96000)\n", val);
                    continue;
                }
                cfg_audio_lowpass_hz = v;
            }
        } else if (strcmp(key, "show_widget") == 0) {
            if      (strcmp(val, "on")  == 0 || strcmp(val, "1") == 0) cfg_show_widget = 1;
            else if (strcmp(val, "off") == 0 || strcmp(val, "0") == 0) cfg_show_widget = 0;
            else fprintf(stderr, "config: bad show_widget '%s' (want on/off)\n", val);
        } else if (strcmp(key, "dac_mode") == 0) {
            if      (strcmp(val, "bipolar")  == 0) cfg_dac_bipolar = 1;
            else if (strcmp(val, "unipolar") == 0) cfg_dac_bipolar = 0;
            else fprintf(stderr, "config: bad dac_mode '%s' (want bipolar/unipolar)\n", val);
        } else if (strcmp(key, "audio_format") == 0) {
            if      (strcmp(val, "avg")   == 0) cfg_audio_format = AUDIO_FORMAT_AVG;
            else if (strcmp(val, "hi_lo") == 0) cfg_audio_format = AUDIO_FORMAT_HI_LO;
            else fprintf(stderr, "config: bad audio_format '%s' (want avg/hi_lo)\n", val);
        } else if (strcmp(key, "serial_mode") == 0) {
            if      (strcmp(val, "bipolar")  == 0) cfg_serial_bipolar = 1;
            else if (strcmp(val, "unipolar") == 0) cfg_serial_bipolar = 0;
            else fprintf(stderr, "config: bad serial_mode '%s' (want bipolar/unipolar)\n", val);
        } else if (strcmp(key, "serial_map") == 0) {
            /* 7 comma-separated ADC channel numbers (0..9) feeding A1..A7. */
            int tmp[7], n = 0, ok = 1;
            const char *pp = val;
            while (*pp && n < 7) {
                while (*pp == ' ' || *pp == '\t' || *pp == ',') pp++;
                if (!*pp) break;
                char *end;
                long v = strtol(pp, &end, 10);
                if (end == pp || v < 0 || v > 9) {
                    fprintf(stderr, "config: bad serial_map entry '%s' (want 0-9)\n", pp);
                    ok = 0; break;
                }
                tmp[n++] = (int)v;
                pp = end;
            }
            if (ok && n == 7) memcpy(cfg_serial_map, tmp, sizeof tmp);
            else if (ok)      fprintf(stderr, "config: serial_map needs 7 entries (A1..A7)\n");
        } else {
            fprintf(stderr, "config: line %d: unknown key '%s'\n", lineno, key);
        }
    }
    fclose(fp);
    printf("config: loaded %s\n", path);
    return 1;
}

static void print_config_summary(void) {
    printf("  sample_rate     = %d Hz\n", cfg_sample_rate);
    printf("  audio_buffer_ms = %d ms\n", cfg_audio_buffer_ms);

    printf("  audio_left      =");
    for (int i = 0; i < cfg_audio_left_n; i++) printf(" %d", cfg_audio_left[i]);
    if (cfg_audio_left_n == 0) printf(" (off)");
    printf("\n");

    printf("  audio_right     =");
    for (int i = 0; i < cfg_audio_right_n; i++) printf(" %d", cfg_audio_right[i]);
    if (cfg_audio_right_n == 0) printf(" (off)");
    printf("\n");

    printf("  audio_lowpass_hz= %s\n",
           cfg_audio_lowpass_hz < 0 ? "off" : "(value)");
    if (cfg_audio_lowpass_hz >= 0) {
        printf("                    %d Hz\n", cfg_audio_lowpass_hz);
    }
    printf("  show_widget     = %s\n", cfg_show_widget ? "on" : "off");
    printf("  dac_mode        = %s\n", cfg_dac_bipolar ? "bipolar" : "unipolar");
    printf("  audio_format    = %s\n",
           cfg_audio_format == AUDIO_FORMAT_HI_LO ? "hi_lo (16-bit from 2 DACs)" : "avg");
    printf("  serial_mode     = %s\n", cfg_serial_bipolar ? "bipolar" : "unipolar");
    printf("  serial_map      = A1..A7 <-");
    for (int i = 0; i < 7; i++) printf(" CH%d", cfg_serial_map[i]);
    printf("\n");
    fflush(stdout);
}

/* ======================================================================
 * Audio (SDL3) - C7.5a: open a stereo S16 audio device at the configured
 * sample rate, play a ~300ms 440 Hz beep on startup as a proof-of-life,
 * then silence. C7.5b replaces the silence with the actual mix output.
 * ====================================================================== */

/* Compute one mixed S16 sample for one stereo side. channels[] is a
 * mix-set of DAC channel numbers (1..7); n is its size. Returns a
 * centered S16 value: 0 = silence, ±32256 ≈ full scale.
 *
 * Byte->signed mapping depends on the D+7A's voltage-mode jumper:
 *
 *   bipolar (default, what PLAYZ80/SAY assume):
 *     The byte is two's complement signed. 0x00 = 0V silence,
 *     0x7F = +2.5V, 0x80 = -2.5V, 0xFF = -1/256 step. Cast int8_t
 *     to get the centered value. NO -128 offset.
 *
 *   unipolar:
 *     The byte is unsigned offset binary. 0x00 = 0V (rail bottom),
 *     0x80 = +2.5V, 0xFF = +5V. For AC audio the program centers
 *     around 0x80; we subtract 128 to recenter at 0.
 *
 * The earlier "always subtract 128" math worked for unipolar but
 * created a giant discontinuity at 0x80<->0x7F for bipolar
 * sources, producing audible noise instead of the smooth wave the
 * program intended.
 */
static int16_t mix_one(const int *channels, int n) {
    if (n == 0) return 0;

    if (cfg_audio_format == AUDIO_FORMAT_HI_LO) {
        /* Two channels: first = LOW byte, second = HIGH byte of a
         * signed 16-bit audio sample. Hardware wiring uses ~256:1
         * resistor weights to combine two 8-bit DACs into one
         * 16-bit DAC. PLAYZ80 / SAY produce this format.
         *
         * If only one channel is given, fall through as if it were
         * the high byte (low = 0). If more than two, ignore extras.
         */
        int lo = (n >= 2) ? g_last_dac[channels[0] - 1] : 0;
        int hi = (n >= 1) ? g_last_dac[channels[n >= 2 ? 1 : 0] - 1] : 0;
        /* (hi << 8) | lo, interpreted as signed 16-bit. */
        return (int16_t)((uint16_t)((unsigned)hi << 8) | (unsigned)lo);
    }

    /* AUDIO_FORMAT_AVG: average the channels treated as 8-bit
     * voices, dispatched per bipolar/unipolar interpretation. */
    int sum = 0;
    if (cfg_dac_bipolar) {
        for (int i = 0; i < n; i++) {
            sum += (int)(int8_t)g_last_dac[channels[i] - 1];  /* signed */
        }
    } else {
        for (int i = 0; i < n; i++) {
            sum += (int)g_last_dac[channels[i] - 1] - 128;    /* offset */
        }
    }
    int avg = sum / n;  /* range -128..+127 either way */
    return (int16_t)(avg * 256);
}

/* Audio is now event-driven: every ANALOG_OUT message that touches
 * a channel in cfg_audio_left/right causes one mixed S16 sample
 * to be pushed to the SDL stream (see apply_frame). No timer
 * thread - the SAMPLE RATE is whatever cpmemu's CPU produces at,
 * which is the source program's actual audio rate (one sample per
 * port write). For PLAYZ80 that's 22 kHz of writes -> 22 kHz of
 * mixed samples.
 *
 * Why this beats the previous timer-driven thread: the audio
 * thread sampling at e.g. 11 kHz against cpmemu's 22 kHz writes
 * raced - half the time the audio sample caught state mid-pair
 * (new A1, old A3) and the phase drift created audible artifacts.
 * Event-driven means each sample reflects the EXACT g_last_dac at
 * the moment of the write, perfectly synchronized to the source.
 *
 * cfg_sample_rate now means "what rate SDL is told to consume",
 * which should match the source's per-write rate. For PLAYZ80,
 * 22000.
 *
 * --tone mode is preserved: a small timer thread generates a 440
 * Hz sine, independent of incoming ANALOG_OUT. Diagnostic only. */

static volatile int g_tone_thread_stop = 0;
static SDL_Thread  *g_tone_thread = NULL;

static int SDLCALL tone_thread_main(void *userdata) {
    (void)userdata;
    Uint64 sample_period_ns = 1000000000ULL / (Uint64)cfg_sample_rate;
    Uint64 next_ns = SDL_GetTicksNS();
    double phase = 0.0;
    double step  = 2.0 * 3.14159265358979 * 440.0 / (double)cfg_sample_rate;
    while (!g_tone_thread_stop) {
        int16_t s = (int16_t)(sin(phase) * 8000.0);
        phase += step;
        if (phase > 2.0 * 3.14159265358979) phase -= 2.0 * 3.14159265358979;
        int16_t frame[2] = { s, s };
        SDL_PutAudioStreamData(g_audio_stream, frame, sizeof frame);
        g_audio_samples++;
        next_ns += sample_period_ns;
        Uint64 now_ns = SDL_GetTicksNS();
        if (next_ns > now_ns) SDL_DelayPrecise(next_ns - now_ns);
        else if (now_ns - next_ns > 10000000ULL) next_ns = now_ns;
    }
    return 0;
}

/* Helper used from apply_frame on every ANALOG_OUT that touches an
 * audio-mix channel. Mixes current g_last_dac state, optionally
 * applies the LPF, pushes one S16 stereo frame to SDL. Called from
 * the recv (main) thread; the SDL stream is thread-safe so this is
 * safe regardless of whether tone-thread is also pushing. */
static int audio_channel_in_mix(int channel_1based) {
    for (int i = 0; i < cfg_audio_left_n; i++)
        if (cfg_audio_left[i]  == channel_1based) return 1;
    for (int i = 0; i < cfg_audio_right_n; i++)
        if (cfg_audio_right[i] == channel_1based) return 1;
    return 0;
}

static void push_audio_sample_from_recv(void) {
    if (!g_audio_stream || g_tone_mode) return;
    int16_t l = mix_one(cfg_audio_left,  cfg_audio_left_n);
    int16_t r = mix_one(cfg_audio_right, cfg_audio_right_n);
    if (lpf_alpha < 1.0f) {
        lpf_state_left  = lpf_state_left  * (1.0f - lpf_alpha) + (float)l * lpf_alpha;
        lpf_state_right = lpf_state_right * (1.0f - lpf_alpha) + (float)r * lpf_alpha;
        l = (int16_t)lpf_state_left;
        r = (int16_t)lpf_state_right;
    }
    int16_t frame[2] = { l, r };
    SDL_PutAudioStreamData(g_audio_stream, frame, sizeof frame);
    g_audio_samples++;
}

static int audio_init(void) {
    /* Stop SDL from installing its own SIGINT/SIGTERM and console-
     * control handlers. We have our own console_ctrl_handler that
     * sets g_shutdown and wakes accept(); SDL's catch-all would
     * silently swallow Ctrl-C and prevent our handler from running. */
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");

    if (!SDL_Init(SDL_INIT_AUDIO)) {
        fprintf(stderr, "SDL_Init(AUDIO) failed: %s\n", SDL_GetError());
        return -1;
    }
    SDL_AudioSpec spec = {
        .format   = SDL_AUDIO_S16,
        .channels = 2,
        .freq     = cfg_sample_rate,
    };
    /* callback = NULL: we push samples ourselves from audio_thread_main.
     * The callback model burst-produced ~80 samples per fire from a
     * single g_last_dac snapshot, which aliased everything in our
     * 22 kHz ANALOG_OUT stream down to ~100 Hz. Thread + SDL_DelayPrecise
     * gives true per-sample timing. */
    g_audio_stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!g_audio_stream) {
        fprintf(stderr, "SDL_OpenAudioDeviceStream failed: %s\n", SDL_GetError());
        SDL_Quit();
        return -1;
    }

    /* Compute IIR LPF coefficient from the configured cutoff:
     *   alpha = 2π·fc / (fs + 2π·fc)
     * 1.0 = passthrough (filter disabled). See D7A_CARD.md §8.3. */
    if (cfg_audio_lowpass_hz < 0) {
        lpf_alpha = 1.0f;
    } else {
        double twopi_fc = 2.0 * 3.14159265358979 * cfg_audio_lowpass_hz;
        lpf_alpha = (float)(twopi_fc / ((double)cfg_sample_rate + twopi_fc));
    }
    lpf_state_left  = 0.0f;
    lpf_state_right = 0.0f;

    SDL_ResumeAudioStreamDevice(g_audio_stream);

    /* If --tone, spin up a synthesizer thread that ignores
     * incoming ANALOG_OUT and just generates 440 Hz. Otherwise no
     * audio thread is needed - apply_frame pushes per-message. */
    if (g_tone_mode) {
        g_tone_thread_stop = 0;
        g_tone_thread = SDL_CreateThread(tone_thread_main, "d7a-tone", NULL);
        if (!g_tone_thread) {
            fprintf(stderr, "SDL_CreateThread failed: %s\n", SDL_GetError());
            SDL_DestroyAudioStream(g_audio_stream);
            g_audio_stream = NULL;
            SDL_Quit();
            return -1;
        }
    }

    printf("audio: opened S16 stereo @ %d Hz (event-driven push)", cfg_sample_rate);
    if (lpf_alpha < 1.0f) {
        printf(", IIR LPF @ %d Hz (alpha=%.3f)", cfg_audio_lowpass_hz, lpf_alpha);
    }
    printf("\n");
    fflush(stdout);
    return 0;
}

static void audio_play_startup_beep(void) {
    /* ~300 ms of 440 Hz sine, moderate volume. Confirms the audio
     * device is alive; C7.5b replaces this with the actual mix. */
    int samples = cfg_sample_rate * 3 / 10;
    int16_t *buf = (int16_t *)malloc((size_t)samples * 2 * sizeof(int16_t));
    if (!buf) return;
    for (int i = 0; i < samples; i++) {
        double t = (double)i / cfg_sample_rate;
        double v = sin(2.0 * 3.14159265358979 * 440.0 * t);
        int16_t s = (int16_t)(v * 8000);  /* ~25% of full scale */
        buf[i * 2 + 0] = s;
        buf[i * 2 + 1] = s;
    }
    SDL_PutAudioStreamData(g_audio_stream, buf,
                           samples * 2 * (int)sizeof(int16_t));
    free(buf);
    printf("audio: played 300 ms startup beep (440 Hz)\n");
    fflush(stdout);
}

static void audio_shutdown(void) {
    if (g_tone_thread) {
        g_tone_thread_stop = 1;
        SDL_WaitThread(g_tone_thread, NULL);
        g_tone_thread = NULL;
    }
    if (g_audio_stream) {
        SDL_DestroyAudioStream(g_audio_stream);
        g_audio_stream = NULL;
    }
    SDL_Quit();
}

/* ======================================================================
 * UI - digital widget (8 LEDs + 8 buttons).
 *
 * Layout (480x200 window):
 *   y=10   header "OUT (cpmemu -> LEDs)"
 *   y=30   8 LED rects, 50px wide each, 40 tall, 5px gap, x-start 40
 *          each shows g_last_digital bit N (red filled if set, dark grey
 *          if clear). Bit 7 leftmost (MSB), bit 0 rightmost.
 *   y=85   bit-number labels under LEDs
 *   y=105  header "IN (click to toggle)"
 *   y=125  8 button rects, same layout, click toggles bit in
 *          g_digital_in_buttons and sends DIGITAL_IN frame.
 *   y=180  bit-number labels under buttons
 *
 * Forward decls - the click/drag handlers need
 * send_digital_in_frame and send_analog_in_frame, which are
 * defined further down with the other wire-protocol code. */
static void send_digital_in_frame(uint8_t byte);
static void send_analog_in_frame(uint8_t channel, uint8_t byte);

#define CELL_W            50
#define CELL_H            40
#define CELL_GAP          5
#define CELL_X0           40
#define LED_ROW_Y         30
#define BTN_ROW_Y         125
#define WINDOW_W          480
#define WINDOW_H          400

/* Slider section (C7.7). 7 rows, one per ADC channel A1..A7.
 * SLIDER_HEADER_Y must clear the button-row digit labels which sit at
 * y = BTN_ROW_Y + CELL_H + 8 = 173..181 (debug font is 8px tall). */
#define SLIDER_HEADER_Y   195
#define SLIDER_Y0         215            /* first track top */
#define SLIDER_ROW_H      22             /* track-top to next-track-top */
#define SLIDER_TRACK_X    50
#define SLIDER_TRACK_W    300
#define SLIDER_TRACK_H    14
#define SLIDER_THUMB_W    3
#define SLIDER_LABEL_X    15
#define SLIDER_VALUE_X    360

static SDL_FRect cell_rect(int bit_idx_lsb, int row_y) {
    /* bit_idx_lsb: 0 = LSB (rightmost), 7 = MSB (leftmost) */
    int col = 7 - bit_idx_lsb;
    SDL_FRect r = {
        (float)(CELL_X0 + col * (CELL_W + CELL_GAP)),
        (float)row_y,
        (float)CELL_W,
        (float)CELL_H,
    };
    return r;
}

static SDL_FRect slider_track_rect(int channel_idx_zero) {
    /* channel_idx_zero: 0..6 for A1..A7 */
    SDL_FRect r = {
        (float)SLIDER_TRACK_X,
        (float)(SLIDER_Y0 + channel_idx_zero * SLIDER_ROW_H),
        (float)SLIDER_TRACK_W,
        (float)SLIDER_TRACK_H,
    };
    return r;
}

/* Hit-test the slider tracks. Returns the channel index (0..6) the
 * user is pointing at, or -1 if the click is outside any track.
 * Used both on MOUSE_BUTTON_DOWN (to start dragging) and to allow
 * click-to-jump anywhere on the track. */
static int ui_hit_test_slider(float lx, float ly) {
    if (lx < SLIDER_TRACK_X || lx >= SLIDER_TRACK_X + SLIDER_TRACK_W) return -1;
    if (ly < SLIDER_Y0) return -1;
    int row = (int)((ly - SLIDER_Y0) / SLIDER_ROW_H);
    if (row < 0 || row >= 7) return -1;
    /* Reject clicks that landed in the gap below the track within
     * the row (so the value-label area isn't a click target). */
    float track_y = (float)(SLIDER_Y0 + row * SLIDER_ROW_H);
    if (ly >= track_y + SLIDER_TRACK_H) return -1;
    return row;
}

/* Map an x coordinate (already inside the track horizontally) to a
 * two's-complement D+7A byte. Track left = -128 (0x80, -2.56V), middle
 * = 0 (0x00, 0V centered), right = +127 (0x7F, +2.54V). Clamps. */
static uint8_t slider_value_from_x(float lx) {
    float frac = (lx - (float)SLIDER_TRACK_X) / (float)SLIDER_TRACK_W;
    if (frac < 0.0f) frac = 0.0f;
    if (frac > 1.0f) frac = 1.0f;
    int s = (int)(frac * 255.0f + 0.5f) - 128;   /* -128..+127 */
    if (s < -128) s = -128;
    if (s >  127) s =  127;
    return (uint8_t)(s & 0xFF);
}

/* Two's-complement byte -> track fill fraction 0..1 (for rendering the
 * thumb/fill). Inverse of slider_value_from_x. */
static float slider_frac_from_value(uint8_t v) {
    return (float)((int)(int8_t)v + 128) / 255.0f;
}

/* Window place memory (../common/winpos.h), keyed by the TCP port. */
static winpos_t g_wp;
static int      g_wp_port;

static int ui_init(void) {
    if (!cfg_show_widget) return 0;

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_InitSubSystem(VIDEO) failed: %s\n", SDL_GetError());
        return -1;
    }
    g_window = SDL_CreateWindow("D+7A Digital I/O", WINDOW_W, WINDOW_H,
                                SDL_WINDOW_RESIZABLE);
    if (!g_window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return -1;
    }
    g_renderer = SDL_CreateRenderer(g_window, NULL);
    if (!g_renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(g_window);
        g_window = NULL;
        return -1;
    }
    /* Logical presentation - keeps the layout fixed even if the user
     * resizes the window. */
    SDL_SetRenderLogicalPresentation(g_renderer, WINDOW_W, WINDOW_H,
                                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    /* Disable VSYNC. The default (1 = sync to monitor refresh) makes
     * SDL_RenderPresent block ~16ms on a 60 Hz monitor, which stalls
     * the recv loop and back-pressures cpmemu's send at PLAYZ80's
     * ~55 KB/s rate. We don't need smooth animation - the widget
     * just shows latched bytes. Throttle render via our own 60 fps
     * cap in the main loop instead. */
    SDL_SetRenderVSync(g_renderer, 0);

    /* Reopen at the size and place the window last had. */
    {
        char wpkey[8];
        snprintf(wpkey, sizeof wpkey, "%d", g_wp_port);
        winpos_open(&g_wp, "d7a-player", wpkey, 0);
        winpos_apply(&g_wp, g_window);
    }
    printf("ui: window %dx%d opened\n", WINDOW_W, WINDOW_H);
    fflush(stdout);
    return 0;
}

static void ui_shutdown(void) {
    if (g_renderer) { SDL_DestroyRenderer(g_renderer); g_renderer = NULL; }
    if (g_window)   { winpos_close(&g_wp); SDL_DestroyWindow(g_window); g_window = NULL; }
}

static void ui_render(void) {
    if (!g_renderer) return;

    /* Background. */
    SDL_SetRenderDrawColor(g_renderer, 24, 24, 28, 255);
    SDL_RenderClear(g_renderer);

    /* Section headers. */
    SDL_SetRenderDrawColor(g_renderer, 200, 200, 200, 255);
    SDL_RenderDebugText(g_renderer, CELL_X0, 10, "OUT (cpmemu -> LEDs)");
    SDL_RenderDebugText(g_renderer, CELL_X0, 105, "IN (click to toggle)");

    /* LEDs row - g_last_digital. */
    uint8_t out_byte = g_last_digital;
    for (int b = 0; b < 8; b++) {
        SDL_FRect r = cell_rect(b, LED_ROW_Y);
        int on = (out_byte >> b) & 1;
        /* Filled body. */
        if (on) SDL_SetRenderDrawColor(g_renderer, 220,  60,  60, 255); /* red */
        else    SDL_SetRenderDrawColor(g_renderer,  60,  60,  64, 255); /* dark */
        SDL_RenderFillRect(g_renderer, &r);
        /* Outline. */
        SDL_SetRenderDrawColor(g_renderer, 140, 140, 140, 255);
        SDL_RenderRect(g_renderer, &r);
        /* Bit label below. */
        char lbl[2] = { (char)('0' + b), 0 };
        SDL_SetRenderDrawColor(g_renderer, 200, 200, 200, 255);
        SDL_RenderDebugText(g_renderer,
                            r.x + r.w / 2.0f - 4.0f,
                            r.y + r.h + 8.0f,
                            lbl);
    }

    /* Buttons row - g_digital_in_buttons. */
    uint8_t in_byte = g_digital_in_buttons;
    for (int b = 0; b < 8; b++) {
        SDL_FRect r = cell_rect(b, BTN_ROW_Y);
        int on = (in_byte >> b) & 1;
        if (on) SDL_SetRenderDrawColor(g_renderer,  60, 220,  60, 255); /* green */
        else    SDL_SetRenderDrawColor(g_renderer,  30,  60,  30, 255); /* dim green */
        SDL_RenderFillRect(g_renderer, &r);
        SDL_SetRenderDrawColor(g_renderer, 140, 200, 140, 255);
        SDL_RenderRect(g_renderer, &r);
        char lbl[2] = { (char)('0' + b), 0 };
        SDL_SetRenderDrawColor(g_renderer, 200, 200, 200, 255);
        SDL_RenderDebugText(g_renderer,
                            r.x + r.w / 2.0f - 4.0f,
                            r.y + r.h + 8.0f,
                            lbl);
    }

    /* ADC slider section. */
    SDL_SetRenderDrawColor(g_renderer, 200, 200, 200, 255);
    SDL_RenderDebugText(g_renderer, CELL_X0, SLIDER_HEADER_Y,
                        ser_mode ? "ADC (live serial)" : "ADC (drag to set)");

    for (int ch = 0; ch < 7; ch++) {
        SDL_FRect track = slider_track_rect(ch);
        uint8_t v = g_adc_sliders[ch];
        float frac = slider_frac_from_value(v);   /* 0..1, two's complement */

        /* Track background. */
        SDL_SetRenderDrawColor(g_renderer, 40, 40, 48, 255);
        SDL_RenderFillRect(g_renderer, &track);

        /* Filled bar from left edge to thumb. Cyan-ish so it visibly
         * differs from the OUT (red) and IN (green) sections. */
        SDL_FRect fill = track;
        fill.w = frac * (float)SLIDER_TRACK_W;
        SDL_SetRenderDrawColor(g_renderer, 60, 130, 180, 255);
        SDL_RenderFillRect(g_renderer, &fill);

        /* Center tick (0V / 0x00) so the bipolar midpoint is obvious. */
        SDL_SetRenderDrawColor(g_renderer, 90, 90, 100, 255);
        SDL_FRect ctick = { track.x + (float)SLIDER_TRACK_W / 2.0f - 0.5f,
                            track.y - 2.0f, 1.0f, (float)SLIDER_TRACK_H + 4.0f };
        SDL_RenderFillRect(g_renderer, &ctick);

        /* Thumb - a vertical bar slightly taller than the track. */
        SDL_FRect thumb = {
            track.x + frac * (float)SLIDER_TRACK_W - SLIDER_THUMB_W / 2.0f,
            track.y - 2.0f,
            (float)SLIDER_THUMB_W,
            (float)SLIDER_TRACK_H + 4.0f,
        };
        SDL_SetRenderDrawColor(g_renderer, 240, 240, 240, 255);
        SDL_RenderFillRect(g_renderer, &thumb);

        /* Outline. */
        SDL_SetRenderDrawColor(g_renderer, 130, 150, 180, 255);
        SDL_RenderRect(g_renderer, &track);

        /* Channel label "A1:" left of track. */
        char lbl[8];
        snprintf(lbl, sizeof lbl, "A%d:", ch + 1);
        SDL_SetRenderDrawColor(g_renderer, 200, 200, 200, 255);
        SDL_RenderDebugText(g_renderer, SLIDER_LABEL_X, track.y + 3.0f, lbl);

        /* Value text right of track: two's complement "00 (+0)" style. */
        char val[16];
        snprintf(val, sizeof val, "%02X (%+4d)", (unsigned)v, (int)(int8_t)v);
        SDL_RenderDebugText(g_renderer, SLIDER_VALUE_X, track.y + 3.0f, val);
    }

    /* Connection status at the bottom. */
    SDL_SetRenderDrawColor(g_renderer, 160, 160, 160, 255);
    SDL_RenderDebugText(g_renderer, CELL_X0, WINDOW_H - 14,
                        g_active_client == INVALID_SOCKET
                            ? "(cpmemu not connected)"
                            : "(cpmemu connected)");

    SDL_RenderPresent(g_renderer);
}

/* Detect a click inside one of the IN button cells. Returns the bit
 * index (0..7, LSB-first) or -1 if the click landed outside any
 * button. Uses the logical (un-letterboxed) coordinates SDL gives us
 * for mouse events after SDL_SetRenderLogicalPresentation. */
static int ui_hit_test_button(float lx, float ly) {
    if (ly < BTN_ROW_Y || ly >= BTN_ROW_Y + CELL_H) return -1;
    for (int b = 0; b < 8; b++) {
        SDL_FRect r = cell_rect(b, BTN_ROW_Y);
        if (lx >= r.x && lx < r.x + r.w) return b;
    }
    return -1;
}

/* Helper: update a slider value, send ANALOG_IN if it actually
 * changed. Logs only in verbose mode - a drag emits dozens of
 * MOUSE_MOTION events and we don't want them in the hot path. */
static void slider_set(int ch, uint8_t v) {
    if (g_adc_sliders[ch] == v) return;
    g_adc_sliders[ch] = v;
    send_analog_in_frame((uint8_t)(ch + 1), v);
    if (g_verbose) {
        printf("UI: slider A%d -> %02X (%+4d) -> ANALOG_IN\n",
               ch + 1, (unsigned)v, (int)v - 128);
        fflush(stdout);
    }
}

/* Drain SDL events. Returns 1 if the user asked to quit (window
 * close or Escape key); 0 otherwise. */
static int ui_pump(void) {
    if (!g_renderer) return 0;
    SDL_Event e;
    winpos_tick(&g_wp);
    while (SDL_PollEvent(&e)) {
        winpos_event(&g_wp, &e);
        switch (e.type) {
        case SDL_EVENT_QUIT:
            return 1;
        case SDL_EVENT_KEY_DOWN:
            if (e.key.scancode == SDL_SCANCODE_ESCAPE) return 1;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: {
            if (e.button.button != SDL_BUTTON_LEFT) break;
            float lx, ly;
            SDL_RenderCoordinatesFromWindow(g_renderer,
                                            e.button.x, e.button.y,
                                            &lx, &ly);
            /* Try buttons (DIGITAL_IN) first. */
            int bit = ui_hit_test_button(lx, ly);
            if (bit >= 0) {
                g_digital_in_buttons ^= (uint8_t)(1u << bit);
                send_digital_in_frame(g_digital_in_buttons);
                printf("UI: button bit %d %s -> DIGITAL_IN=%02X\n",
                       bit,
                       (g_digital_in_buttons >> bit) & 1 ? "ON " : "OFF",
                       (unsigned)g_digital_in_buttons);
                fflush(stdout);
                break;
            }
            /* Then sliders (ANALOG_IN). Click-to-jump + start drag.
             * Suppressed when --serial owns the sliders. */
            if (!ser_mode) {
                int slider = ui_hit_test_slider(lx, ly);
                if (slider >= 0) {
                    g_drag_slider = slider;
                    slider_set(slider, slider_value_from_x(lx));
                }
            }
            break;
        }
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button == SDL_BUTTON_LEFT) g_drag_slider = -1;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            if (!ser_mode && g_drag_slider >= 0 && (e.motion.state & SDL_BUTTON_LMASK)) {
                float lx, ly;
                SDL_RenderCoordinatesFromWindow(g_renderer,
                                                e.motion.x, e.motion.y,
                                                &lx, &ly);
                /* Stay on the locked slider even if the cursor
                 * wanders vertically off the track - feels more
                 * natural than abruptly releasing. */
                slider_set(g_drag_slider, slider_value_from_x(lx));
            }
            break;
        default: break;
        }
    }
    return 0;
}

/* ======================================================================
 * Per-client state. Just the receive scratch now - the actual DAC /
 * digital state lives in file-scope globals so it survives client
 * disconnect/reconnect and is visible to the SDL audio thread.
 * ====================================================================== */
/* rx_buf sized for ~75ms of PLAYZ80 traffic at full tilt
 * (~11000 msgs/s × 5 bytes = 55 KB/s, so 4 KB buffers ~75ms of
 * latency in the worst case). Original 256 bytes was way
 * undersized - filled in 5 ms at PLAYZ80's rate, which combined
 * with VSYNC-blocked render at 16ms caused recv to fall behind
 * and cpmemu's send to time out. */
typedef struct {
    SOCKET   sock;
    uint8_t  rx_buf[4096];
    size_t   rx_len;
} client_state_t;

/* When the client disconnects, snap the DAC outputs back to silence
 * (0x80 bipolar mid) so a sustained tone doesn't keep playing after
 * cpmemu goes away. Real hardware would also stop driving voltage
 * once the bus master stopped writing. */
static void reset_audio_state(void) {
    for (int i = 0; i < 7; i++) g_last_dac[i] = 0x80;
    g_last_digital = 0;
}

/* Send DIGITAL_IN(byte) frame to the connected client. Silently
 * does nothing if no client is connected; the UI still tracks
 * button state locally so the player can be exercised without
 * cpmemu running. Frame format matches the cpmemu side -
 * [u16 BE length][type][payload]. */
static void send_digital_in_frame(uint8_t byte) {
    if (g_active_client == INVALID_SOCKET) return;
    uint8_t frame[4] = { 0x00, 0x02, FRAME_DIGITAL_IN, byte };
    /* Best-effort send. If it fails the main loop will notice on
     * the next recv and close the socket. */
    send(g_active_client, (const char *)frame, sizeof frame, 0);
}

/* Send ANALOG_IN(channel, byte) frame. channel is 1..7. Same
 * best-effort / no-op-when-offline semantics as DIGITAL_IN. */
static void send_analog_in_frame(uint8_t channel, uint8_t byte) {
    if (g_active_client == INVALID_SOCKET) return;
    uint8_t frame[5] = { 0x00, 0x03, FRAME_ANALOG_IN, channel, byte };
    send(g_active_client, (const char *)frame, sizeof frame, 0);
}

/* ======================================================================
 * Serial analog-input bridge. Polled from the main loop (non-blocking),
 * so all socket writes stay on one thread - no locks. The COM port runs
 * at ~140 Hz; the loop ticks at ~250 Hz, so one ReadFile per tick keeps
 * up with room to spare.
 * ====================================================================== */

/* Map a 12-bit ADC code (0..4095, midpoint 2048 = ~1.65V = 0V) to the
 * D+7A analog-input byte the CPU reads on IN. TWO'S COMPLEMENT:
 *   bipolar  : (code-2048)>>4 -> 0x00 centered, 0x7F=+2.54V, 0x80=-2.56V
 *              (the JS-1 joystick model; matches cpmemu/test/adcmon-d7a).
 *   unipolar : code>>5        -> 0x00..0x7F  (0..+2.54V, one-sided).
 * 20mV/step either way (see the d7aio skill). */
static uint8_t adc_code_to_d7a(int code, int bipolar) {
    if (code < 0)    code = 0;
    if (code > 4095) code = 4095;
    if (bipolar) {
        int s = (code - 2048) >> 4;     /* arithmetic shift: -128..+127 */
        if (s < -128) s = -128;
        if (s >  127) s =  127;
        return (uint8_t)(s & 0xFF);
    } else {
        int s = code >> 5;              /* 0..127 */
        if (s > 127) s = 127;
        return (uint8_t)s;
    }
}

static uint8_t  ser_buf[8192];
static size_t   ser_len = 0;
static uint16_t g_serial_code[10] = {0};
static int      g_serial_have   = 0;   /* 1 after first valid frame */
static int      g_serial_frames = 0;   /* good frames, for 2s summary */
static int      g_serial_bad    = 0;   /* checksum failures, for summary */

#ifdef _WIN32
static void ser_close(void) {
    if (ser_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(ser_handle);
        ser_handle = INVALID_HANDLE_VALUE;
    }
}

/* Open the COM port 8N1 at ser_baud with non-blocking reads. Returns 0
 * on success, -1 on failure (caller decides whether to exit/retry). */
static int ser_open(void) {
    ser_handle = CreateFileA(ser_path, GENERIC_READ | GENERIC_WRITE,
                             0, NULL, OPEN_EXISTING, 0, NULL);
    if (ser_handle == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "d7a-player: cannot open %s (GLE %lu)\n",
                ser_name, (unsigned long)GetLastError());
        return -1;
    }
    DCB dcb;
    memset(&dcb, 0, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    GetCommState(ser_handle, &dcb);
    dcb.BaudRate        = ser_baud;
    dcb.ByteSize        = 8;
    dcb.Parity          = NOPARITY;
    dcb.StopBits        = ONESTOPBIT;
    dcb.fBinary         = TRUE;
    dcb.fParity         = FALSE;
    dcb.fOutxCtsFlow    = FALSE;        /* no hardware/software handshake */
    dcb.fOutxDsrFlow    = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fDtrControl     = DTR_CONTROL_ENABLE;
    dcb.fRtsControl     = RTS_CONTROL_ENABLE;
    dcb.fInX            = FALSE;
    dcb.fOutX           = FALSE;
    if (!SetCommState(ser_handle, &dcb)) {
        fprintf(stderr, "d7a-player: SetCommState(%s) failed %lu\n",
                ser_name, (unsigned long)GetLastError());
        ser_close();
        return -1;
    }
    COMMTIMEOUTS to;
    memset(&to, 0, sizeof to);
    to.ReadIntervalTimeout        = MAXDWORD;   /* return at once with    */
    to.ReadTotalTimeoutMultiplier = 0;          /* whatever is buffered   */
    to.ReadTotalTimeoutConstant   = 0;
    SetCommTimeouts(ser_handle, &to);
    PurgeComm(ser_handle, PURGE_RXCLEAR | PURGE_TXCLEAR);
    printf("d7a-player: opened %s @ %lu baud 8N1 (live ADC -> ANALOG_IN, %s)\n",
           ser_name, (unsigned long)ser_baud,
           cfg_serial_bipolar ? "bipolar" : "unipolar");
    fflush(stdout);
    return 0;
}
#else
/* Linux: host serial ports come in LINUX_PORT.md phase 3; --serial is
 * refused at the command line until then. */
static void ser_close(void) { }
static int  ser_open(void)  { return -1; }
#endif

/* Read buffered bytes, extract A5 5A frames, and push each mapped
 * channel through slider_set() (which dedups, sends ANALOG_IN, and
 * moves the on-screen thumb). Non-blocking; closes the port on error. */
static void ser_poll(void) {
#ifndef _WIN32
    return;
#else
    if (ser_handle == INVALID_HANDLE_VALUE) return;
#endif

    if (ser_len < sizeof ser_buf) {
#ifdef _WIN32
        DWORD n = 0;
        if (!ReadFile(ser_handle, ser_buf + ser_len,
                      (DWORD)(sizeof ser_buf - ser_len), &n, NULL)) {
            fprintf(stderr, "d7a-player: serial read error %lu, closing %s\n",
                    (unsigned long)GetLastError(), ser_name);
            ser_close();
            return;
        }
        ser_len += n;
#endif
    } else {
        /* Buffer full without a valid frame: drop the oldest half to
         * recover sync rather than wedge. */
        size_t half = sizeof ser_buf / 2;
        memmove(ser_buf, ser_buf + half, sizeof ser_buf - half);
        ser_len = sizeof ser_buf - half;
    }

    /* Extract complete 23-byte frames; keep only the latest codes. */
    size_t i = 0;
    int updated = 0;
    while (ser_len - i >= 23) {
        if (ser_buf[i] != 0xA5 || ser_buf[i + 1] != 0x5A) { i++; continue; }
        unsigned sum = 0;
        for (int k = 2; k <= 21; k++) sum += ser_buf[i + k];
        if ((sum & 0xFF) != ser_buf[i + 22]) { g_serial_bad++; i++; continue; }
        for (int ch = 0; ch < 10; ch++) {
            g_serial_code[ch] = (uint16_t)(ser_buf[i + 2 + 2 * ch] |
                                           (ser_buf[i + 2 + 2 * ch + 1] << 8));
        }
        g_serial_have = 1;
        g_serial_frames++;
        updated = 1;
        i += 23;
    }
    if (i > 0) { memmove(ser_buf, ser_buf + i, ser_len - i); ser_len -= i; }

    if (updated) {
        for (int ch = 0; ch < 7; ch++) {
            int adc = cfg_serial_map[ch];
            if (adc < 0 || adc > 9) continue;
            slider_set(ch, adc_code_to_d7a((int)g_serial_code[adc],
                                           cfg_serial_bipolar));
        }
    }
}

static void apply_frame(client_state_t *c, uint8_t type,
                        const uint8_t *payload, size_t plen) {
    (void)c;
    switch (type) {
    case FRAME_RESET:
        if (plen != 0) goto bad_len;
        printf("RESET\n");
        reset_audio_state();
        break;
    case FRAME_DIGITAL_OUT:
        if (plen != 1) goto bad_len;
        g_last_digital = payload[0];
        printf("DIGITAL_OUT  %02X\n", (unsigned)payload[0]);
        break;
    case FRAME_ANALOG_OUT: {
        if (plen != 2) goto bad_len;
        unsigned ch = payload[0];
        unsigned val = payload[1];
        if (ch < 1 || ch > 7) {
            printf("ANALOG_OUT   ch=%u val=%02X  ** invalid channel\n",
                   ch, val);
            break;
        }
        g_last_dac[ch - 1] = (uint8_t)val;
        /* Event-driven audio: if this channel feeds an audio mix,
         * compute & push one sample to SDL right now. Synchronizes
         * the audio sample rate to cpmemu's actual write rate -
         * no timer race possible. */
        if (audio_channel_in_mix((int)ch)) {
            push_audio_sample_from_recv();
        }
        /* Hot path. Console printf is too slow to log every message
         * at PLAYZ80's ~22 kHz rate - the lag back-pressures recv
         * and cpmemu starts dropping frames. Count instead, print
         * a one-line summary periodically (see main loop). */
        g_analog_msg_count++;
        if (g_verbose) {
            int centered = (int)val - 128;
            printf("ANALOG_OUT   ch=%u val=%02X (%+4d)\n", ch, val, centered);
        }
        break;
    }
    case FRAME_HELLO: {
        if (plen != 2) goto bad_len;
        unsigned ver = ((unsigned)payload[0] << 8) | payload[1];
        printf("HELLO        version=%u\n", ver);
        if (ver != PROTO_VERSION) {
            printf("             ** warning: player understands v%u, peer sent v%u\n",
                   (unsigned)PROTO_VERSION, ver);
        }
        break;
    }
    default:
        printf("UNKNOWN      type=%02X plen=%zu\n", (unsigned)type, plen);
        break;
    }
    fflush(stdout);
    return;
bad_len:
    printf("BAD_LEN      type=%02X plen=%zu (expected fixed payload)\n",
           (unsigned)type, plen);
    fflush(stdout);
}

static void drain_frames(client_state_t *c) {
    size_t off = 0;
    while (c->rx_len - off >= 2) {
        uint16_t length = (uint16_t)((c->rx_buf[off] << 8) | c->rx_buf[off + 1]);
        if (length == 0 || length > 64) {
            printf("** malformed length=%u, closing connection\n",
                   (unsigned)length);
            fflush(stdout);
            closesocket(c->sock);
            c->sock = INVALID_SOCKET;
            return;
        }
        if (c->rx_len - off < (size_t)(2 + length)) break;
        uint8_t type = c->rx_buf[off + 2];
        const uint8_t *payload = &c->rx_buf[off + 3];
        size_t plen = length - 1;
        apply_frame(c, type, payload, plen);
        off += 2 + length;
    }
    if (off > 0) {
        memmove(c->rx_buf, c->rx_buf + off, c->rx_len - off);
        c->rx_len -= off;
    }
}

/* Pump non-blocking recv on the active client. Loops until either
 * the kernel buffer is empty (WSAEWOULDBLOCK) or our rx buffer is
 * full - drains everything available this tick rather than just
 * one recv-worth. Returns:
 *    0 if connection still alive
 *   -1 if the connection should be closed (clean close, reset, or
 *      malformed frame). May close c->sock indirectly via
 *      drain_frames. */
static int client_pump(client_state_t *c) {
    if (c->sock == INVALID_SOCKET) return -1;
    for (;;) {
        if (c->rx_len >= sizeof c->rx_buf) {
            /* Drain what we can first, then retry. */
            drain_frames(c);
            if (c->sock == INVALID_SOCKET) return -1;
            if (c->rx_len >= sizeof c->rx_buf) {
                /* drain_frames couldn't make any progress - means
                 * the buffer contains a single oversized "frame"
                 * (>4KB length prefix), which is impossible for our
                 * protocol. Treat as protocol error. */
                printf("** rx buffer full with no progress, closing\n");
                return -1;
            }
        }
        int n = recv(c->sock, (char *)(c->rx_buf + c->rx_len),
                     (int)(sizeof c->rx_buf - c->rx_len), 0);
        if (n == 0) {
            printf("[client closed connection]\n");
            return -1;
        }
        if (n == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEWOULDBLOCK) break;          /* kernel buffer drained */
            if (e == WSAEINTR || e == WSAECONNRESET) {
                printf("[client reset]\n");
                return -1;
            }
            fprintf(stderr, "recv: WSA error %d\n", e);
            return -1;
        }
        c->rx_len += (size_t)n;
    }
    drain_frames(c);
    if (c->sock == INVALID_SOCKET) return -1;
    return 0;
}

static void set_socket_nonblocking(SOCKET s) {
    u_long mode = 1;
    ioctlsocket(s, FIONBIO, &mode);
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT;

    /* Tiny ad-hoc CLI parser. Flags accepted in any position. */
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--beep") == 0) {
            g_beep_on_start = 1;
        } else if (strcmp(a, "--verbose") == 0 || strcmp(a, "-v") == 0) {
            g_verbose = 1;
        } else if (strcmp(a, "--tone") == 0) {
            g_tone_mode = 1;
        } else if (strcmp(a, "--serial") == 0 && i + 1 < argc) {
#ifndef _WIN32
            fprintf(stderr, "d7a-player: --serial is not on Linux yet\n");
            return 1;
#endif
            /* "COMx" or "COMx:BAUD". The serial stream drives the
             * analog inputs and takes over the sliders. */
            char tmp[80];
            strncpy(tmp, argv[++i], sizeof tmp - 1);
            tmp[sizeof tmp - 1] = 0;
            char *colon = strchr(tmp, ':');
            if (colon) {
                *colon = 0;
                int b = atoi(colon + 1);
                if (b > 0) ser_baud = (DWORD)b;
            }
            strncpy(ser_name, tmp, sizeof ser_name - 1);
            ser_name[sizeof ser_name - 1] = 0;
            snprintf(ser_path, sizeof ser_path, "\\\\.\\%s", ser_name);
            ser_mode = 1;
        } else if (a[0] != '-') {
            int p = atoi(a);
            if (p <= 0 || p > 65535) {
                fprintf(stderr, "usage: %s [--beep] [--verbose] [--tone] "
                        "[--serial COMx[:BAUD]] [port]   (default %d)\n",
                        argv[0], DEFAULT_PORT);
                return 1;
            }
            port = p;
        } else {
            fprintf(stderr, "unknown option '%s'\n", a);
            fprintf(stderr, "usage: %s [--beep] [--verbose] [--tone] "
                    "[--serial COMx[:BAUD]] [port]   (default %d)\n",
                    argv[0], DEFAULT_PORT);
            return 1;
        }
    }

    /* Find d7a-player.cnf next to the exe (argv[0]'s dir). Falls back
     * silently to defaults if absent. */
    char cnf_path[MAX_PATH];
    {
        char self[MAX_PATH] = {0};
        GetModuleFileNameA(NULL, self, sizeof self);
        char *slash = strrchr(self, PLAT_SEP);
        if (slash) *slash = 0; else self[0] = 0;
        snprintf(cnf_path, sizeof cnf_path, "%s" PLAT_SEP_S "d7a-player.cnf", self);
    }
    load_config(cnf_path);
    print_config_summary();

    if (audio_init() != 0) return 1;
    if (g_beep_on_start) audio_play_startup_beep();
    g_wp_port = port;
    if (ui_init() != 0) return 1;

    /* Open the live-input serial bridge if --serial was given. Fail hard
     * so a typo'd port or a board still in the bootloader is obvious. */
    if (ser_mode && ser_open() != 0) {
        ui_shutdown();
        audio_shutdown();
        return 1;
    }

    /* Register Ctrl-C handler AFTER SDL_Init so our handler is invoked
     * first (Windows console-control handlers fire in reverse
     * registration order). Combined with SDL_HINT_NO_SIGNAL_HANDLERS
     * above, this guarantees Ctrl-C reaches g_shutdown reliably. */
#ifdef _WIN32
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
#else
    signal(SIGINT, stop_signal);
    signal(SIGTERM, stop_signal);
    signal(SIGHUP, stop_signal);
#endif

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "WSAStartup failed\n");
        audio_shutdown();
        return 1;
    }

    g_listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (g_listener == INVALID_SOCKET) {
        fprintf(stderr, "socket: WSA error %d\n", WSAGetLastError());
        WSACleanup();
        audio_shutdown();
        return 1;
    }

    int yes = 1;
    setsockopt(g_listener, SOL_SOCKET, SO_REUSEADDR,
               (const char *)&yes, sizeof yes);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((u_short)port);

    if (bind(g_listener, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "bind 127.0.0.1:%d failed: WSA %d\n",
                port, WSAGetLastError());
        closesocket(g_listener);
        WSACleanup();
        audio_shutdown();
        return 1;
    }

    if (listen(g_listener, 1) != 0) {
        fprintf(stderr, "listen failed: WSA %d\n", WSAGetLastError());
        closesocket(g_listener);
        WSACleanup();
        audio_shutdown();
        return 1;
    }

    /* Non-blocking listener so accept() doesn't stall the SDL event
     * pump or rendering. */
    set_socket_nonblocking(g_listener);

    printf("d7a-player: listening on 127.0.0.1:%d\n", port);
    printf("d7a-player: phase C7.9 - ready for PLAYZ80%s\n",
           g_verbose ? " (verbose logging on)" : "");
    fflush(stdout);

    Uint64 last_summary_ms = SDL_GetTicks();

    /* Event-driven main loop. Ticks at ~60 Hz, interleaving:
     *   - SDL event pump (window close, mouse clicks)
     *   - non-blocking accept (waiting for a client)
     *   - non-blocking recv on the active client
     *   - render the widget
     *   - sleep briefly so we don't peg a core
     * The audio path runs in SDL's own thread via the callback set
     * up in audio_init, so this loop doesn't need to schedule it. */
    client_state_t c = {0};
    c.sock = INVALID_SOCKET;
    Uint64 last_render_ms = 0;
    const Uint64 render_interval_ms = 16;   /* ~60 fps */

    while (!g_shutdown) {
        if (ui_pump()) {
            /* Window close / Escape - same as Ctrl-C. */
            InterlockedExchange(&g_shutdown, 1);
            break;
        }

        /* Pull live analog input from the serial board, if enabled. */
        if (ser_mode) ser_poll();

        /* Accept a new client if we don't have one. */
        if (c.sock == INVALID_SOCKET) {
            struct sockaddr_in caddr;
            socklen_t caddr_len = sizeof caddr;
            SOCKET client = accept(g_listener, (struct sockaddr *)&caddr,
                                   &caddr_len);
            if (client != INVALID_SOCKET) {
                set_socket_nonblocking(client);
                c.sock = client;
                c.rx_len = 0;
                g_active_client = client;
                char host[INET_ADDRSTRLEN] = "?";
                inet_ntop(AF_INET, &caddr.sin_addr, host, sizeof host);
                printf("[connected from %s:%d]\n", host, ntohs(caddr.sin_port));

                /* Resync the user's widget state to cpmemu so it
                 * picks up where the UI left off (slider moves /
                 * button toggles done while offline). */
                send_digital_in_frame(g_digital_in_buttons);
                for (int i = 0; i < 7; i++) {
                    send_analog_in_frame((uint8_t)(i + 1), g_adc_sliders[i]);
                }
                fflush(stdout);
            } else {
                int e = WSAGetLastError();
                if (e != WSAEWOULDBLOCK && e != WSAEINTR) {
                    fprintf(stderr, "accept: WSA error %d\n", e);
                    /* Don't exit - try again next tick. */
                }
            }
        } else {
            /* Pump active client. */
            if (client_pump(&c) < 0) {
                closesocket(c.sock);
                c.sock = INVALID_SOCKET;
                g_active_client = INVALID_SOCKET;
                reset_audio_state();
                /* The connection dropping means cpmemu closed. Exit with it,
                 * like the other companion apps - the player belongs to that
                 * emulator session. EXCEPTION: in --serial mode we're a
                 * standalone ADC monitor driven by the serial board, so keep
                 * running and wait for a new client instead. */
                if (ser_mode) {
                    printf("[disconnected - audio state reset to silence]\n");
                    fflush(stdout);
                } else {
                    printf("[cpmemu disconnected - exiting]\n");
                    fflush(stdout);
                    InterlockedExchange(&g_shutdown, 1);
                }
            }
        }

        /* Render at ~60 fps. SDL_GetTicks is millisecond resolution. */
        Uint64 now = SDL_GetTicks();
        if (now - last_render_ms >= render_interval_ms) {
            ui_render();
            last_render_ms = now;
        }

        /* Periodic summary (every ~2s): the message rate from cpmemu
         * and the audio thread's actual sample production rate.
         * The two should be related by ~2× for PLAYZ80 (one audio
         * sample per A1+A3 pair) and the audio rate should track
         * cfg_sample_rate within a few percent. */
        if (now - last_summary_ms >= 2000) {
            double secs = (double)(now - last_summary_ms) / 1000.0;
            int audio_samples = g_audio_samples;
            g_audio_samples = 0;
            /* Diagnostic only - quiet by default; enable with --verbose. */
            if (g_verbose) {
                if (g_analog_msg_count > 0 || audio_samples > 0) {
                    printf("[rx: %d msgs (%.0f Hz)  audio: %d samples (%.0f Hz, want %d)]\n",
                           g_analog_msg_count, (double)g_analog_msg_count / secs,
                           audio_samples,      (double)audio_samples / secs,
                           cfg_sample_rate);
                    fflush(stdout);
                }
                if (ser_mode && (g_serial_frames > 0 || g_serial_bad > 0)) {
                    printf("[serial: %d frames (%.0f Hz), %d bad-checksum]\n",
                           g_serial_frames, (double)g_serial_frames / secs,
                           g_serial_bad);
                    fflush(stdout);
                }
            }
            g_serial_frames = 0;
            g_serial_bad    = 0;
            g_analog_msg_count = 0;
            last_summary_ms = now;
        }

        /* Throttle so we're not pegging a CPU core. 4ms ≈ 250 Hz which
         * is plenty to feel responsive to mouse clicks and to read
         * incoming frames as they arrive. */
        SDL_Delay(4);
    }

    if (c.sock != INVALID_SOCKET) closesocket(c.sock);
    closesocket(g_listener);
    WSACleanup();
    ser_close();
    ui_shutdown();
    audio_shutdown();
    printf("d7a-player: bye\n");
    return 0;
}
