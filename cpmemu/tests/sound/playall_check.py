"""playall_check.py - the sound card's PLAY ALL (OUT B0h,4n), without a sound.

Two parts, both silent (nothing reaches the PC's MIDI synth or speakers):

  player  sound-player's handle_play/handle_stop with stand-in renderers
          whose songs "end" after a moment. PLAY ALL from slot n plays
          the cart's songs in order from n, skips empty slots, goes
          round again after the last, and stops on STOP or a new PLAY.
          A single PLAY still loops its one song.
  card    cpmemu's card against a stand-in player on a spare port:
          OUTP B0 40 sends PLAY [0, flags 02]; with the player's
          NOW_PLAYING [n, 02] the port reads 5n; 50-7F and 80-FF send
          nothing; 3n is still PLAY [n, 01]; 00 is STOP.

    python tests\\sound\\playall_check.py [path/to/cpmemu]
Exit 0 = all checks pass.
"""
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
CPMEMU = os.path.abspath(os.path.join(HERE, "..", ".."))
REPO = os.path.dirname(CPMEMU)
EXE = (sys.argv[1] if len(sys.argv) > 1 else
       os.path.join(CPMEMU, "build", "cpmemu.exe" if os.name == "nt" else "cpmemu"))
RT = os.path.join(HERE, "rt")
PORT = 13953

fails = 0


def check(cond, what):
    global fails
    print(("  ok   " if cond else "  FAIL ") + what)
    if not cond:
        fails += 1


def frames(buf):
    """Split a byte string of [u16 len][type][payload] frames."""
    out, i = [], 0
    while i + 2 <= len(buf):
        (n,) = struct.unpack(">H", buf[i:i + 2])
        if i + 2 + n > len(buf):
            break
        out.append((buf[i + 2], bytes(buf[i + 3:i + 2 + n])))
        i += 2 + n
    return out


# --------------------------------------------------------------------------
# Part 1: the player's logic

class FakeRenderer:
    """Stands in for MidiRenderer: a song played once 'ends' after SONG
    seconds and calls on_end from its own thread, as the real one does."""
    SONG = 0.3

    def __init__(self):
        self.played = []
        self.gen = 0

    def play(self, path, loop=True, on_end=None):
        self.gen += 1
        g = self.gen
        self.played.append((path.name, loop))
        if not loop and on_end is not None:
            def end():
                time.sleep(self.SONG)
                if self.gen == g:
                    on_end()
            threading.Thread(target=end, daemon=True).start()

    def stop(self):
        self.gen += 1


def player_part():
    sys.path.insert(0, os.path.join(REPO, "sound-player"))
    import sound_player as sp
    from pathlib import Path
    print("[playall] player")
    slots = {0: Path("0.mid"), 1: Path("1.mid"), 3: Path("3.mid")}   # 2 empty
    a, b = socket.socketpair()
    b.settimeout(0.2)
    midi = FakeRenderer()
    state = {"playing": None, "gen": 0, "lock": threading.Lock()}

    def read_for(secs):
        buf, end = b"", time.time() + secs
        while time.time() < end:
            try:
                buf += b.recv(4096)
            except socket.timeout:
                pass
        return frames(buf)

    NP, NS = sp.FRAME_NOW_PLAYING, sp.FRAME_NOW_STOPPED
    sp.handle_play(a, slots, bytes([0, 0x02]), state, midi, None)
    got = read_for(FakeRenderer.SONG * 4 + 0.15)
    want = [(NP, bytes([s, 2])) for s in (0, 1, 3, 0)]
    check(got[:4] == want, f"PLAY ALL from 0: songs 0, 1, 3, then 0 again ({got[:5]})")
    check(all(not loop for _, loop in midi.played), "each song is played once, not looped")

    sp.handle_stop(a, state, midi, None)
    got = read_for(FakeRenderer.SONG * 3)
    check(got and got[-1] == (NS, b"") and all(t != NP for t, _ in got[-1:]),
          "STOP: NOW_STOPPED")
    check(not any(t == NP for t, _ in got[1:]), f"nothing plays after STOP ({got})")

    sp.handle_play(a, slots, bytes([2, 0x02]), state, midi, None)
    got = read_for(FakeRenderer.SONG * 2 + 0.15)
    check(got[:2] == [(NP, bytes([3, 2])), (NP, bytes([0, 2]))],
          f"PLAY ALL from 2 (empty): starts at 3, then round to 0 ({got[:3]})")

    midi.played.clear()
    sp.handle_play(a, slots, bytes([1, 0x01]), state, midi, None)
    got = read_for(FakeRenderer.SONG * 3)
    check(got == [(NP, bytes([1, 1]))], f"a PLAY of song 1 stops the round; song 1 loops ({got})")
    check(midi.played == [("1.mid", True)], "song 1 played on a loop")

    sp.handle_play(a, {}, bytes([0, 0x02]), state, midi, None)
    got = read_for(0.3)
    check(got == [(NS, b"")], "PLAY ALL on an empty cart: NOW_STOPPED")
    a.close()
    b.close()


# --------------------------------------------------------------------------
# Part 2: cpmemu's card

def card_part():
    print("[playall] card")
    if not os.path.exists(EXE):
        check(False, f"{EXE} not built")
        return
    shutil.rmtree(RT, ignore_errors=True)
    os.makedirs(os.path.join(RT, "profiles"))
    exe = os.path.join(RT, os.path.basename(EXE))
    shutil.copy2(EXE, exe)
    with open(os.path.join(RT, "halt.hex"), "w") as f:
        f.write(":010000007689\n:00000001FF\n")              # HLT at 0000
    with open(os.path.join(RT, "profiles", "sndtest.cnf"), "w") as f:
        f.write("ROM = ../halt.hex\nSOUND = on\nSOUND_HOST = 127.0.0.1\n"
                f"SOUND_PORT_TCP = {PORT}\n")

    srv = socket.socket()
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", PORT))
    srv.listen(1)
    got = []

    def fake_player():
        srv.settimeout(20)
        try:
            c, _ = srv.accept()
        except socket.timeout:
            return
        buf = b""
        c.settimeout(20)
        while True:
            try:
                d = c.recv(4096)
            except OSError:
                break
            if not d:
                break
            buf += d
            fs = frames(buf)
            used = sum(3 + len(p) for _, p in fs)
            buf = buf[used:]
            for t, p in fs:
                got.append((t, p))
                if t == 0x01:                                   # PLAY -> NOW_PLAYING
                    c.sendall(struct.pack(">HB", 3, 0x80) + bytes([p[0], p[1]]))
                elif t == 0x02:                                 # STOP -> NOW_STOPPED
                    c.sendall(struct.pack(">HB", 1, 0x81))
                elif t == 0x04:                                 # CART_QUERY -> empty
                    c.sendall(struct.pack(">HB", 2, 0x83) + b"\x00")
        c.close()

    th = threading.Thread(target=fake_player, daemon=True)
    th.start()
    # CART waits for the player's answer, so the NOW_PLAYING sent before
    # it has arrived by the time INP reads the port.
    cmds = ["OUTP B0 40", "CART", "INP B0",
            "OUTP B0 55", "OUTP B0 C3", "CART",
            "OUTP B0 32", "CART", "INP B0",
            "OUTP B0 47", "CART", "INP B0",
            "OUTP B0 00", "CART", "INP B0", "Q"]
    p = subprocess.run([exe, "--profile", "sndtest", "--no-autostart"], cwd=RT,
                       input="".join(c + "\r" for c in cmds).encode(),
                       capture_output=True, timeout=60)
    th.join(5)
    srv.close()
    out = (p.stdout + p.stderr).decode("latin-1").replace("\r", "")
    with open(os.path.join(RT, "out.txt"), "w") as f:
        f.write(out)
    # (cpmemu also sends a STOP as it quits.)
    plays = [(t, p) for t, p in got if t in (0x01, 0x02)][:4]
    check(plays == [(0x01, bytes([0, 2])), (0x01, bytes([2, 1])),
                    (0x01, bytes([7, 2])), (0x02, b"")],
          f"40 -> PLAY [0,02]; 55, C3 send nothing; 32 -> PLAY [2,01]; "
          f"47 -> PLAY [7,02]; 00 -> STOP ({plays})")
    import re
    reads = re.findall(r"port B0 -> ([0-9A-F]{2})", out, re.I)
    check(reads[:4] == ["50", "32", "57", "00"],
          f"the port reads 50, 32, 57, 00 ({reads}; output in {RT}\\out.txt)")


def main():
    player_part()
    card_part()
    print(f"[playall] {'PASS' if not fails else 'FAIL'} ({fails} failed check(s))")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
