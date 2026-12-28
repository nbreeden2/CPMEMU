#include "control.h"
#include "cpu.h"
#include "memory.h"
#include "bp.h"
#include "tty.h"
#include "trace.h"
#include "disasm.h"
#include "s100.h"
#include "config.h"
#include "dazzler.h"
#include "imsai_vio.h"
#include "proctec_vdm.h"
#include "monitor.h"
#include "snapshot.h"
#include "machine.h"
#include "panel.h"
#include "disk_activity.h"
#include "disk_timing.h"
#include "speed_meter.h"
#include "proctec_cuts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#include "plat.h"

/* MSVC aliases for POSIX names that emit deprecation warnings otherwise. */
#define strdup _strdup

/* This file is the source of truth for the JSON-RPC 2.0 control
 * protocol cpmemu exposes on its TCP control port (default 13760).
 * The method dispatch table, event topics, and result shapes are
 * defined below. The mcp-bridge is the canonical client. */

/* ----- Constants / config ----------------------------------------------- */

/* Max size of an inbound JSON-RPC message we'll accept. memory.write with
 * a 64 KB payload as hex is 128 KB + overhead. */
#define RECV_BUF_LIMIT   (192 * 1024)

/* Max number of buffered events per topic per client. When a topic's
 * queue fills between ticks (a MON> command prints its whole output in
 * one go, one event per byte), the queue is moved into the send buffer
 * rather than dropped. Only when the send buffer itself passes
 * SEND_BUF_LIMIT - a client that has stopped reading - do we drop the
 * oldest events and emit an events.dropped notification. */
#define EVENT_QUEUE_MAX  256
#define SEND_BUF_LIMIT   (8 * 1024 * 1024)

/* ----- Connection state ------------------------------------------------- */

enum { MAX_TOPICS = 8 };

typedef struct {
    char *name;
    /* Simple ring buffer of formatted JSON notifications awaiting send.
     * Stored as already-complete JSON strings ending in '\n'. */
    char *queue[EVENT_QUEUE_MAX];
    int   q_head, q_tail, q_count, dropped;
} topic_t;

typedef struct {
    SOCKET   sock;

    /* Inbound buffer — accumulates bytes until we have a full line. */
    char    *recv_buf;
    int      recv_len;
    int      recv_cap;

    /* Outbound buffer — for partial send retries. send() is non-blocking
     * so we queue leftover bytes and retry on next tick. */
    char    *send_buf;
    int      send_len;
    int      send_cap;

    /* Event subscriptions. Small set, linear scan. */
    topic_t  topics[MAX_TOPICS];
    int      topic_count;
} client_t;

static SOCKET    g_listener   = INVALID_SOCKET;
static client_t  g_client;
static int       g_client_active = 0;

static int       g_pause_requested = 0;
static int       g_cpu_stopped     = 0;

/* Winsock may already be initialized by fif.c; calling WSAStartup again
 * just bumps the ref count. We track our own to pair with cleanup. */
static int       g_wsa_inited = 0;

/* ----- Forward decls of method handlers (dispatch table below) --------- */

typedef char *(*method_fn)(const char *params, int p_len, char *err, size_t err_sz);

static char *m_monitor_state   (const char *p, int pl, char *e, size_t es);
static char *m_monitor_break   (const char *p, int pl, char *e, size_t es);
static char *m_cpu_state       (const char *p, int pl, char *e, size_t es);
static char *m_cpu_set_register(const char *p, int pl, char *e, size_t es);
static char *m_cpu_step        (const char *p, int pl, char *e, size_t es);
static char *m_cpu_run         (const char *p, int pl, char *e, size_t es);
static char *m_cpu_pause       (const char *p, int pl, char *e, size_t es);
static char *m_cpu_reset       (const char *p, int pl, char *e, size_t es);
static char *m_panel_state     (const char *p, int pl, char *e, size_t es);
static char *m_panel_press     (const char *p, int pl, char *e, size_t es);
static char *m_memory_read     (const char *p, int pl, char *e, size_t es);
static char *m_memory_write    (const char *p, int pl, char *e, size_t es);
static char *m_memory_fill     (const char *p, int pl, char *e, size_t es);
static char *m_bp_set          (const char *p, int pl, char *e, size_t es);
static char *m_bp_clear        (const char *p, int pl, char *e, size_t es);
static char *m_bp_list         (const char *p, int pl, char *e, size_t es);
static char *m_console_input   (const char *p, int pl, char *e, size_t es);
static char *m_dazzler_state   (const char *p, int pl, char *e, size_t es);
static char *m_vio_state       (const char *p, int pl, char *e, size_t es);
static char *m_vdm_state       (const char *p, int pl, char *e, size_t es);
static char *m_events_subscribe(const char *p, int pl, char *e, size_t es);
static char *m_events_unsubscribe(const char *p, int pl, char *e, size_t es);
static char *m_emulator_version(const char *p, int pl, char *e, size_t es);
static char *m_emulator_shutdown(const char *p, int pl, char *e, size_t es);
static char *m_emulator_save   (const char *p, int pl, char *e, size_t es);
static char *m_emulator_restore(const char *p, int pl, char *e, size_t es);
static char *m_disk_disks_root (const char *p, int pl, char *e, size_t es);
static char *m_disk_timing_get (const char *p, int pl, char *e, size_t es);
static char *m_disk_timing_set (const char *p, int pl, char *e, size_t es);
static char *m_disk_activity   (const char *p, int pl, char *e, size_t es);
static char *m_tape_state      (const char *p, int pl, char *e, size_t es);
static char *m_tape_load       (const char *p, int pl, char *e, size_t es);
static char *m_tape_new        (const char *p, int pl, char *e, size_t es);
static char *m_tape_eject      (const char *p, int pl, char *e, size_t es);
static char *m_tape_rewind     (const char *p, int pl, char *e, size_t es);
static char *m_tape_pos        (const char *p, int pl, char *e, size_t es);
static char *m_tape_play       (const char *p, int pl, char *e, size_t es);
static char *m_tape_record     (const char *p, int pl, char *e, size_t es);

static const struct {
    const char *name;
    method_fn   fn;
} METHODS[] = {
    {"monitor.state",       m_monitor_state},
    {"monitor.break",       m_monitor_break},
    {"cpu.state",           m_cpu_state},
    {"cpu.set_register",    m_cpu_set_register},
    {"cpu.step",            m_cpu_step},
    {"cpu.run",             m_cpu_run},
    {"cpu.pause",           m_cpu_pause},
    {"cpu.reset",           m_cpu_reset},
    {"panel.state",         m_panel_state},
    {"panel.press",         m_panel_press},
    {"memory.read",         m_memory_read},
    {"memory.write",        m_memory_write},
    {"memory.fill",         m_memory_fill},
    {"bp.set",              m_bp_set},
    {"bp.clear",            m_bp_clear},
    {"bp.list",             m_bp_list},
    {"console.input",       m_console_input},
    {"dazzler.state",       m_dazzler_state},
    {"vio.state",           m_vio_state},
    {"vdm.state",           m_vdm_state},
    {"events.subscribe",    m_events_subscribe},
    {"events.unsubscribe",  m_events_unsubscribe},
    {"emulator.version",    m_emulator_version},
    {"emulator.shutdown",   m_emulator_shutdown},
    {"emulator.save",       m_emulator_save},
    {"emulator.restore",    m_emulator_restore},
    {"disk.disks_root",     m_disk_disks_root},
    {"disk.timing.get",     m_disk_timing_get},
    {"disk.timing.set",     m_disk_timing_set},
    {"disk.activity",       m_disk_activity},
    {"tape.state",          m_tape_state},
    {"tape.load",           m_tape_load},
    {"tape.new",            m_tape_new},
    {"tape.eject",          m_tape_eject},
    {"tape.rewind",         m_tape_rewind},
    {"tape.pos",            m_tape_pos},
    {"tape.play",           m_tape_play},
    {"tape.record",         m_tape_record},
    {NULL, NULL}
};

/* ----- Minimal JSON scanner --------------------------------------------
 *
 * Enough to extract known fields from JSON-RPC requests. Doesn't build a
 * DOM. Trust-based: valid JSON from the bridge is expected. Malformed
 * input produces "invalid params" errors or a disconnect rather than
 * UB.
 * ------------------------------------------------------------------- */

static int js_is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static int js_skip_ws(const char *s, int i, int n) {
    while (i < n && js_is_ws(s[i])) i++;
    return i;
}

/* Skip any JSON value (number, string, true/false/null, array, object).
 * Returns index just past it, or -1 on error. Handles nested objects
 * and escape sequences in strings. */
static int js_skip_value(const char *s, int i, int n) {
    i = js_skip_ws(s, i, n);
    if (i >= n) return -1;
    char c = s[i];
    if (c == '"') {
        i++;
        while (i < n && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < n) i += 2;
            else i++;
        }
        return (i < n) ? i + 1 : -1;
    }
    if (c == '{' || c == '[') {
        int depth = 1;
        i++;
        while (i < n && depth > 0) {
            if (s[i] == '"') {
                i++;
                while (i < n && s[i] != '"') {
                    if (s[i] == '\\' && i + 1 < n) i += 2;
                    else i++;
                }
                if (i < n) i++;
            } else if (s[i] == '{' || s[i] == '[') { depth++; i++; }
            else if (s[i] == '}' || s[i] == ']')  { depth--; i++; }
            else i++;
        }
        return (depth == 0) ? i : -1;
    }
    /* number, true, false, null — consume until whitespace or delimiter */
    while (i < n && !js_is_ws(s[i]) && s[i] != ',' && s[i] != '}' && s[i] != ']') i++;
    return i;
}

/* Find the value associated with "key" inside the object at obj_start
 * (must point at '{'). Returns the index of the first byte of the
 * value (whitespace already skipped), or -1 if not found. */
static int js_find_key(const char *s, int obj_start, int n, const char *key) {
    int i = obj_start;
    i = js_skip_ws(s, i, n);
    if (i >= n || s[i] != '{') return -1;
    i++;
    size_t klen = strlen(key);
    for (;;) {
        i = js_skip_ws(s, i, n);
        if (i >= n) return -1;
        if (s[i] == '}') return -1;
        if (s[i] != '"') return -1;
        i++;
        int name_start = i;
        while (i < n && s[i] != '"') {
            if (s[i] == '\\' && i + 1 < n) i += 2;
            else i++;
        }
        if (i >= n) return -1;
        int name_end = i;
        i++; /* past closing quote */
        i = js_skip_ws(s, i, n);
        if (i >= n || s[i] != ':') return -1;
        i++;
        i = js_skip_ws(s, i, n);
        int val_start = i;
        int is_match = (name_end - name_start == (int)klen) &&
                       (strncmp(&s[name_start], key, klen) == 0);
        if (is_match) return val_start;
        int past = js_skip_value(s, val_start, n);
        if (past < 0) return -1;
        i = js_skip_ws(s, past, n);
        if (i < n && s[i] == ',') { i++; continue; }
        return -1;
    }
}

/* Read a JSON integer at s[i]. Returns index past the number (or i on
 * failure — caller should check). Accepts a leading '-'. */
static int js_read_int(const char *s, int i, int n, long *out) {
    i = js_skip_ws(s, i, n);
    int start = i;
    if (i < n && s[i] == '-') i++;
    while (i < n && s[i] >= '0' && s[i] <= '9') i++;
    if (i == start || (i == start + 1 && s[start] == '-')) return start;
    char buf[32];
    int len = i - start;
    if (len >= (int)sizeof buf) return start;
    memcpy(buf, &s[start], len);
    buf[len] = 0;
    *out = strtol(buf, NULL, 10);
    return i;
}

/* Read a JSON string at s[i]. Writes unescaped bytes into out (NUL-
 * terminated, truncated to out_size-1). Returns index past the string
 * (including closing quote), or -1 on error. */
static int js_read_str(const char *s, int i, int n, char *out, int out_size) {
    i = js_skip_ws(s, i, n);
    if (i >= n || s[i] != '"') return -1;
    i++;
    int o = 0;
    while (i < n && s[i] != '"') {
        char c = s[i++];
        if (c == '\\' && i < n) {
            char e = s[i++];
            switch (e) {
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            case '\\': case '"': case '/': c = e; break;
            case 'u':
                /* Decode \uXXXX into UTF-8 (we only really care about
                 * ASCII control chars from the bridge). */
                if (i + 4 <= n) {
                    char h[5]; memcpy(h, &s[i], 4); h[4] = 0;
                    unsigned u = (unsigned)strtoul(h, NULL, 16);
                    i += 4;
                    if (u < 0x80) {
                        c = (char)u;
                    } else if (u < 0x800) {
                        if (o < out_size - 2) {
                            out[o++] = (char)(0xC0 | (u >> 6));
                            out[o++] = (char)(0x80 | (u & 0x3F));
                        }
                        continue;
                    } else {
                        if (o < out_size - 3) {
                            out[o++] = (char)(0xE0 | (u >> 12));
                            out[o++] = (char)(0x80 | ((u >> 6) & 0x3F));
                            out[o++] = (char)(0x80 | (u & 0x3F));
                        }
                        continue;
                    }
                }
                break;
            default: c = e; break;
            }
        }
        if (o < out_size - 1) out[o++] = c;
    }
    if (i >= n) return -1;
    out[o] = 0;
    return i + 1; /* past closing quote */
}

/* Helper: get integer-valued field from params object. */
static int js_get_int(const char *p, int pl, const char *key, long *out) {
    int v = js_find_key(p, 0, pl, key);
    if (v < 0) return 0;
    long tmp;
    int past = js_read_int(p, v, pl, &tmp);
    if (past == v) return 0;
    *out = tmp;
    return 1;
}

/* Helper: get string-valued field into caller-provided buffer. */
static int js_get_str(const char *p, int pl, const char *key,
                       char *out, int out_size) {
    int v = js_find_key(p, 0, pl, key);
    if (v < 0) return 0;
    return js_read_str(p, v, pl, out, out_size) > 0 ? 1 : 0;
}

/* ----- Output / send helpers ------------------------------------------- */

static void sock_set_nonblock(SOCKET s) {
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
}

/* Queue bytes for send. send_loop() drains the queue on each tick. */
static void client_enqueue(const char *data, int len) {
    if (!g_client_active) return;
    int need = g_client.send_len + len + 1;
    if (need > g_client.send_cap) {
        int newcap = g_client.send_cap ? g_client.send_cap : 4096;
        while (newcap < need) newcap *= 2;
        char *nbuf = (char *)realloc(g_client.send_buf, newcap);
        if (!nbuf) return;
        g_client.send_buf = nbuf;
        g_client.send_cap = newcap;
    }
    memcpy(g_client.send_buf + g_client.send_len, data, len);
    g_client.send_len += len;
}

static void client_enqueue_str(const char *s) {
    client_enqueue(s, (int)strlen(s));
}

/* printf-style enqueue. */
static void client_enqueue_fmt(const char *fmt, ...) {
    char local[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(local, sizeof local, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof local) {
        client_enqueue(local, n);
        return;
    }
    /* Too big for local buffer — alloc + retry. */
    char *big = (char *)malloc((size_t)n + 1);
    if (!big) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    client_enqueue(big, n);
    free(big);
}

static void send_pump(void) {
    if (!g_client_active || g_client.send_len == 0) return;
    int rc = send(g_client.sock, g_client.send_buf, g_client.send_len, 0);
    if (rc > 0) {
        int remain = g_client.send_len - rc;
        if (remain > 0)
            memmove(g_client.send_buf, g_client.send_buf + rc, remain);
        g_client.send_len = remain;
    } else if (rc < 0) {
        int err = WSAGetLastError();
        if (err != WSAEWOULDBLOCK) {
            /* Connection lost. */
            trace_printf("CONTROL: send failed err=%d", err);
            closesocket(g_client.sock);
            g_client_active = 0;
        }
    }
}

/* ----- JSON-RPC framing ------------------------------------------------ */

/* Escape a string into JSON (no surrounding quotes). Writes at most
 * out_size-1 bytes. Truncates silently if too long. */
static void json_escape(const char *src, char *out, int out_size) {
    int o = 0;
    for (int i = 0; src[i] && o < out_size - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        switch (c) {
        case '"':  if (o+2 < out_size) { out[o++]='\\'; out[o++]='"'; } break;
        case '\\': if (o+2 < out_size) { out[o++]='\\'; out[o++]='\\'; } break;
        case '\n': if (o+2 < out_size) { out[o++]='\\'; out[o++]='n'; } break;
        case '\r': if (o+2 < out_size) { out[o++]='\\'; out[o++]='r'; } break;
        case '\t': if (o+2 < out_size) { out[o++]='\\'; out[o++]='t'; } break;
        default:
            if (c < 0x20) {
                if (o+6 < out_size) {
                    o += snprintf(&out[o], out_size - o, "\\u%04x", c);
                }
            } else {
                out[o++] = c;
            }
        }
    }
    out[o] = 0;
}

/* Build a success response: {"jsonrpc":"2.0","id":<id>,"result":<result_json>}.
 * id_text is the exact JSON form of the id (number or string). result_json
 * is a pre-formatted JSON value. Emits with trailing \n. */
static void send_result(const char *id_text, const char *result_json) {
    client_enqueue_fmt("{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":%s}\n",
                       id_text, result_json);
}

static void send_error(const char *id_text, int code, const char *msg) {
    char esc[256];
    json_escape(msg, esc, sizeof esc);
    client_enqueue_fmt("{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":"
                       "{\"code\":%d,\"message\":\"%s\"}}\n",
                       id_text, code, esc);
}

/* ----- Event management ------------------------------------------------ */

static int topic_index(const char *name) {
    for (int i = 0; i < g_client.topic_count; i++) {
        if (strcmp(g_client.topics[i].name, name) == 0) return i;
    }
    return -1;
}

static int topic_subscribe(const char *name) {
    if (topic_index(name) >= 0) return 1;
    if (g_client.topic_count >= MAX_TOPICS) return 0;
    topic_t *t = &g_client.topics[g_client.topic_count++];
    memset(t, 0, sizeof *t);
    t->name = strdup(name);
    return 1;
}

static void topic_unsubscribe(const char *name) {
    int idx = topic_index(name);
    if (idx < 0) return;
    topic_t *t = &g_client.topics[idx];
    free(t->name);
    for (int i = 0; i < t->q_count; i++) free(t->queue[(t->q_head + i) % EVENT_QUEUE_MAX]);
    /* Shift remaining topics down. */
    for (int i = idx; i < g_client.topic_count - 1; i++) {
        g_client.topics[i] = g_client.topics[i + 1];
    }
    g_client.topic_count--;
}

/* Move one topic's queued events (and any drop notice) to the send buffer. */
static void topic_drain(topic_t *t) {
    while (t->q_count > 0) {
        char *msg = t->queue[t->q_head];
        client_enqueue_str(msg);
        free(msg);
        t->q_head = (t->q_head + 1) % EVENT_QUEUE_MAX;
        t->q_count--;
    }
    if (t->dropped > 0) {
        client_enqueue_fmt(
          "{\"jsonrpc\":\"2.0\",\"method\":\"events.dropped\","
          "\"params\":{\"topic\":\"%s\",\"count\":%d}}\n",
          t->name, t->dropped);
        t->dropped = 0;
    }
}

/* Called when a new event occurs. If the client is subscribed, queue it.
 * If the queue is full, spill it to the send buffer; if that is past
 * SEND_BUF_LIMIT too, drop-and-count. The send pump flushes later. */
static void event_push(const char *topic, const char *notification_json) {
    if (!g_client_active) return;
    int idx = topic_index(topic);
    if (idx < 0) return;
    topic_t *t = &g_client.topics[idx];
    if (t->q_count >= EVENT_QUEUE_MAX && g_client.send_len < SEND_BUF_LIMIT)
        topic_drain(t);
    if (t->q_count >= EVENT_QUEUE_MAX) {
        /* Drop oldest. */
        free(t->queue[t->q_head]);
        t->q_head = (t->q_head + 1) % EVENT_QUEUE_MAX;
        t->q_count--;
        t->dropped++;
    }
    t->queue[t->q_tail] = strdup(notification_json);
    t->q_tail = (t->q_tail + 1) % EVENT_QUEUE_MAX;
    t->q_count++;
}

static void event_drain(void) {
    if (!g_client_active) return;
    for (int i = 0; i < g_client.topic_count; i++)
        topic_drain(&g_client.topics[i]);
}

void control_event_cpu_stopped(const char *reason) {
    if (!g_client_active) return;
    if (topic_index("cpu.stopped") < 0) return;
    char msg[256];
    snprintf(msg, sizeof msg,
      "{\"jsonrpc\":\"2.0\",\"method\":\"cpu.stopped\",\"params\":"
      "{\"reason\":\"%s\",\"pc\":%u,\"cycles\":%llu}}\n",
      reason ? reason : "unknown", (unsigned)cpu.pc,
      (unsigned long long)cpu.cycles);
    event_push("cpu.stopped", msg);
}

void control_event_console_output(uint8_t byte) {
    if (!g_client_active) return;
    if (topic_index("console.output") < 0) return;
    char msg[96];
    snprintf(msg, sizeof msg,
      "{\"jsonrpc\":\"2.0\",\"method\":\"console.output\",\"params\":"
      "{\"byte\":%u}}\n", (unsigned)byte);
    event_push("console.output", msg);
}

void control_event_monitor_output(uint8_t byte) {
    if (!g_client_active) return;
    if (topic_index("monitor.output") < 0) return;
    char msg[96];
    snprintf(msg, sizeof msg,
      "{\"jsonrpc\":\"2.0\",\"method\":\"monitor.output\",\"params\":"
      "{\"byte\":%u}}\n", (unsigned)byte);
    event_push("monitor.output", msg);
}

void control_event_monitor_entered(const char *reason) {
    if (!g_client_active) return;
    if (topic_index("monitor.entered") < 0) return;
    char msg[160];
    snprintf(msg, sizeof msg,
      "{\"jsonrpc\":\"2.0\",\"method\":\"monitor.entered\",\"params\":"
      "{\"reason\":\"%s\",\"pc\":%u}}\n",
      reason ? reason : "unknown", (unsigned)cpu.pc);
    event_push("monitor.entered", msg);
}

void control_event_monitor_exited(void) {
    if (!g_client_active) return;
    if (topic_index("monitor.exited") < 0) return;
    char msg[128];
    snprintf(msg, sizeof msg,
      "{\"jsonrpc\":\"2.0\",\"method\":\"monitor.exited\",\"params\":"
      "{\"pc\":%u}}\n", (unsigned)cpu.pc);
    event_push("monitor.exited", msg);
}

/* ----- Pause request from client --------------------------------------- */

int  control_pause_requested(void)     { return g_pause_requested; }
void control_clear_pause_request(void) { g_pause_requested = 0; }
int  control_cpu_stopped(void)         { return g_cpu_stopped; }
void control_request_pause(void)       { g_pause_requested = 1; }
void control_set_stopped(int stopped)  { g_cpu_stopped = stopped ? 1 : 0; }

/* ----- Method implementations ------------------------------------------ */

/* Each returns a heap-allocated JSON result (caller frees), or NULL on
 * error (writes message to err buffer). */

/* monitor.state — report whether the CPU is currently parked at the MON>
 * prompt. Used by the bridge so a remote client can tell at a glance
 * whether to send Ctrl-\ first, or just start typing commands. */
static char *m_monitor_state(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    char *out = (char *)malloc(128);
    if (!out) return NULL;
    snprintf(out, 128,
      "{\"in_monitor\":%s,\"halted\":%s,\"pc\":%u}",
      monitor_is_active() ? "true" : "false",
      cpu.halted ? "true" : "false",
      (unsigned)cpu.pc);
    return out;
}

/* monitor.break — programmatic Ctrl-\. Sets the same flag the keyboard
 * intercept would. The main loop notices at the next batch boundary,
 * pauses the CPU, and calls monitor_enter() — which emits the
 * monitor.entered event the bridge waits on. Returns immediately. */
static char *m_monitor_break(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    tty_request_monitor();
    return strdup("{}");
}

/* Decode flag bits into the standard SZ5H3PNC letter string. */
static void flags_letters(uint8_t f, char out[9]) {
    static const char names[8] = "SZ5H3PNC";
    for (int i = 0; i < 8; i++) {
        uint8_t bit = (uint8_t)(0x80u >> i);
        out[i] = (f & bit) ? names[i] : '-';
    }
    out[8] = 0;
}

static char *m_cpu_state(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    char flags[9]; flags_letters(cpu.f, flags);
    /* mhz: measured speed over the last few seconds of running (null
     * until measured); mhz_set: the CLOCK setting, 0 = unlimited. */
    char mhz[32] = "null";
    double m, secs;
    if (speed_meter_get(&m, &secs)) snprintf(mhz, sizeof mhz, "%.3f", m);
    char *out = (char *)malloc(600);
    if (!out) return NULL;
    snprintf(out, 600,
      "{\"pc\":%u,\"sp\":%u,\"a\":%u,\"f\":%u,\"flags\":\"%s\","
      "\"bc\":%u,\"de\":%u,\"hl\":%u,\"ix\":%u,\"iy\":%u,"
      "\"af_\":%u,\"bc_\":%u,\"de_\":%u,\"hl_\":%u,"
      "\"i\":%u,\"r\":%u,\"im\":%u,\"iff1\":%u,\"iff2\":%u,"
      "\"halted\":%s,\"cycles\":%llu,\"mhz\":%s,\"mhz_set\":%d}",
      (unsigned)cpu.pc, (unsigned)cpu.sp,
      (unsigned)cpu.a, (unsigned)cpu.f, flags,
      (unsigned)((cpu.b<<8)|cpu.c), (unsigned)((cpu.d<<8)|cpu.e),
      (unsigned)((cpu.h<<8)|cpu.l),
      (unsigned)cpu.ix, (unsigned)cpu.iy,
      (unsigned)((cpu.a_<<8)|cpu.f_), (unsigned)((cpu.b_<<8)|cpu.c_),
      (unsigned)((cpu.d_<<8)|cpu.e_), (unsigned)((cpu.h_<<8)|cpu.l_),
      (unsigned)cpu.i, (unsigned)cpu.r,
      (unsigned)cpu.im, (unsigned)cpu.iff1, (unsigned)cpu.iff2,
      cpu.halted ? "true" : "false",
      (unsigned long long)cpu.cycles, mhz, g_config.cpu_speed_mhz);
    return out;
}

/* Case-insensitive register name compare. */
static int reg_name_eq(const char *a, const char *b) {
    while (*a && *b) {
        int ca = toupper((unsigned char)*a);
        int cb = toupper((unsigned char)*b);
        if (ca != cb) return 0;
        a++; b++;
    }
    return *a == 0 && *b == 0;
}

static char *m_cpu_set_register(const char *p, int pl, char *e, size_t es) {
    char name[8];
    long value;
    if (!js_get_str(p, pl, "name", name, sizeof name)) {
        snprintf(e, es, "name required"); return NULL;
    }
    if (!js_get_int(p, pl, "value", &value)) {
        snprintf(e, es, "value required"); return NULL;
    }
    if (value < 0 || value > 0xFFFF) {
        snprintf(e, es, "value out of range"); return NULL;
    }
    uint16_t v = (uint16_t)value;

    #define SET_B8(n,f)  if (reg_name_eq(name, n)) { if (v > 0xFF) { snprintf(e,es,"byte overflow"); return NULL; } cpu.f = (uint8_t)v; goto ok; }
    #define SET_W(n,f)   if (reg_name_eq(name, n)) { cpu.f = v; goto ok; }
    #define SET_P(n,hi,lo) if (reg_name_eq(name, n)) { cpu.hi = (uint8_t)(v>>8); cpu.lo = (uint8_t)v; goto ok; }

    SET_B8("A",a)  SET_B8("F",f)  SET_B8("B",b)  SET_B8("C",c)
    SET_B8("D",d)  SET_B8("E",e)  SET_B8("H",h)  SET_B8("L",l)
    SET_B8("I",i)  SET_B8("R",r)
    SET_P("AF",a,f) SET_P("BC",b,c) SET_P("DE",d,e) SET_P("HL",h,l)
    SET_W("IX",ix) SET_W("IY",iy) SET_W("SP",sp) SET_W("PC",pc)
    SET_B8("A'",a_)  SET_B8("F'",f_)  SET_B8("B'",b_)  SET_B8("C'",c_)
    SET_B8("D'",d_)  SET_B8("E'",e_)  SET_B8("H'",h_)  SET_B8("L'",l_)
    SET_P("AF'",a_,f_) SET_P("BC'",b_,c_) SET_P("DE'",d_,e_) SET_P("HL'",h_,l_)
    if (reg_name_eq(name, "IM"))   { if (v > 2) { snprintf(e,es,"IM 0..2"); return NULL; } cpu.im = (uint8_t)v; goto ok; }
    if (reg_name_eq(name, "IFF1")) { if (v > 1) { snprintf(e,es,"IFF 0/1"); return NULL; } cpu.iff1 = (uint8_t)v; goto ok; }
    if (reg_name_eq(name, "IFF2")) { if (v > 1) { snprintf(e,es,"IFF 0/1"); return NULL; } cpu.iff2 = (uint8_t)v; goto ok; }

    #undef SET_B8
    #undef SET_W
    #undef SET_P

    snprintf(e, es, "unknown register '%s'", name);
    return NULL;
ok:
    return strdup("{}");
}

static char *m_cpu_step(const char *p, int pl, char *e, size_t es) {
    long n = 1;
    panel_wake();               /* like MON> ST: power a dark panel back on */
    js_get_int(p, pl, "n", &n);
    if (n <= 0 || n > 0xFFFF) {
        snprintf(e, es, "n out of range"); return NULL;
    }
    int executed = 0;
    uint16_t last_pc = cpu.pc;
    for (long i = 0; i < n; i++) {
        if (cpu.halted) break;
        last_pc = cpu.pc;
        cpu_step();
        executed++;
        if (cpu.halted) break;
    }
    char mnem[48];
    disasm_one(last_pc, mnem, sizeof mnem);
    char mnem_esc[64];
    json_escape(mnem, mnem_esc, sizeof mnem_esc);
    uint8_t b0 = mem_read((uint16_t)(last_pc));
    uint8_t b1 = mem_read((uint16_t)(last_pc + 1));
    uint8_t b2 = mem_read((uint16_t)(last_pc + 2));
    uint8_t b3 = mem_read((uint16_t)(last_pc + 3));
    char *out = (char *)malloc(256);
    snprintf(out, 256,
      "{\"executed\":%d,\"pc\":%u,\"cycles\":%llu,\"halted\":%s,"
      "\"last_instruction\":{\"addr\":%u,\"bytes\":\"%02x%02x%02x%02x\","
      "\"mnemonic\":\"%s\"}}",
      executed, (unsigned)cpu.pc, (unsigned long long)cpu.cycles,
      cpu.halted ? "true" : "false",
      (unsigned)last_pc, b0, b1, b2, b3, mnem_esc);
    return out;
}

static char *m_cpu_run(const char *p, int pl, char *e, size_t es) {
    /* Optional: set PC before running. Timeout_ms not honored in v1 —
     * client uses events.subscribe + cpu.stopped instead. */
    (void)e; (void)es;
    long pc;
    if (js_get_int(p, pl, "pc", &pc) && pc >= 0 && pc <= 0xFFFF) {
        cpu.pc = (uint16_t)pc;
        cpu.halted = 0;
    }
    /* Clear any lingering pause request. Actual run happens by the
     * main loop; control.run just releases the CPU. */
    g_pause_requested = 0;
    g_cpu_stopped = 0;          /* leave the STOPPED state */
    panel_wake();               /* and power a dark front panel back on */
    char *out = (char *)malloc(64);
    snprintf(out, 64, "{\"running\":true,\"pc\":%u}", (unsigned)cpu.pc);
    return out;
}

static char *m_cpu_pause(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    g_pause_requested = 1;
    char *out = (char *)malloc(64);
    snprintf(out, 64, "{\"pc\":%u}", (unsigned)cpu.pc);
    return out;
}

static char *m_cpu_reset(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    /* CPU + cards to the power-on jump (AUTOSTART, else 0000), like
     * MON> RESET and the front panel (FRONT_PANEL.md 10.2). */
    machine_reset(1);
    char *out = (char *)malloc(32);
    snprintf(out, 32, "{\"pc\":%u}", (unsigned)cpu.pc);
    return out;
}

/* panel.state - the graphical front panel: power, toggles, link. */
static char *m_panel_state(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    char *out = (char *)malloc(256);
    panel_state_json(out, 256);
    return out;
}

/* panel.press {"switch": examine|deposit|reset|run|step|power|protect,
 *              "position": up|down|centre}  - operate a panel switch,
 * exactly as clicking it in frontpanel-display does. Momentary switches
 * need the centre (release) too. {"toggles": n} sets the 16 address /
 * data toggles instead. Needs FRONTPANEL = on. */
static char *m_panel_press(const char *p, int pl, char *e, size_t es) {
    static const char *const names[] = { NULL, "examine", "deposit", "reset",
                                         "run", "step", "power", "protect" };
    if (!panel_enabled()) { snprintf(e, es, "no front panel (FRONTPANEL = on)"); return NULL; }
    long t;
    if (js_get_int(p, pl, "toggles", &t)) {
        if (t < 0 || t > 0xFFFF) { snprintf(e, es, "toggles out of range"); return NULL; }
        panel_set_toggles((uint16_t)t);
    } else {
        char sw[16] = "", pos[16] = "";
        js_get_str(p, pl, "switch", sw, sizeof sw);
        js_get_str(p, pl, "position", pos, sizeof pos);
        int id = -1, ps = -1;
        for (int i = 1; i <= 7; i++) if (_stricmp(sw, names[i]) == 0) id = i;
        if      (_stricmp(pos, "up") == 0)     ps = PSW_UP;
        else if (_stricmp(pos, "down") == 0)   ps = PSW_DOWN;
        else if (_stricmp(pos, "centre") == 0 || _stricmp(pos, "center") == 0) ps = PSW_CENTRE;
        if (id < 0 || ps < 0 || panel_press(id, ps) != 0) {
            snprintf(e, es, "want switch examine|deposit|reset|run|step|power|protect "
                            "and position up|down|centre");
            return NULL;
        }
    }
    char *out = (char *)malloc(256);
    panel_state_json(out, 256);
    return out;
}

static char *m_memory_read(const char *p, int pl, char *e, size_t es) {
    long addr, len;
    if (!js_get_int(p, pl, "addr", &addr) || !js_get_int(p, pl, "len", &len)) {
        snprintf(e, es, "addr and len required"); return NULL;
    }
    if (addr < 0 || addr > 0xFFFF || len < 0 || addr + len > 0x10000) {
        snprintf(e, es, "range out of bounds"); return NULL;
    }
    /* Hex string needs 2 chars per byte + ~64 bytes envelope. */
    size_t cap = (size_t)len * 2 + 128;
    char *out = (char *)malloc(cap);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    int off = snprintf(out, cap, "{\"addr\":%ld,\"bytes\":\"", addr);
    static const char hex[] = "0123456789abcdef";
    for (long i = 0; i < len; i++) {
        uint8_t b = g_mem[(uint16_t)(addr + i)];
        out[off++] = hex[b >> 4];
        out[off++] = hex[b & 0xF];
    }
    off += snprintf(out + off, cap - off, "\"}");
    return out;
}

static char *m_memory_write(const char *p, int pl, char *e, size_t es) {
    long addr;
    if (!js_get_int(p, pl, "addr", &addr) || addr < 0 || addr > 0xFFFF) {
        snprintf(e, es, "addr required"); return NULL;
    }
    /* "bytes" can be large — allocate. */
    int v = js_find_key(p, 0, pl, "bytes");
    if (v < 0 || p[v] != '"') {
        snprintf(e, es, "bytes (hex string) required"); return NULL;
    }
    /* Length bound for the string value. */
    int end = js_skip_value(p, v, pl);
    int str_hex_len = end - v - 2;  /* minus the two quotes */
    if (str_hex_len < 0 || str_hex_len & 1) {
        snprintf(e, es, "bad bytes"); return NULL;
    }
    int byte_count = str_hex_len / 2;
    if (addr + byte_count > 0x10000) {
        snprintf(e, es, "write past end of memory"); return NULL;
    }
    /* Decode directly from input. */
    int skipped = 0;
    for (int i = 0; i < byte_count; i++) {
        int hi, lo;
        char c = p[v + 1 + i*2];
        if (c >= '0' && c <= '9') hi = c - '0';
        else if (c >= 'a' && c <= 'f') hi = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') hi = c - 'A' + 10;
        else { snprintf(e, es, "bad hex"); return NULL; }
        c = p[v + 1 + i*2 + 1];
        if (c >= '0' && c <= '9') lo = c - '0';
        else if (c >= 'a' && c <= 'f') lo = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') lo = c - 'A' + 10;
        else { snprintf(e, es, "bad hex"); return NULL; }
        if (!mem_write((uint16_t)(addr + i), (uint8_t)((hi<<4)|lo))) skipped++;
    }
    char *out = (char *)malloc(64);
    snprintf(out, 64, "{\"written\":%d,\"skipped\":%d}",
             byte_count - skipped, skipped);
    return out;
}

static char *m_memory_fill(const char *p, int pl, char *e, size_t es) {
    long start, end, value;
    if (!js_get_int(p, pl, "start", &start) ||
        !js_get_int(p, pl, "end",   &end) ||
        !js_get_int(p, pl, "value", &value)) {
        snprintf(e, es, "start/end/value required"); return NULL;
    }
    if (start < 0 || end > 0xFFFF || start > end || value < 0 || value > 0xFF) {
        snprintf(e, es, "out of range"); return NULL;
    }
    int skipped = 0, written = 0;
    for (long a = start; a <= end; a++) {
        if (!mem_write((uint16_t)a, (uint8_t)value)) skipped++;
        else written++;
    }
    char *out = (char *)malloc(64);
    snprintf(out, 64, "{\"bytes\":%d,\"skipped\":%d}", written + skipped, skipped);
    return out;
}

static char *m_bp_set(const char *p, int pl, char *e, size_t es) {
    long addr;
    if (!js_get_int(p, pl, "addr", &addr) || addr < 0 || addr > 0xFFFF) {
        snprintf(e, es, "addr required"); return NULL;
    }
    bp_set((uint16_t)addr);
    return strdup("{}");
}

static char *m_bp_clear(const char *p, int pl, char *e, size_t es) {
    long addr;
    if (js_get_int(p, pl, "addr", &addr)) {
        if (addr < 0 || addr > 0xFFFF) {
            snprintf(e, es, "addr out of range"); return NULL;
        }
        bp_clear((uint16_t)addr);
        return strdup("{\"cleared\":1}");
    }
    /* No addr = clear all. */
    int n = g_bp_count;
    bp_clear_all();
    char *out = (char *)malloc(32);
    snprintf(out, 32, "{\"cleared\":%d}", n);
    return out;
}

/* Emit BP list into a growable buffer. */
static char *g_bp_list_buf;
static int   g_bp_list_len, g_bp_list_cap;
static int   g_bp_list_count;  /* emitted entries so far; 0 = first */

static void bp_list_emit(uint16_t addr) {
    char tmp[16];
    int n = snprintf(tmp, sizeof tmp,
                     g_bp_list_count ? ",%u" : "%u", (unsigned)addr);
    g_bp_list_count++;
    /* +1 char saved for the closing "]}". */
    while (g_bp_list_len + n + 3 > g_bp_list_cap) {
        g_bp_list_cap = g_bp_list_cap ? g_bp_list_cap * 2 : 128;
        g_bp_list_buf = (char *)realloc(g_bp_list_buf, g_bp_list_cap);
    }
    memcpy(g_bp_list_buf + g_bp_list_len, tmp, n);
    g_bp_list_len += n;
}

static char *m_bp_list(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    g_bp_list_buf = NULL; g_bp_list_len = 0; g_bp_list_cap = 0;
    g_bp_list_count = 0;
    /* Start with fixed prefix. */
    g_bp_list_cap = 128;
    g_bp_list_buf = (char *)malloc(g_bp_list_cap);
    memcpy(g_bp_list_buf, "{\"breakpoints\":[", 16);
    g_bp_list_len = 16;
    bp_foreach(bp_list_emit);
    /* Close array and object. */
    g_bp_list_buf[g_bp_list_len++] = ']';
    g_bp_list_buf[g_bp_list_len++] = '}';
    g_bp_list_buf[g_bp_list_len] = 0;
    return g_bp_list_buf;  /* caller frees */
}

static char *m_console_input(const char *p, int pl, char *e, size_t es) {
    int v = js_find_key(p, 0, pl, "bytes");
    if (v < 0 || p[v] != '"') {
        snprintf(e, es, "bytes required"); return NULL;
    }
    int end = js_skip_value(p, v, pl);
    int str_hex_len = end - v - 2;
    if (str_hex_len < 0 || str_hex_len & 1) {
        snprintf(e, es, "bad bytes"); return NULL;
    }
    /* The SIO card reads from tty_rx. Inject via tty's input queue. */
    for (int i = 0; i < str_hex_len / 2; i++) {
        int hi, lo;
        char c = p[v + 1 + i*2];
        if (c >= '0' && c <= '9') hi = c - '0';
        else if (c >= 'a' && c <= 'f') hi = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') hi = c - 'A' + 10;
        else { snprintf(e, es, "bad hex"); return NULL; }
        c = p[v + 1 + i*2 + 1];
        if (c >= '0' && c <= '9') lo = c - '0';
        else if (c >= 'a' && c <= 'f') lo = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') lo = c - 'A' + 10;
        else { snprintf(e, es, "bad hex"); return NULL; }
        tty_inject((uint8_t)((hi<<4)|lo));
    }
    return strdup("{}");
}

static char *m_dazzler_state(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    /* Pulls the live DAZZLER register shadow (enable, fbbase, mode) so
     * the bridge can decode the framebuffer without guessing. fbbase
     * follows the program's most recent OUT 0E (Tetris uses F000;
     * d128b.mac demos use 0000; etc.). port_0e mirrors the read-side
     * byte, which mixes the enable bit and the active-scan flag. */
    uint8_t port_0e = s100_port_in(dazzler_port_base());   /* its "0E" */
    int      enable  = 0;
    uint16_t fbbase  = 0;
    uint8_t  mode    = 0;
    dazzler_get_state(&enable, &fbbase, &mode);

    size_t cap = 2048 * 2 + 192;
    char *out = (char *)malloc(cap);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    int off = snprintf(out, cap,
        "{\"port_0e\":%u,\"enable\":%d,\"mode\":%u,\"fbbase\":%u,"
        "\"framebuffer\":\"",
        (unsigned)port_0e, enable, (unsigned)mode, (unsigned)fbbase);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 2048; i++) {
        uint8_t b = g_mem[(uint16_t)(fbbase + i)];
        out[off++] = hex[b >> 4];
        out[off++] = hex[b & 0xF];
    }
    off += snprintf(out + off, cap - off, "\"}");
    return out;
}

/* The IMSAI VIO (VIO_CARD.md): the latch (bits 0-4 of the last write to
 * base+7FF), the 2K screen RAM, and the firmware's cursor (CURLIN and
 * CURCOL at base+780/781; only meaningful while the VIO firmware drives
 * the screen). The bridge draws vio_text and vio_screenshot from this. */
static char *m_vio_state(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl;
    if (!g_config.vio_enabled) { snprintf(e, es, "no VIO card fitted (VIO = on)"); return NULL; }
    uint16_t base = imsai_vio_base();
    size_t cap = 2048 * 2 + 192;
    char *out = (char *)malloc(cap);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    int off = snprintf(out, cap,
        "{\"base\":%u,\"latch\":%u,\"cursor_row\":%u,\"cursor_col\":%u,"
        "\"ram\":\"",
        (unsigned)base, (unsigned)imsai_vio_latch(),
        (unsigned)g_mem[(uint16_t)(base + 0x780)],
        (unsigned)g_mem[(uint16_t)(base + 0x781)]);
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 2048; i++) {
        uint8_t b = g_mem[(uint16_t)(base + i)];
        out[off++] = hex[b >> 4];
        out[off++] = hex[b & 0xF];
    }
    off += snprintf(out + off, cap - off, "\"}");
    return out;
}

/* The VDM-1's 1K of screen RAM with the port byte (F high nibble, B low)
 * and the switches as proctec_vdm_switches() packs them, for the MCP
 * tools vdm_text and vdm_screenshot. */
static char *m_vdm_state(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl;
    if (!proctec_vdm_installed()) { snprintf(e, es, "no VDM-1 card fitted (VDM = on)"); return NULL; }
    uint16_t base = proctec_vdm_base();
    size_t cap = 1024 * 2 + 128;
    char *out = (char *)malloc(cap);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    int off = snprintf(out, cap,
        "{\"base\":%u,\"port\":%u,\"port_byte\":%u,\"switches\":%u,\"ram\":\"",
        (unsigned)base, (unsigned)proctec_vdm_port(),
        (unsigned)proctec_vdm_port_byte(), (unsigned)proctec_vdm_switches());
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; i < 1024; i++) {
        uint8_t b = g_mem[(uint16_t)(base + i)];
        out[off++] = hex[b >> 4];
        out[off++] = hex[b & 0xF];
    }
    off += snprintf(out + off, cap - off, "\"}");
    return out;
}

/* Build "{\"subscribed\":[\"topic1\",\"topic2\",...]}" string. */
static char *build_subscribed_result(void) {
    size_t cap = 128;
    for (int i = 0; i < g_client.topic_count; i++)
        cap += strlen(g_client.topics[i].name) + 4;
    char *out = (char *)malloc(cap);
    if (!out) return NULL;
    int off = snprintf(out, cap, "{\"subscribed\":[");
    for (int i = 0; i < g_client.topic_count; i++) {
        char esc[96];
        json_escape(g_client.topics[i].name, esc, sizeof esc);
        off += snprintf(out + off, cap - off,
                        i > 0 ? ",\"%s\"" : "\"%s\"", esc);
    }
    off += snprintf(out + off, cap - off, "]}");
    return out;
}

/* Parse a JSON array of strings at p[v] (v points at '['), calling fn
 * for each. Returns 1 on success, 0 on malformed. */
static int iter_string_array(const char *p, int pl, int v,
                              void (*fn)(const char *)) {
    if (p[v] != '[') return 0;
    v++;
    for (;;) {
        v = js_skip_ws(p, v, pl);
        if (v >= pl) return 0;
        if (p[v] == ']') return 1;
        char name[64];
        int past = js_read_str(p, v, pl, name, sizeof name);
        if (past < 0) return 0;
        fn(name);
        v = js_skip_ws(p, past, pl);
        if (v < pl && p[v] == ',') { v++; continue; }
        if (v < pl && p[v] == ']') return 1;
        return 0;
    }
}

static void topic_subscribe_void(const char *n) { topic_subscribe(n); }
static void topic_unsubscribe_void(const char *n) { topic_unsubscribe(n); }

static char *m_events_subscribe(const char *p, int pl, char *e, size_t es) {
    int v = js_find_key(p, 0, pl, "topics");
    if (v < 0) { snprintf(e, es, "topics array required"); return NULL; }
    if (!iter_string_array(p, pl, v, topic_subscribe_void)) {
        snprintf(e, es, "malformed topics"); return NULL;
    }
    return build_subscribed_result();
}

static char *m_events_unsubscribe(const char *p, int pl, char *e, size_t es) {
    int v = js_find_key(p, 0, pl, "topics");
    if (v < 0) { snprintf(e, es, "topics array required"); return NULL; }
    if (!iter_string_array(p, pl, v, topic_unsubscribe_void)) {
        snprintf(e, es, "malformed topics"); return NULL;
    }
    return build_subscribed_result();
}

static char *m_emulator_version(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    return strdup(
      "{\"emulator\":\"cpmemu\",\"version\":\"" CPMEMU_VERSION "\",\"protocol\":1,"
      "\"capabilities\":[\"monitor.session\",\"cpu\",\"memory\",\"bp\","
      "\"console\",\"dazzler\",\"events\",\"disk\"]}");
}

extern void emulator_request_exit(void);

static char *m_emulator_shutdown(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    emulator_request_exit();
    return strdup("{}");
}

/* Save a snapshot to the named folder. Wraps snapshot_save() with
 * the same semantics as MON> SAVE: path may be relative (resolved
 * against cpmemu's CWD) or absolute; the folder is created if
 * missing; existing contents are overwritten. Returns
 * {"path": "<the path>"} on success. */
static char *m_emulator_save(const char *p, int pl, char *e, size_t es) {
    char path[512];
    if (!js_get_str(p, pl, "path", path, sizeof path)) {
        snprintf(e, es, "path required"); return NULL;
    }
    if (snapshot_save(path) != 0) {
        snprintf(e, es, "snapshot_save failed (see stderr)");
        return NULL;
    }
    /* Path is going into a JSON string; backslash-escape literal
     * backslashes so Windows paths survive the round-trip. The escaped
     * text can be nearly twice the path, so the reply is sized from it. */
    char esc[1024];
    size_t j = 0;
    for (size_t i = 0; path[i] && j < sizeof esc - 2; i++) {
        if (path[i] == '\\' || path[i] == '"') esc[j++] = '\\';
        esc[j++] = path[i];
    }
    esc[j] = 0;
    size_t outsz = j + 16;
    char *out = (char *)malloc(outsz);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    snprintf(out, outsz, "{\"path\":\"%s\"}", esc);
    return out;
}

/* Restore a snapshot from the named folder. Returns the post-restore
 * PC and SP so the caller can confirm the CPU jumped to the snapshot's
 * state. */
static char *m_emulator_restore(const char *p, int pl, char *e, size_t es) {
    char path[512];
    if (!js_get_str(p, pl, "path", path, sizeof path)) {
        snprintf(e, es, "path required"); return NULL;
    }
    if (snapshot_restore(path) != 0) {
        snprintf(e, es, "snapshot_restore failed (see stderr)");
        return NULL;
    }
    char *out = (char *)malloc(128);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    sprintf(out, "{\"pc\":%u,\"sp\":%u,\"cycles\":%llu}",
            (unsigned)cpu.pc, (unsigned)cpu.sp,
            (unsigned long long)cpu.cycles);
    return out;
}

/* Return the absolute host path of the .unpacked disk-image tree the
 * running fdcServer is using. Bridge calls this once at startup to
 * resolve drive-letter writes (e.g. "drive I, user 4, file FOO.MAC")
 * to a real host path it can fopen() directly — no FIF round trip,
 * no CPU pause. The path comes from DISKS_ROOT in CPMEMU.CNF, or
 * falls back to <exe_dir>/disks. */
static char *m_disk_disks_root(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl;
    const char *path = g_config.disks_root;
    if (!path) {
        snprintf(e, es, "disks_root not configured");
        return NULL;
    }
    char esc[2 * MAX_PATH + 4];
    json_escape(path, esc, sizeof esc);
    size_t need = strlen(esc) + 16;
    char *out = (char *)malloc(need);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    snprintf(out, need, "{\"path\":\"%s\"}", esc);
    return out;
}

/* ----- Disk timing and activity (DISK_DISPLAY.md 11) ------------------- */

/* {"available":bool,"timing":bool} - the IMSAI FIF's disk timing
 * (available = FIF = internal). */
static char *m_disk_timing_get(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl; (void)e; (void)es;
    char *out = (char *)malloc(64);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    sprintf(out, "{\"available\":%s,\"timing\":%s}",
            dt_available(DA_FIF) ? "true" : "false",
            dt_enabled(DA_FIF) ? "true" : "false");
    return out;
}

/* {"on":true|false} - switch the FIF's disk timing; returns as .get. */
static char *m_disk_timing_set(const char *p, int pl, char *e, size_t es) {
    int v = js_find_key(p, 0, pl, "on");
    if (v < 0) { snprintf(e, es, "on (true/false) required"); return NULL; }
    int on;
    if (pl - v >= 4 && strncmp(p + v, "true", 4) == 0) on = 1;
    else if (pl - v >= 5 && strncmp(p + v, "false", 5) == 0) on = 0;
    else { long n; if (js_read_int(p, v, pl, &n) == v) {
               snprintf(e, es, "on must be true or false"); return NULL; }
           on = n != 0; }
    if (dt_set(DA_FIF, on) != 0) {
        snprintf(e, es, "disk timing is for the IMSAI FIF with FIF = internal");
        return NULL;
    }
    return m_disk_timing_get(p, pl, e, es);
}

/* ----- CUTS cassette units (VDM1_CARD.md 5.5) --------------------------- */

/* {"speed":1200,"fast":false,"status":"A7","units":[{"unit":1,"file":...,
 * "path":...,"pos":s,"length":s,"motor":b,"record":b,"changed":b,
 * "readonly":b}, ...]} - file and path are null with no tape. */
static char *m_tape_state(const char *p, int pl, char *e, size_t es) {
    (void)p; (void)pl;
    if (!cuts_installed()) { snprintf(e, es, "no CUTS card (CUTS = off)"); return NULL; }
    size_t cap = 600 + 4 * 2 * (2 * MAX_PATH + 4);
    char *out = (char *)malloc(cap);
    if (!out) { snprintf(e, es, "oom"); return NULL; }
    int o = snprintf(out, cap, "{\"speed\":%d,\"fast\":%s,\"status\":\"%02X\",\"units\":[",
                     cuts_speed300() ? 300 : 1200, cuts_fast() ? "true" : "false",
                     cuts_status_byte());
    for (int u = 1; u <= CUTS_UNITS; u++) {
        cuts_info_t in;
        cuts_info(u, &in);
        char nm[2 * MAX_PATH + 4], pa[2 * MAX_PATH + 4];
        if (in.name) { json_escape(in.name, nm, sizeof nm); json_escape(in.path, pa, sizeof pa); }
        o += snprintf(out + o, cap - (size_t)o,
                      "%s{\"unit\":%d,\"file\":%s%s%s,\"path\":%s%s%s,\"pos\":%.3f,"
                      "\"length\":%.3f,\"motor\":%s,\"record\":%s,\"changed\":%s,"
                      "\"readonly\":%s}",
                      u > 1 ? "," : "", u,
                      in.name ? "\"" : "", in.name ? nm : "null", in.name ? "\"" : "",
                      in.name ? "\"" : "", in.name ? pa : "null", in.name ? "\"" : "",
                      in.pos_s, in.len_s, in.motor ? "true" : "false",
                      in.rec ? "true" : "false", in.changed ? "true" : "false",
                      in.readonly ? "true" : "false");
    }
    snprintf(out + o, cap - (size_t)o, "]}");
    return out;
}

/* {"unit":1, ...}: run one recorder operation, then return tape.state. */
static char *tape_op(const char *p, int pl, char *e, size_t es, const char *op,
                     const char *argkey) {
    long unit = 0;
    if (!js_get_int(p, pl, "unit", &unit)) { snprintf(e, es, "unit (1 or 2) required"); return NULL; }
    char arg[2 * MAX_PATH] = "";
    if (argkey && !strcmp(argkey, "secs")) {
        int v = js_find_key(p, 0, pl, "secs");
        if (v < 0) { snprintf(e, es, "secs required"); return NULL; }
        int k = 0;
        while (v < pl && k < 40 && (isdigit((unsigned char)p[v]) || p[v] == '.' ||
                                    p[v] == '-' || p[v] == 'e' || p[v] == 'E' || p[v] == '+'))
            arg[k++] = p[v++];
        arg[k] = 0;
    } else if (argkey && !js_get_str(p, pl, argkey, arg, (int)sizeof arg)) {
        snprintf(e, es, "%s required", argkey);
        return NULL;
    }
    if (cuts_tape_op((int)unit, op, arg, e, es) != 0) return NULL;
    return m_tape_state(p, pl, e, es);
}

static char *m_tape_load  (const char *p, int pl, char *e, size_t es) { return tape_op(p, pl, e, es, "LOAD", "file"); }
static char *m_tape_new   (const char *p, int pl, char *e, size_t es) { return tape_op(p, pl, e, es, "NEW", "file"); }
static char *m_tape_eject (const char *p, int pl, char *e, size_t es) { return tape_op(p, pl, e, es, "EJECT", NULL); }
static char *m_tape_rewind(const char *p, int pl, char *e, size_t es) { return tape_op(p, pl, e, es, "REWIND", NULL); }
static char *m_tape_pos   (const char *p, int pl, char *e, size_t es) { return tape_op(p, pl, e, es, "POS", "secs"); }
static char *m_tape_play  (const char *p, int pl, char *e, size_t es) { return tape_op(p, pl, e, es, "PLAY", NULL); }
static char *m_tape_record(const char *p, int pl, char *e, size_t es) { return tape_op(p, pl, e, es, "RECORD", NULL); }

/* {"n":16} -> the newest n (max 256) accesses, oldest first. */
static char *m_disk_activity(const char *p, int pl, char *e, size_t es) {
    long n = 16;
    js_get_int(p, pl, "n", &n);
    if (n < 1) n = 1;
    if (n > DA_RING) n = DA_RING;
    da_rec_t *r = (da_rec_t *)malloc(sizeof(da_rec_t) * (size_t)n);
    char *out = (char *)malloc(200 + 160 * (size_t)n);
    if (!r || !out) { free(r); free(out); snprintf(e, es, "oom"); return NULL; }
    int k = da_recent(r, (int)n);
    da_totals_t t;
    da_get_totals(&t);
    static const char *OPS[] = { "?", "read", "write", "format" };
    int o = sprintf(out, "{\"totals\":{\"reads\":%llu,\"writes\":%llu,"
                    "\"formats\":%llu,\"seeks\":%llu},\"accesses\":[",
                    (unsigned long long)t.reads, (unsigned long long)t.writes,
                    (unsigned long long)t.formats, (unsigned long long)t.seeks);
    for (int i = 0; i < k; i++) {
        const char *op = r[i].op < 4 ? OPS[r[i].op] : "?";
        o += sprintf(out + o, "%s{\"cycles\":%llu,\"card\":\"%s\",\"unit\":%u,"
                     "\"op\":\"%s\",\"cyl\":%u,\"head\":%u,\"sec\":%u,"
                     "\"dma\":%ld,\"result\":%u}",
                     i ? "," : "", (unsigned long long)r[i].cycles,
                     dt_ctrl_name(r[i].ctrl), r[i].unit, op, r[i].cyl,
                     r[i].head, r[i].sec, (long)r[i].dma, r[i].result);
    }
    sprintf(out + o, "]}");
    free(r);
    return out;
}

/* ----- Request dispatch ------------------------------------------------ */

/* Process one complete line of input as a JSON-RPC request. */
static void process_line(char *line, int len) {
    /* Extract id as its JSON text (number or string), method, params offset. */
    int id_off  = js_find_key(line, 0, len, "id");
    int meth_off = js_find_key(line, 0, len, "method");
    int par_off  = js_find_key(line, 0, len, "params");

    /* If no method, treat as error at the protocol level. */
    if (meth_off < 0) return;

    /* Extract method name. */
    char method[64];
    if (js_read_str(line, meth_off, len, method, sizeof method) < 0) return;

    /* Extract id as its textual form (we pass through as-is in the
     * response). Fallback to "null" if missing. */
    char id_text[64] = "null";
    if (id_off >= 0) {
        int id_end = js_skip_value(line, id_off, len);
        if (id_end > id_off) {
            int copy = id_end - id_off;
            if (copy >= (int)sizeof id_text) copy = (int)sizeof id_text - 1;
            memcpy(id_text, &line[id_off], copy);
            id_text[copy] = 0;
        }
    }

    /* Params pointer — if absent, use empty object. */
    const char *pp  = par_off >= 0 ? &line[par_off] : "{}";
    int pp_len = par_off >= 0 ? (js_skip_value(line, par_off, len) - par_off) : 2;

    /* Find handler. */
    method_fn fn = NULL;
    for (int i = 0; METHODS[i].name; i++) {
        if (strcmp(METHODS[i].name, method) == 0) { fn = METHODS[i].fn; break; }
    }
    if (!fn) {
        send_error(id_text, -32601, "method not found");
        return;
    }

    char err_buf[256] = {0};
    char *res = fn(pp, pp_len, err_buf, sizeof err_buf);
    if (res == NULL) {
        send_error(id_text, -32602, err_buf[0] ? err_buf : "invalid params");
        return;
    }
    send_result(id_text, res);
    free(res);
}

/* ----- Listener + per-tick handler ------------------------------------- */

static void accept_new_client(void) {
    struct sockaddr_in addr;
    socklen_t alen = sizeof addr;
    SOCKET s = accept(g_listener, (struct sockaddr *)&addr, &alen);
    if (s == INVALID_SOCKET) return;
    if (g_client_active) {
        /* Single-client — refuse additional connections. */
        closesocket(s);
        return;
    }
    sock_set_nonblock(s);
    memset(&g_client, 0, sizeof g_client);
    g_client.sock = s;
    g_client_active = 1;
    /* Send hello notification. */
    client_enqueue_str(
      "{\"jsonrpc\":\"2.0\",\"method\":\"hello\",\"params\":"
      "{\"protocol\":1,\"emulator\":\"cpmemu\",\"version\":\"" CPMEMU_VERSION "\","
      "\"capabilities\":[\"monitor.session\",\"cpu\",\"memory\",\"bp\","
      "\"console\",\"dazzler\",\"events\"]}}\n");
    trace_printf("CONTROL: client connected");
}

static void disconnect_client(const char *why) {
    if (!g_client_active) return;
    closesocket(g_client.sock);
    /* Free buffers + topic queue contents. */
    for (int i = 0; i < g_client.topic_count; i++) {
        topic_t *t = &g_client.topics[i];
        free(t->name);
        for (int j = 0; j < t->q_count; j++)
            free(t->queue[(t->q_head + j) % EVENT_QUEUE_MAX]);
    }
    free(g_client.recv_buf);
    free(g_client.send_buf);
    memset(&g_client, 0, sizeof g_client);
    g_client_active = 0;
    trace_printf("CONTROL: client disconnected (%s)", why ? why : "unknown");
}

/* Recv whatever's available, split on newlines, process each line. */
static void recv_pump(void) {
    for (;;) {
        int space = g_client.recv_cap - g_client.recv_len;
        if (space < 4096) {
            int newcap = g_client.recv_cap ? g_client.recv_cap * 2 : 4096;
            if (newcap > RECV_BUF_LIMIT) {
                disconnect_client("recv buffer too big");
                return;
            }
            char *nb = (char *)realloc(g_client.recv_buf, newcap);
            if (!nb) { disconnect_client("oom"); return; }
            g_client.recv_buf = nb;
            g_client.recv_cap = newcap;
            space = g_client.recv_cap - g_client.recv_len;
        }
        int rc = recv(g_client.sock,
                      g_client.recv_buf + g_client.recv_len, space, 0);
        if (rc > 0) {
            g_client.recv_len += rc;
        } else if (rc == 0) {
            disconnect_client("peer closed");
            return;
        } else {
            int err = WSAGetLastError();
            if (err == WSAEWOULDBLOCK) break;
            disconnect_client("recv error");
            return;
        }
    }
    /* Process any complete lines. */
    for (;;) {
        int nl = -1;
        for (int i = 0; i < g_client.recv_len; i++) {
            if (g_client.recv_buf[i] == '\n') { nl = i; break; }
        }
        if (nl < 0) break;
        g_client.recv_buf[nl] = 0;
        process_line(g_client.recv_buf, nl);
        int remain = g_client.recv_len - nl - 1;
        if (remain > 0)
            memmove(g_client.recv_buf, g_client.recv_buf + nl + 1, remain);
        g_client.recv_len = remain;
    }
}

/* ----- Public API ------------------------------------------------------ */

int control_init(uint16_t port) {
    if (port == 0) return 0;
    if (!g_wsa_inited) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            fprintf(stderr, "control: WSAStartup failed\n");
            return 1;
        }
        g_wsa_inited = 1;
    }
    g_listener = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listener == INVALID_SOCKET) {
        fprintf(stderr, "control: socket failed\n");
        return 1;
    }
    int yes = 1;
    setsockopt(g_listener, SOL_SOCKET, SO_REUSEADDR,
               (const char *)&yes, sizeof yes);
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);
    if (bind(g_listener, (struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "control: bind %d failed (err=%d)\n",
                port, WSAGetLastError());
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
        return 1;
    }
    if (listen(g_listener, 1) != 0) {
        fprintf(stderr, "control: listen failed\n");
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
        return 1;
    }
    sock_set_nonblock(g_listener);
    log_status("control: listening on 127.0.0.1:%d\n", port);
    return 0;
}

void control_tick(void) {
    if (g_listener == INVALID_SOCKET) return;
    if (!g_client_active) accept_new_client();
    else {
        recv_pump();
        if (g_client_active) {
            event_drain();
            send_pump();
        }
    }
}

void control_shutdown(void) {
    disconnect_client("shutdown");
    if (g_listener != INVALID_SOCKET) {
        closesocket(g_listener);
        g_listener = INVALID_SOCKET;
    }
}
