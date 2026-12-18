/* hostserial.h - a host serial port (COMx on Windows, /dev/tty* on Linux),
 * raw bytes, no flow control, DTR and RTS on, reads that never wait.
 * Header-only; shared by tek-display, d7a-player and cpmemu's com:
 * backend on Linux (LINUX_PORT.md section 6.6).
 *
 *   hostser_t s;
 *   if (hostser_open(&s, "COM3", 9600, 8, 'N', 1) != 0)      // or /dev/ttyUSB0
 *       fprintf(stderr, "%s\n", s.err);
 *   long n = hostser_read(&s, buf, sizeof buf);   // >0 bytes, 0 none, -1 error
 *   hostser_write(&s, data, len);                 // 0 ok, -1 error
 *   hostser_close(&s);
 *
 * After an error the port is closed and s.err says why. */

#ifndef CPMEMU_HOSTSERIAL_H
#define CPMEMU_HOSTSERIAL_H

#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define HOSTSER_FN static __inline
#else
#define HOSTSER_FN static inline
#endif

typedef struct {
#ifdef _WIN32
    void *h;                    /* HANDLE; INVALID_HANDLE_VALUE when closed */
#else
    int   fd;                   /* -1 when closed */
#endif
    char  err[160];
} hostser_t;

#ifdef _WIN32
/* ---------------------------------------------------------------- Windows */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

HOSTSER_FN void hostser_init(hostser_t *s) { s->h = INVALID_HANDLE_VALUE; s->err[0] = 0; }
static int  hostser_is_open(const hostser_t *s) { return s->h != INVALID_HANDLE_VALUE; }

HOSTSER_FN void hostser_close(hostser_t *s) {
    if (s->h != INVALID_HANDLE_VALUE) CloseHandle(s->h);
    s->h = INVALID_HANDLE_VALUE;
}

HOSTSER_FN int hostser_fail(hostser_t *s, const char *what) {
    snprintf(s->err, sizeof s->err, "%s failed (error %lu)", what,
             (unsigned long)GetLastError());
    hostser_close(s);
    return -1;
}

HOSTSER_FN int hostser_open(hostser_t *s, const char *name, unsigned long baud,
                        int data_bits, char parity, int stop_bits) {
    char path[300];
    hostser_init(s);
    /* The \\.\COMx form is required for COM10 and up. */
    snprintf(path, sizeof path, "\\\\.\\%s", name);
    s->h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                       OPEN_EXISTING, 0, NULL);
    if (s->h == INVALID_HANDLE_VALUE) {
        snprintf(s->err, sizeof s->err, "cannot open %s (error %lu)", name,
                 (unsigned long)GetLastError());
        return -1;
    }
    DCB dcb;
    memset(&dcb, 0, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    GetCommState(s->h, &dcb);
    dcb.BaudRate        = (DWORD)baud;
    dcb.ByteSize        = (BYTE)data_bits;
    dcb.Parity          = parity == 'E' ? EVENPARITY : parity == 'O' ? ODDPARITY : NOPARITY;
    dcb.StopBits        = stop_bits == 2 ? TWOSTOPBITS : ONESTOPBIT;
    dcb.fBinary         = TRUE;
    dcb.fParity         = FALSE;
    dcb.fOutxCtsFlow    = FALSE;        /* no hardware or software handshake */
    dcb.fOutxDsrFlow    = FALSE;
    dcb.fDsrSensitivity = FALSE;
    dcb.fDtrControl     = DTR_CONTROL_ENABLE;   /* some adapters need DTR/RTS */
    dcb.fRtsControl     = RTS_CONTROL_ENABLE;
    dcb.fInX            = FALSE;
    dcb.fOutX           = FALSE;
    if (!SetCommState(s->h, &dcb)) return hostser_fail(s, "SetCommState");
    COMMTIMEOUTS to;
    memset(&to, 0, sizeof to);
    to.ReadIntervalTimeout = MAXDWORD;          /* reads return at once */
    SetCommTimeouts(s->h, &to);
    PurgeComm(s->h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    return 0;
}

HOSTSER_FN long hostser_read(hostser_t *s, void *buf, size_t n) {
    DWORD got = 0;
    if (s->h == INVALID_HANDLE_VALUE) return -1;
    if (!ReadFile(s->h, buf, (DWORD)n, &got, NULL)) return hostser_fail(s, "read");
    return (long)got;
}

HOSTSER_FN int hostser_write(hostser_t *s, const void *data, size_t n) {
    DWORD wrote = 0;
    if (s->h == INVALID_HANDLE_VALUE) return -1;
    if (!WriteFile(s->h, data, (DWORD)n, &wrote, NULL)) return hostser_fail(s, "write");
    return 0;
}

#else
/* ------------------------------------------------------------------ Linux */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

HOSTSER_FN void hostser_init(hostser_t *s) { s->fd = -1; s->err[0] = 0; }
static int  hostser_is_open(const hostser_t *s) { return s->fd >= 0; }

HOSTSER_FN void hostser_close(hostser_t *s) {
    if (s->fd >= 0) close(s->fd);
    s->fd = -1;
}

HOSTSER_FN int hostser_fail(hostser_t *s, const char *what) {
    snprintf(s->err, sizeof s->err, "%s failed (%s)", what, strerror(errno));
    hostser_close(s);
    return -1;
}

HOSTSER_FN speed_t hostser_speed(unsigned long baud) {
    switch (baud) {
    case 50: return B50;          case 75: return B75;
    case 110: return B110;        case 134: return B134;
    case 150: return B150;        case 200: return B200;
    case 300: return B300;        case 600: return B600;
    case 1200: return B1200;      case 1800: return B1800;
    case 2400: return B2400;      case 4800: return B4800;
    case 9600: return B9600;      case 19200: return B19200;
    case 38400: return B38400;    case 57600: return B57600;
    case 115200: return B115200;  case 230400: return B230400;
#ifdef B460800
    case 460800: return B460800;
#endif
#ifdef B921600
    case 921600: return B921600;
#endif
    default: return 0;
    }
}

HOSTSER_FN int hostser_open(hostser_t *s, const char *name, unsigned long baud,
                        int data_bits, char parity, int stop_bits) {
    hostser_init(s);
    speed_t sp = hostser_speed(baud);
    if (!sp) {
        snprintf(s->err, sizeof s->err, "%lu baud is not a standard rate", baud);
        return -1;
    }
    s->fd = open(name, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (s->fd < 0) {
        snprintf(s->err, sizeof s->err, "cannot open %s (%s)%s", name, strerror(errno),
                 errno == EACCES ? " - is your user in the dialout group?" : "");
        return -1;
    }
    struct termios t;
    if (tcgetattr(s->fd, &t) != 0) return hostser_fail(s, "tcgetattr");
    cfmakeraw(&t);                                  /* raw bytes, no echo */
    t.c_cflag &= ~(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS);
    t.c_cflag |= CLOCAL | CREAD | HUPCL;
    t.c_cflag |= data_bits == 5 ? CS5 : data_bits == 6 ? CS6 : data_bits == 7 ? CS7 : CS8;
    if (parity == 'E') t.c_cflag |= PARENB;
    if (parity == 'O') t.c_cflag |= PARENB | PARODD;
    if (stop_bits == 2) t.c_cflag |= CSTOPB;
    t.c_iflag &= ~(IXON | IXOFF | IXANY);           /* no XON/XOFF either */
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    cfsetispeed(&t, sp);
    cfsetospeed(&t, sp);
    if (tcsetattr(s->fd, TCSANOW, &t) != 0) return hostser_fail(s, "tcsetattr");
    int bits = TIOCM_DTR | TIOCM_RTS;
    (void)ioctl(s->fd, TIOCMBIS, &bits);            /* not every device has them */
    tcflush(s->fd, TCIOFLUSH);
    return 0;
}

HOSTSER_FN long hostser_read(hostser_t *s, void *buf, size_t n) {
    if (s->fd < 0) return -1;
    /* With VMIN = VTIME = 0 a tty read returns 0 when nothing is waiting,
     * so 0 can't mean "unplugged". poll() reports a hang-up instead. */
    struct pollfd p = { s->fd, POLLIN, 0 };
    if (poll(&p, 1, 0) <= 0) return 0;
    if (p.revents & (POLLERR | POLLNVAL) ||
        ((p.revents & POLLHUP) && !(p.revents & POLLIN))) {
        snprintf(s->err, sizeof s->err, "device closed (hang-up)");
        hostser_close(s);
        return -1;
    }
    ssize_t got = read(s->fd, buf, n);
    if (got > 0) return (long)got;
    if (got == 0) {                     /* readable but empty: hung up */
        snprintf(s->err, sizeof s->err, "device closed (hang-up)");
        hostser_close(s);
        return -1;
    }
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    return hostser_fail(s, "read");
}

HOSTSER_FN int hostser_write(hostser_t *s, const void *data, size_t n) {
    if (s->fd < 0) return -1;
    ssize_t w = write(s->fd, data, n);
    if (w >= 0 || errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return 0;       /* a full output queue drops bytes, as on Windows */
    return hostser_fail(s, "write");
}
#endif

#endif
