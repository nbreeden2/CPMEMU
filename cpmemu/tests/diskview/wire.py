"""disk-display wire protocol (DISK_DISPLAY.md section 7): a listener that
stands in for disk-display, and a frame decoder.

Run on its own it dumps every frame cpmemu sends:
    python tests\\diskview\\wire.py [--port 13795]
then start cpmemu with a profile that has DISKVIEW = on.
"""
import socket
import struct
import sys
import threading

PORT = 13795
T_HELLO, T_DRIVES, T_ACTIVITY, T_TIMING = 0x01, 0x02, 0x03, 0x04
R_HELLO = 0x81
CTRL = {0: "FIF", 1: "DCDD", 2: "CFDC", 3: "WDI"}
OPS = {1: "R", 2: "W", 3: "F"}


class Reader:
    def __init__(self, b):
        self.b, self.o = b, 0

    def u8(self):
        v = self.b[self.o]
        self.o += 1
        return v

    def u16(self):
        v = struct.unpack_from("<H", self.b, self.o)[0]
        self.o += 2
        return v

    def s(self):
        n = self.u8()
        v = self.b[self.o:self.o + n].decode("latin-1")
        self.o += n
        return v

    def done(self):
        return self.o == len(self.b)


def decode(t, p):
    """One frame's payload as a dict; raises if it is malformed."""
    r = Reader(p)
    if t == T_HELLO:
        d = {"type": "HELLO", "version": r.u8(), "ctrls": []}
        for _ in range(r.u8()):
            d["ctrls"].append((r.u8(), r.s()))
    elif t == T_DRIVES:
        d = {"type": "DRIVES", "drives": []}
        for _ in range(r.u8()):
            d["drives"].append({
                "ctrl": r.u8(), "unit": r.u8(), "label": r.s(), "kind": r.u8(),
                "cyls": r.u16(), "heads": r.u8(), "spt": r.u16(),
                "secsize": r.u16(), "flags": r.u8(), "name": r.s(),
                "rpm": r.u16()})
    elif t == T_ACTIVITY:
        d = {"type": "ACTIVITY", "sel": (r.u8(), r.u8())}
        d["last"] = dict(ctrl=r.u8(), unit=r.u8(), op=r.u8(), cyl=r.u16(),
                         head=r.u8(), sec=r.u16(), dma=r.u16(), result=r.u8())
        d["heads"] = [(r.u16(), r.u16()) for _ in range(r.u8())]
        d["recs"] = [dict(ctrl=r.u8(), unit=r.u8(), op=r.u8(), cyl=r.u16(),
                          head=r.u8(), sec=r.u16(), result=r.u8())
                     for _ in range(r.u8())]
        d["dropped"] = r.u16()
    elif t == T_TIMING:
        d = {"type": "TIMING", "on": r.u8()}
    else:
        raise ValueError(f"unknown frame type {t:#04x}")
    if not r.done():
        raise ValueError(f"{d['type']}: {len(p) - r.o} bytes left over")
    return d


class Listener:
    """Accepts cpmemu's connections one after another; each connection's
    decoded frames go into its own list in .sessions."""

    def __init__(self, port=PORT, on_frame=None):
        self.sessions = []
        self.errors = []
        self.on_frame = on_frame
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", port))
        self.srv.listen(1)
        self.stopping = False
        self.th = threading.Thread(target=self._run, daemon=True)
        self.th.start()

    def _run(self):
        while not self.stopping:
            try:
                conn, _ = self.srv.accept()
            except OSError:
                return
            frames = []
            self.sessions.append(frames)
            conn.sendall(bytes([R_HELLO, 1, 0, 1]))
            buf = b""
            while True:
                try:
                    data = conn.recv(65536)
                except OSError:
                    break
                if not data:
                    break
                buf += data
                while len(buf) >= 3:
                    n = buf[1] | (buf[2] << 8)
                    if len(buf) < 3 + n:
                        break
                    try:
                        f = decode(buf[0], buf[3:3 + n])
                        frames.append(f)
                        if self.on_frame:
                            self.on_frame(f)
                    except Exception as e:  # noqa: BLE001
                        self.errors.append(str(e))
                    buf = buf[3 + n:]
            conn.close()

    def close(self):
        self.stopping = True
        self.srv.close()


def show(f):
    if f["type"] == "HELLO":
        print(f"HELLO v{f['version']}: " +
              ", ".join(f"{CTRL.get(c, c)} '{t}'" for c, t in f["ctrls"]))
    elif f["type"] == "DRIVES":
        print(f"DRIVES {len(f['drives'])}")
        for d in f["drives"]:
            print(f"  {CTRL.get(d['ctrl'])} {d['label']:4} unit {d['unit']:2} kind {d['kind']} "
                  f"{d['cyls']}x{d['heads']}x{d['spt']}x{d['secsize']} flags {d['flags']:02X} "
                  f"{d['rpm']} rpm {d['name']}")
    elif f["type"] == "ACTIVITY":
        l = f["last"]
        recs = " ".join(f"{OPS.get(r['op'], '?')}{r['cyl']}/{r['sec']}" for r in f["recs"])
        print(f"ACTIVITY sel {f['sel']} last {CTRL.get(l['ctrl'], '-')}:{l['unit']} "
              f"c{l['cyl']} s{l['sec']} dma {l['dma']:04X} res {l['result']:02X} | "
              f"{len(f['recs'])} recs, {f['dropped']} dropped | {recs[:60]}")
    else:
        print(f)


if __name__ == "__main__":
    port = int(sys.argv[sys.argv.index("--port") + 1]) if "--port" in sys.argv else PORT
    print(f"listening on 127.0.0.1:{port} (Ctrl-C to stop)")
    Listener(port, show)
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        pass
