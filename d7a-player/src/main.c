/*
 * d7a-player - sibling process for the Cromemco D+7A I/O card.
 *
 * cpmemu's cromemco_d7a_card sends ANALOG_OUT / DIGITAL_OUT / etc.
 * messages over TCP to this process; we render them as audio
 * (analog channels mixed and played live), digital-port LEDs, and
 * an analog-input slider widget. See D7A_CARD.md for the full
 * design and wire protocol.
 *
 * Phase C7.5a status: SDL3 wired up + d7a-player.cnf parsing +
 * silent audio device opened (proves the audio path is alive
 * with a ~300ms 440 Hz beep on startup). Mix engine + actual
 * playback land in C7.5b.
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <SDL3/SDL.h>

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

/* ======================================================================
 * Globals
 * ====================================================================== */
static SOCKET g_listener = INVALID_SOCKET;
static volatile LONG g_shutdown = 0;
static SDL_AudioStream *g_audio_stream = NULL;

static BOOL WINAPI console_ctrl_handler(DWORD ctrl) {
    if (ctrl == CTRL_C_EVENT || ctrl == CTRL_BREAK_EVENT ||
        ctrl == CTRL_CLOSE_EVENT) {
        InterlockedExchange(&g_shutdown, 1);
        if (g_listener != INVALID_SOCKET) closesocket(g_listener);
        return TRUE;
    }
    return FALSE;
}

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
    fflush(stdout);
}

/* ======================================================================
 * Audio (SDL3) - C7.5a: open a stereo S16 audio device at the configured
 * sample rate, play a ~300ms 440 Hz beep on startup as a proof-of-life,
 * then silence. C7.5b replaces the silence with the actual mix output.
 * ====================================================================== */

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
    g_audio_stream = SDL_OpenAudioDeviceStream(
        SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (!g_audio_stream) {
        fprintf(stderr, "SDL_OpenAudioDeviceStream failed: %s\n", SDL_GetError());
        SDL_Quit();
        return -1;
    }
    SDL_ResumeAudioStreamDevice(g_audio_stream);
    printf("audio: opened S16 stereo @ %d Hz\n", cfg_sample_rate);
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
    if (g_audio_stream) {
        SDL_DestroyAudioStream(g_audio_stream);
        g_audio_stream = NULL;
    }
    SDL_Quit();
}

/* ======================================================================
 * Per-client state. C7.5a keeps the parser scratch and the last-known
 * DAC table; C7.5b will feed last_dac into the audio mixing thread.
 * ====================================================================== */
typedef struct {
    SOCKET   sock;
    uint8_t  rx_buf[256];
    size_t   rx_len;
    uint8_t  last_dac[7];
    uint8_t  last_digital;
} client_state_t;

static void apply_frame(client_state_t *c, uint8_t type,
                        const uint8_t *payload, size_t plen) {
    switch (type) {
    case FRAME_RESET:
        if (plen != 0) goto bad_len;
        printf("RESET\n");
        memset(c->last_dac, 0x80, sizeof c->last_dac);
        c->last_digital = 0;
        break;
    case FRAME_DIGITAL_OUT:
        if (plen != 1) goto bad_len;
        c->last_digital = payload[0];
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
        c->last_dac[ch - 1] = (uint8_t)val;
        int centered = (int)val - 128;
        printf("ANALOG_OUT   ch=%u val=%02X (%+4d)\n", ch, val, centered);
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

static int serve_client(SOCKET sock) {
    client_state_t c = {0};
    c.sock = sock;
    memset(c.last_dac, 0x80, sizeof c.last_dac);

    for (;;) {
        if (g_shutdown) return 0;
        if (c.rx_len >= sizeof c.rx_buf) {
            printf("** rx buffer full with no progress, closing\n");
            return -1;
        }
        int n = recv(sock, (char *)(c.rx_buf + c.rx_len),
                     (int)(sizeof c.rx_buf - c.rx_len), 0);
        if (n == 0) { printf("[client closed connection]\n"); return 0; }
        if (n == SOCKET_ERROR) {
            int e = WSAGetLastError();
            if (e == WSAEINTR || e == WSAECONNRESET) {
                printf("[client reset]\n");
                return 0;
            }
            fprintf(stderr, "recv: WSA error %d\n", e);
            return -1;
        }
        c.rx_len += (size_t)n;
        drain_frames(&c);
        if (c.sock == INVALID_SOCKET) return -1;
    }
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT;
    if (argc > 1) {
        port = atoi(argv[1]);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "usage: %s [port]   (default %d)\n",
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
        char *slash = strrchr(self, '\\');
        if (slash) *slash = 0; else self[0] = 0;
        snprintf(cnf_path, sizeof cnf_path, "%s\\d7a-player.cnf", self);
    }
    load_config(cnf_path);
    print_config_summary();

    if (audio_init() != 0) return 1;
    audio_play_startup_beep();

    /* Register Ctrl-C handler AFTER SDL_Init so our handler is invoked
     * first (Windows console-control handlers fire in reverse
     * registration order). Combined with SDL_HINT_NO_SIGNAL_HANDLERS
     * above, this guarantees Ctrl-C reaches g_shutdown reliably. */
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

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

    printf("d7a-player: listening on 127.0.0.1:%d\n", port);
    printf("d7a-player: phase C7.5a - audio device open, silence until C7.5b\n");
    fflush(stdout);

    while (!g_shutdown) {
        struct sockaddr_in caddr;
        int caddr_len = (int)sizeof caddr;
        SOCKET client = accept(g_listener, (struct sockaddr *)&caddr,
                               &caddr_len);
        if (client == INVALID_SOCKET) {
            if (g_shutdown) break;
            int e = WSAGetLastError();
            if (e == WSAEINTR) continue;
            fprintf(stderr, "accept: WSA error %d\n", e);
            break;
        }

        char host[INET_ADDRSTRLEN] = "?";
        inet_ntop(AF_INET, &caddr.sin_addr, host, sizeof host);
        printf("[connected from %s:%d]\n", host, ntohs(caddr.sin_port));
        fflush(stdout);

        serve_client(client);
        closesocket(client);
    }

    closesocket(g_listener);
    WSACleanup();
    audio_shutdown();
    printf("d7a-player: bye\n");
    return 0;
}
