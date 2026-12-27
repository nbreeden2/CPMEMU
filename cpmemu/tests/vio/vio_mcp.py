"""vio_mcp.py - the MCP tools vio_text and vio_screenshot (VIO_CARD.md 6).

Boots the imsai-vio profile as vio_boot.py does, then calls the two tools
straight from mcp-bridge/src/bridge.py (no MCP client needed), pointed at
the test's control port:
  1. vio_text after the boot shows CP/M's banner and the A> prompt, the
     mode, and the firmware's cursor on the A> line.
  2. Save / restore: blank and scribble on the screen, restore, and the
     text, latch and cursor come back.
  3. The test pokes a 40-column, whole-screen-reverse picture with block
     graphics, then compares vio_screenshot dot for dot with the picture
     vio-display dumps when cpmemu quits (vio-display draws 560 x 240;
     the screenshot doubles each scan to 560 x 480).

    python tests\\vio\\vio_mcp.py

Needs the bridge's packages (pip install -r mcp-bridge\\requirements.txt).
Uses control port 13860 and display port 13858. Dev-only, not shipped.
"""
import asyncio
import os
import struct
import subprocess
import sys
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import vio_boot as vb                                     # noqa: E402

bs = vb.bs
os.environ["CPMEMU_PORT"] = str(vb.CTRL_PORT)
sys.path.insert(0, os.path.join(vb.REPO, "mcp-bridge", "src"))
import bridge                                             # noqa: E402

DUMP = os.path.join(vb.OUT, "vio_mcp.bmp")
PNG_OUT = os.path.join(vb.OUT, "vio_mcp.png")


def read_png(data):
    """RGBA rows from a PNG with filter 0 only (what the bridge writes)."""
    pos, idat, w, h = 8, b"", 0, 0
    while pos < len(data):
        n, tag = struct.unpack_from(">I4s", data, pos)
        body = data[pos + 8:pos + 8 + n]
        if tag == b"IHDR":
            w, h = struct.unpack_from(">II", body)
        elif tag == b"IDAT":
            idat += body
        pos += 12 + n
    raw = zlib.decompress(idat)
    rows = []
    for y in range(h):
        line = raw[y * (w * 4 + 1):(y + 1) * (w * 4 + 1)]
        assert line[0] == 0, "filter byte"
        rows.append([tuple(line[1 + x * 4:1 + x * 4 + 3]) for x in range(w)])
    return w, h, rows


def read_bmp(path):
    d = open(path, "rb").read()
    off, w, h = struct.unpack_from("<I", d, 10)[0], *struct.unpack_from("<ii", d, 18)
    rowb = (w * 3 + 3) & ~3
    return w, h, [[(d[off + (h - 1 - y) * rowb + x * 3 + 2],
                    d[off + (h - 1 - y) * rowb + x * 3 + 1],
                    d[off + (h - 1 - y) * rowb + x * 3]) for x in range(w)]
                  for y in range(h)]


async def with_bridge(fails):
    rpc = bridge.client.rpc
    await bridge.ensure_connected()
    t = await bridge.vio_text()
    text = "\n".join(t["text"])
    row = max(i for i, s in enumerate(t["text"]) if s.startswith("A>"))
    checks = [
        ("banner", "54K CP/M 2.2" in text),
        ("mode", t["mode"] == "lower 128 + reverse" and t["columns"] == 80
         and t["lines"] == 24 and t["latch"] == "08"),
        ("cursor", t["cursor"] == [row, 2]),
        ("cursor shown reversed", [row, 2] in t["reversed"]),
    ]
    for name, good in checks:
        print(f"[vio] vio_text {name:22s} {'PASS' if good else 'FAIL'}")
        if not good:
            fails.append(name)
    if fails:
        print(t)

    # Stop the CPU so CP/M can't redraw the screen from here on.
    await rpc("monitor.break")
    await asyncio.sleep(0.3)

    # Snapshot: save, blank the screen and scribble on it, restore; the
    # text, latch and cursor must come back.
    snap = os.path.join(vb.OUT, "vio_mcp.snap")
    await rpc("emulator.save", {"path": snap})
    await rpc("memory.fill", {"start": 0xF000, "end": 0xF77F, "value": 0x58})
    await rpc("memory.write", {"addr": 0xF7FF, "bytes": "00"})
    blank = await bridge.vio_text()
    await rpc("emulator.restore", {"path": snap})
    back = await bridge.vio_text()
    good = (blank["mode"] == "blank" and back["text"] == t["text"]
            and back["latch"] == "08" and back["cursor"] == t["cursor"])
    print(f"[vio] {'save / restore':31s} {'PASS' if good else 'FAIL'}")
    if not good:
        fails.append("save / restore")
        print(blank["mode"], back)

    # A picture to compare with vio-display's.
    await rpc("memory.write", {"addr": 0xF000, "bytes": bytes(range(0x80, 0xC0)).hex()})
    await rpc("memory.write", {"addr": 0xF000 + 80, "bytes": b"VIO 40 COLUMNS".hex()})
    await rpc("memory.write", {"addr": 0xF7FF, "bytes": "1d"})   # 40 col, 256, reverse
    await asyncio.sleep(1.5)                  # > the card's full-compare interval
    png = (await bridge.vio_screenshot()).data
    open(PNG_OUT, "wb").write(png)
    t2 = await bridge.vio_text()
    good = (t2["columns"] == 40 and t2["screen_reversed"]
            and t2["text"][2].startswith("VIO 40 COLUMNS"))
    print(f"[vio] vio_text {'40 col + reverse':22s} {'PASS' if good else 'FAIL'}")
    if not good:
        fails.append("40 col text")
        print(t2)
    await rpc("console.input", {"bytes": b"QUIT\r".hex()})
    return png


def main():
    if not os.path.exists(vb.VIO_EXE):
        print("vio-display not built: run vio-display\\build.bat")
        return 1
    bs.stage_runtime()
    vb.stage_disks()
    prof = vb.write_profile()
    os.makedirs(vb.OUT, exist_ok=True)
    if os.path.exists(DUMP):
        os.remove(DUMP)
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    disp = subprocess.Popen([vb.VIO_EXE, str(vb.DISP_PORT), "--dump", DUMP], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7
    emu = subprocess.Popen([bs.EXE, "--profile", "_t_vioboot", "--no-autostart"],
                           cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                           startupinfo=si)
    bs.PORT = vb.CTRL_PORT
    c = bs.Ctl()
    fails = []
    try:
        if not c.connect(time.time() + 15):
            print("[vio] control port never opened")
            return 1
        c.rpc("events.subscribe", {"topics": ["console.output", "monitor.output"]})
        ok, _ = vb.wait_screen(c, r"A>\s*$", 30)
        if not ok:
            print("[vio] CP/M did not reach A>")
            return 1

        # cpmemu serves one control client at a time: hand over to the bridge.
        c.sock.close()
        png = asyncio.run(with_bridge(fails))
    finally:
        for p in (emu, disp):
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
        os.remove(prof)

    w, h, shot = read_png(png)
    bw, bh, ref = read_bmp(DUMP)
    bad = -1
    if (w, h) == (560, 480) and (bw, bh) == (560, 240):
        bad = sum(1 for y in range(480) for x in range(560) if shot[y][x] != ref[y // 2][x])
    good = bad == 0
    print(f"[vio] vio_screenshot {'vs vio-display':16s} "
          f"{'PASS' if good else f'FAIL  {w}x{h} vs {bw}x{bh}, {bad} dots differ'}")
    if not good:
        fails.append("screenshot")
    print(f"[vio] {'all passed' if not fails else 'FAILED: ' + ', '.join(fails)}; "
          f"picture in {PNG_OUT}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
