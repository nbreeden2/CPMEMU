"""vdm_mcp.py - the MCP tools vdm_text and vdm_screenshot (VDM1_CARD.md 6).

Boots the altair-vdm profile (CUTER, then RESET + GO to CP/M 2.2 off the
Tarbell) and calls the two tools straight from mcp-bridge/src/bridge.py
(no MCP client needed), pointed at the test's control port:
  1. vdm_text at power-on shows CUTER's > prompt; after the CP/M boot
     and a DIR B: the screen has scrolled (the port byte's start line
     moved) and vdm_text still reads top to bottom: the banner, then
     DIR's listing, then the B> prompt on the last line used.
  2. Save / restore: scribble on the screen and the port byte, restore,
     and the text and port byte come back.
  3. The test pokes a screen with control characters, bit-7 cells, a
     window shade and a start line, then compares vdm_screenshot dot for
     dot with the picture vdm-display dumps when cpmemu quits
     (vdm-display draws 576 x 208; the screenshot doubles each scan to
     576 x 416).

    python tests\\vdm\\vdm_mcp.py

Needs the bridge's packages (pip install -r mcp-bridge\\requirements.txt).
Uses control port 13867 and display port 13868. Dev-only, not shipped.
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
import vdm_boot as vb                                     # noqa: E402
import vdm_picture as vp                                  # noqa: E402

bs = vb.bs
CTRL_PORT, DISP_PORT = 13867, 13868
vb.CTRL_PORT = CTRL_PORT
os.environ["CPMEMU_PORT"] = str(CTRL_PORT)
sys.path.insert(0, os.path.join(vp.REPO, "mcp-bridge", "src"))
import bridge                                             # noqa: E402

PROF = "_t_vdmmcp"
DUMP = os.path.join(vp.OUT, "vdm_mcp.bmp")
PNG_OUT = os.path.join(vp.OUT, "vdm_mcp.png")
PICTURE_PORT = 0x35                       # 3 rows of shade, start at line 5


def read_png(data):
    """RGB rows from a PNG with filter 0 only (what the bridge writes)."""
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


def check(fails, good, name, show=None):
    print(f"[vdm] {name:40s} {'PASS' if good else 'FAIL'}")
    if not good:
        fails.append(name)
        if show is not None:
            print(show)


def used(t):
    """Index of the last non-empty row of vdm_text's text."""
    rows = [i for i, l in enumerate(t["text"]) if l.strip()]
    return rows[-1] if rows else -1


async def command(cmd):
    """Type a CCP command and wait for the B> prompt on the last row used
    with the screen standing still. (Typing ahead would stop DIR.)"""
    rpc = bridge.client.rpc
    for k in cmd + "\r":
        await rpc("console.input", {"bytes": k.encode().hex()})
        await asyncio.sleep(0.05)
    last, end = None, time.time() + 20
    while time.time() < end:
        await asyncio.sleep(1.0)
        t = await bridge.vdm_text()
        if t == last and t["text"][used(t)].strip() == "B>":
            break
        last = t
    return t


async def with_bridge(fails):
    rpc = bridge.client.rpc
    await bridge.ensure_connected()

    # 1. CUTER at power-on.
    t = await bridge.vdm_text()
    check(fails, len(t["text"]) == 16 and t["video"] == "normal"
          and t["charset"] == "6574" and any(l.strip() == ">" for l in t["text"]),
          "vdm_text: CUTER's > prompt", t)

    # Boot CP/M: RESET + GO runs the Tarbell boot ROM.
    await rpc("monitor.break")
    await asyncio.sleep(0.5)
    for cmd in ("RESET", "GO"):
        await rpc("console.input", {"bytes": (cmd + "\r").encode().hex()})
        await asyncio.sleep(1.0)
    end = time.time() + 20
    while time.time() < end:
        t = await bridge.vdm_text()
        if any(l.strip() == "A>" for l in t["text"]):
            break
        await asyncio.sleep(0.5)
    for cmd in ("B:", "DIR", "DIR"):
        t = await command(cmd)
    text = t["text"]
    cmd_row = max(i for i, l in enumerate(text) if l.strip() == "B>DIR")
    listing = text[cmd_row + 1:used(t)]
    check(fails, t["start_line"] != 0, "two DIRs have scrolled the screen", t)
    check(fails, text[used(t)].strip() == "B>" and len(listing) == 7
          and all(l.startswith("B: ") for l in listing)
          and "PCL-DSII COM" in listing[-1],
          "vdm_text reads a scrolled screen in order", t)
    want = [(t["start_line"] + i) % 16 for i in range(16)]
    check(fails, t["memory_lines"] == want and t["shade_rows"] == 0,
          "vdm_text: memory_lines follow the start line", t)
    check(fails, any(r == used(t) for r, _ in t["marked"]),
          "vdm_text: CUTER's bit-7 cursor on the B> row", t)

    # 2. Save / restore. Stop the CPU so CP/M can't redraw from here on.
    await rpc("monitor.break")
    await asyncio.sleep(0.3)
    snap = os.path.join(vp.OUT, "vdm_mcp.snap")
    await rpc("emulator.save", {"path": snap})
    await rpc("memory.fill", {"start": 0xCC00, "end": 0xCFFF, "value": 0x58})
    await rpc("console.input", {"bytes": b"OU C8 F0\r".hex()})
    await asyncio.sleep(0.3)
    blank = await bridge.vdm_text()
    await rpc("emulator.restore", {"path": snap})
    back = await bridge.vdm_text()
    good = (blank["shade_rows"] == 15 and blank["text"][15] == "X" * 64
            and back["text"] == t["text"] and back["port_byte"] == t["port_byte"]
            and back["marked"] == t["marked"])
    check(fails, good, "save / restore", (blank, back))

    # 3. A picture to compare with vdm-display's.
    await rpc("memory.write", {"addr": 0xCC00, "bytes": vp.screen().hex()})
    await rpc("console.input", {"bytes": (b"OU C8 %02X\r" % PICTURE_PORT).hex()})
    await asyncio.sleep(1.5)                  # > the card's full-resend interval
    png = (await bridge.vdm_screenshot()).data
    open(PNG_OUT, "wb").write(png)
    t2 = await bridge.vdm_text()
    good = (t2["port_byte"] == "%02X" % PICTURE_PORT and t2["text"][:3] == [""] * 3
            and t2["text"][3].startswith("LINE 05") and t2["memory_lines"][:4] == [-1, -1, -1, 5]
            and [3, 8] in t2["marked"] and t2["memory_lines"][15] == 1)
    check(fails, good, "vdm_text: shade, start line, marked", t2)
    await rpc("console.input", {"bytes": b"QUIT\r".hex()})
    return png


def main():
    if not os.path.exists(vp.VDM_EXE):
        print("vdm-display not built: run vdm-display\\build.bat")
        return 1
    bs.stage_runtime()
    os.makedirs(vp.OUT, exist_ok=True)
    vb.write_prof(PROF, "altair-vdm",
                  f"VDM_PORT_TCP = {DISP_PORT}\nCUTS_SPEED = fast\n")
    prof = os.path.join(vb.PROF, PROF + ".cnf")
    if os.path.exists(DUMP):
        os.remove(DUMP)
    env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen")
    disp = subprocess.Popen([vp.VDM_EXE, str(DISP_PORT), "--dump", DUMP], env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 7
    emu = subprocess.Popen([bs.EXE, "--profile", PROF, "--no-autostart"],
                           cwd=bs.RT, creationflags=subprocess.CREATE_NEW_CONSOLE,
                           startupinfo=si)
    bs.PORT = CTRL_PORT
    c = bs.Ctl()
    fails = []
    try:
        if not c.connect(time.time() + 15):
            print("[vdm] control port never opened")
            return 1
        time.sleep(1.0)                       # CUTER draws its prompt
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
    bw, bh, ref = vp.read_bmp(DUMP)
    bad = -1
    if (w, h) == (576, 416) and (bw, bh) == (576, 208):
        bad = sum(1 for y in range(416) for x in range(576) if shot[y][x] != ref[y // 2][x])
    check(fails, bad == 0, "vdm_screenshot vs vdm-display",
          f"{w}x{h} vs {bw}x{bh}, {bad} dots differ")
    print(f"[vdm] {'all passed' if not fails else 'FAILED: ' + ', '.join(fails)}; "
          f"picture in {PNG_OUT}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
