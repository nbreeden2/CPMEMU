"""ui_check.py - drive the profile editor UI in headless Chrome.

Talks to Chrome over the DevTools protocol (a small stdlib WebSocket client,
no extra packages), against profile-editor on a scratch runtime (the same
tests\\rt that api_check.py stages). Checks the views and the lifecycle
(PROFILE_EDITOR.md 10.2-10.3):

  load       quiet opens, "Starts OK", the port map shows SIO2 + FIF
  toggle     fitting D7A puts it on the port map at 18-1F, counts 1 unsaved
  base       an impossible D7A_BASE (1C) is refused in the UI; 20 moves it
  problems   SIO2B on at block 00 -> error; "Use default" clears it
  source     unsaved edits are highlighted in the Source view
  save       writes the file (D7A = on, D7A_BASE next to it), Starts OK
  jump       clicking a line-tied problem opens that key's card panel
  new        New... creates a profile from default and opens it

Screenshots go to tests\\rt\\shots\\. Needs Chrome (or Edge).

    python profile-editor\\tests\\ui_check.py
"""
import base64
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import api_check as A  # noqa: E402

PORT = 13793
CDP = 9333
SHOTS = os.path.join(A.RT, "shots")
BROWSERS = [r"C:\Program Files\Google\Chrome\Application\chrome.exe",
            r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"]

fails = []


def check(cond, what):
    print(f"  {'ok  ' if cond else 'FAIL'} {what}")
    if not cond:
        fails.append(what)


class WS:
    """Just enough RFC 6455 for CDP: masked text frames out, frames in."""

    def __init__(self, url):
        rest = url.split("://", 1)[1]
        hostport, path = rest.split("/", 1)
        host, port = hostport.split(":")
        self.s = socket.create_connection((host, int(port)), timeout=30)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f"GET /{path} HTTP/1.1\r\nHost: {hostport}\r\nUpgrade: websocket\r\n"
                        f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                        "Sec-WebSocket-Version: 13\r\n\r\n").encode())
        resp = b""
        while b"\r\n\r\n" not in resp:
            resp += self.s.recv(4096)
        if b" 101 " not in resp.split(b"\r\n")[0]:
            raise RuntimeError(resp[:200])
        self.buf = resp.split(b"\r\n\r\n", 1)[1]

    def _read(self, n):
        while len(self.buf) < n:
            chunk = self.s.recv(65536)
            if not chunk:
                raise ConnectionError("websocket closed")
            self.buf += chunk
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def send(self, text):
        data = text.encode()
        hdr = bytearray([0x81])
        n = len(data)
        if n < 126:
            hdr.append(0x80 | n)
        elif n < 65536:
            hdr += bytes([0x80 | 126]) + struct.pack(">H", n)
        else:
            hdr += bytes([0x80 | 127]) + struct.pack(">Q", n)
        mask = os.urandom(4)
        self.s.sendall(bytes(hdr) + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def recv(self):
        msg = b""
        while True:
            b0, b1 = self._read(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._read(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._read(8))[0]
            payload = self._read(n)
            op = b0 & 0x0F
            if op == 0x9:                                   # ping
                continue
            msg += payload
            if b0 & 0x80:
                return msg.decode("utf-8", "replace")


class Page:
    def __init__(self, ws_url):
        self.ws = WS(ws_url)
        self.id = 0

    def call(self, method, **params):
        self.id += 1
        self.ws.send(json.dumps({"id": self.id, "method": method, "params": params}))
        while True:
            m = json.loads(self.ws.recv())
            if m.get("id") == self.id:
                if "error" in m:
                    raise RuntimeError(f"{method}: {m['error']}")
                return m.get("result", {})

    def js(self, expr):
        r = self.call("Runtime.evaluate", expression=expr, awaitPromise=True,
                      returnByValue=True)
        if "exceptionDetails" in r:
            raise RuntimeError(f"JS error: {r['exceptionDetails'].get('text')} in {expr[:80]}")
        return r["result"].get("value")

    def wait(self, expr, timeout=20):
        end = time.time() + timeout
        while time.time() < end:
            if self.js(expr):
                return True
            time.sleep(0.15)
        return False

    def idle(self):
        """Wait for the debounced validate to finish."""
        time.sleep(0.5)
        return self.wait("!S.validating && !!S.preview")

    def shot(self, name):
        os.makedirs(SHOTS, exist_ok=True)
        data = self.call("Page.captureScreenshot", format="png")["data"]
        path = os.path.join(SHOTS, name + ".png")
        with open(path, "wb") as f:
            f.write(base64.b64decode(data))
        return path


def slot_js(inst, inner):
    return f"document.querySelector('.slot[data-inst=\"{inst}\"]'){inner}"


def main():
    browser = next((b for b in BROWSERS if os.path.exists(b)), None)
    if not browser:
        print("[ui] no Chrome or Edge found")
        return 2
    A.stage()
    with open(os.path.join(A.PROF, "_ui_bad.cnf"), "w", newline="\r\n") as f:
        f.write("INCLUDE quiet.cnf\nD7A = on\nD7A_BASE = 1C\n")
    def start_editor():
        return subprocess.Popen([A.EDITOR, "--cpmemu", os.path.join(A.RT, "cpmemu.exe"),
                                 "--port", str(PORT), "--no-browser"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                env=dict(os.environ, CPMEMU_DOCS_NOOPEN="1"))  # Docs: no browser
    ed = start_editor()
    prof = os.path.join(A.RT, "chrome-profile")
    br = subprocess.Popen([browser, "--headless=new", "--disable-gpu", "--hide-scrollbars",
                           f"--remote-debugging-port={CDP}", "--remote-allow-origins=*",
                           f"--user-data-dir={prof}", "--window-size=1500,950", "about:blank"],
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        ws_url = None
        for _ in range(100):
            try:
                tabs = json.load(urllib.request.urlopen(f"http://127.0.0.1:{CDP}/json/list", timeout=2))
                ws_url = next(t["webSocketDebuggerUrl"] for t in tabs if t["type"] == "page")
                break
            except (OSError, StopIteration):
                time.sleep(0.2)
        page = Page(ws_url)
        page.call("Page.enable")
        page.call("Runtime.enable")
        run(page)
        ed = editor_gone(page, ed, start_editor)
    finally:
        br.kill()
        ed.kill()
        br.wait()
        ed.wait()
        shutil.rmtree(prof, ignore_errors=True)
    print(f"[ui] {'PASS' if not fails else 'FAIL'} ({len(fails)} failed check(s)); "
          f"screenshots in {SHOTS}")
    return 1 if fails else 0


def run(p):
    base = f"http://127.0.0.1:{PORT}/"
    print("[ui] load")
    p.call("Page.navigate", url=base + "#quiet")
    check(p.wait("typeof S !== 'undefined' && S.name === 'quiet'") and p.idle(), "quiet opens")
    check("Starts OK" in p.js("document.querySelector('#status').textContent"), "status: Starts OK")
    check(p.js("[...document.querySelectorAll('#tab-ports .grid .cell.impl')].map(c=>c.textContent)"
               ".join(',')") == "SIO2,SIO2,SIO2,SIO2,SIO2,FIF", "port map: SIO2 x5 + FIF")
    check(p.js("document.querySelectorAll('#tab-ports .grid .cell.dec').length") == 11,
          "port map: the rest of SIO2's block hatched as decoded")
    check(p.js("document.querySelector('#banner').hidden") is True, "no banner")
    p.shot("1-quiet")

    print("[ui] toggle")
    p.js(slot_js("D7A", ".querySelector('input[type=checkbox]').click()"))
    check(p.idle(), "validated after toggle")
    cells = p.js("[...document.querySelectorAll('#tab-ports .grid .cell.impl')].filter(c=>c.textContent==='D7A')"
                 ".length")
    check(cells == 8, f"D7A on the port map (8 ports, got {cells})")
    check("1 unsaved change" in p.js("document.querySelector('#status').textContent"),
          "1 unsaved change")
    check(p.js("document.querySelector('#btn-save').disabled") is False, "Save enabled")

    print("[ui] base")
    p.js(slot_js("D7A", ".click()"))
    check(p.wait("!!document.getElementById('key-D7A_BASE')"), "D7A card panel opens")
    opts = p.js("[...document.querySelectorAll('#key-D7A_BASE select option')].map(o=>o.value)")
    check("20" in opts and "1C" not in opts and len(opts) == 33,
          "D7A_BASE offers only 8-port blocks (00-F8): 1C is not offered")
    p.js("(()=>{const s=document.querySelector('#key-D7A_BASE select');s.value='20';"
         "s.dispatchEvent(new Event('change'));})()")
    p.idle()
    check(p.js("document.querySelector('.slot[data-inst=\"D7A\"] .sub').textContent").endswith("ports 20-27"),
          "backplane shows D7A at 20-27")
    check(p.js("S.preview.dryrun.cards.find(c=>c.instance==='D7A').ports") == "20-27",
          "dry run agrees: D7A at 20-27")

    print("[ui] problems")
    p.js(slot_js("SIO2B", ".querySelector('input[type=checkbox]').click()"))
    p.js(slot_js("SIO2B", ".click()"))
    p.wait("!!document.querySelector('#key-SIO2B_BASE select')")
    p.js("(()=>{const s=document.querySelector('#key-SIO2B_BASE select');s.value='00';"
         "s.dispatchEvent(new Event('change'));})()")
    p.idle()
    check("won't start" in p.js("document.querySelector('#status').textContent"),
          "SIO2B at block 00: status says it won't start")
    p.js("document.querySelector('[data-tab=problems]').click()")
    check("both at base 00" in p.js("document.querySelector('#tab-problems').textContent"),
          "Problems lists the clash")
    p.shot("2-problem")
    p.js("(()=>{const r=document.querySelector('#key-SIO2B_BASE');"
         "[...r.querySelectorAll('button')].find(b=>b.textContent==='Use default').click();})()")
    p.js(slot_js("SIO2B", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    check("Starts OK" in p.js("document.querySelector('#status').textContent") and
          p.js("[...S.edits.keys()].sort().join(',')") == "D7A,D7A_BASE",
          "Use default + switch off: back to just the D7A edits")

    print("[ui] source")
    p.js("document.querySelector('[data-tab=source]').click()")
    adds = p.js("[...document.querySelectorAll('#tab-source .src .add')].map(d=>d.lastChild.textContent)")
    check(any(a.startswith("D7A_BASE") for a in adds) and any(a.startswith("D7A ") for a in adds),
          "Source highlights the new D7A_BASE line and the changed D7A line")
    p.shot("3-source")

    print("[ui] save")
    p.js("document.querySelector('#btn-save').click()")
    check(p.wait("S.edits.size === 0 && !document.querySelector('#banner').hidden"), "saved")
    text = A.read("quiet.cnf").decode("latin-1").splitlines()
    i = next((n for n, l in enumerate(text) if l.startswith("D7A ")), -1)
    check(i >= 0 and text[i] == "D7A     = on" and text[i + 1].startswith("#> d7a-player.exe ")
          and text[i + 2].startswith("D7A_BASE = 20") and text[i - 1].startswith("SIO2 "),
          "file: D7A = on added after the card lines, its #> command, then D7A_BASE = 20")
    check("Saved" in p.js("document.querySelector('#banner').textContent"), "banner: Saved")

    print("[ui] jump")
    p.call("Page.navigate", url=base + "#_ui_bad")
    p.wait("S.name === '_ui_bad'")
    p.idle()
    p.js("document.querySelector('[data-tab=problems]').click()")
    p.js("document.querySelector('#tab-problems li.jump').click()")
    check(p.wait("S.sel && S.sel.inst === 'D7A' && !!document.getElementById('key-D7A_BASE')"),
          "clicking the D7A_BASE problem opens the D7A card")

    print("[ui] new")
    p.js("document.querySelector('#btn-new').click()")
    p.js("(()=>{document.querySelector('#new-name').value='ui_made';"
         "document.querySelector('#form-new').requestSubmit("
         "document.querySelector('#form-new button[value=ok]'));})()")
    check(p.wait("S.name === 'ui_made'") and p.idle(), "New: ui_made opens")
    check(A.read("ui_made.cnf") == A.read("default.cnf"), "ui_made.cnf is a copy of default.cnf")
    check("Starts OK" in p.js("document.querySelector('#status').textContent"), "ui_made starts OK")
    p.js("document.querySelector('[data-tab=memory]').click()")
    p.shot("4-memory")
    check(p.js("(()=>{const b=document.querySelector('.mem-bar').getBoundingClientRect();"
               "const r=document.querySelector('.mem-seg.rom').getBoundingClientRect();"
               "return r.top - b.top < 25;})()"),
          "memory map: FFFF at the top (the F800 ROM band sits at the top of the bar)")
    check((p.js("document.querySelector('.mem-seg.rom').title") or "").lower().replace("\\", "/").endswith("/rom/memon80.hex"),
          "ROM band tooltip is the ROM image's path")
    check(p.js("document.querySelector('#card').textContent.includes('null')") is False,
          "no stray 'null' text in the card panel")

    print("[ui] switches (ui_made = a copy of default.cnf)")
    has_switch = lambda inst: p.js(slot_js(inst, ".querySelector('.switch') !== null"))  # noqa: E731
    check(all(has_switch(i) for i in ("FIF", "TUART0A", "TUART1A", "PTR300", "SIO88")),
          "FIF, TU-ARTs, PTR-300 and 88-2SIO all have a switch")
    p.js(slot_js("TUART0A", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    check(p.js("JSON.stringify([...S.edits.values()].map(e=>e.key+'='+e.value))") ==
          '["TUART0A=on","TUART0A_CHA=cmd"]', "TU-ART 0A on: writes TUART0A = on + TUART0A_CHA = cmd")
    check(p.js("S.preview.dryrun.cards.some(c=>c.instance==='TUART0A')"), "dry run fits TUART0A")
    p.js(slot_js("TUART0A", ".querySelector('input[type=checkbox]').click()"))
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()
    p.js(slot_js("PTR300", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    check(p.js("S.edits.get('PTR300_BACKEND')?.value") == "file:printer.txt",
          "PTR-300 on: starting value PTR300_BACKEND = file:printer.txt")
    check(p.js("S.preview.dryrun.cards.find(c=>c.instance==='PTR300')?.ports") == "F6",
          "dry run fits the PTR-300 at F6")
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()
    p.js(slot_js("SIO88", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    check(p.js("S.preview.dryrun.cards.find(c=>c.instance==='SIO88')?.ports") == "10-13",
          "88-2SIO switched on with no channel still answers 10-13")
    check(p.js("[...document.querySelectorAll('#tab-ports .grid .cell.impl')]"
               ".filter(c=>c.textContent==='SIO88').length") == 4, "... and shows on the port map")
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()
    p.js(slot_js("FIF", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    check(p.js("S.edits.get('FIF')?.op") == "remove", "FIF off removes the FIF line")
    check(p.js("S.preview.dryrun.exit_code") == 0 and
          not p.js("S.preview.dryrun.cards.some(c=>c.instance==='FIF')"),
          "no FIF line: starts fine, no disk controller")
    check(p.js(slot_js("DISKVIEW", ".querySelector('input[type=checkbox]').disabled")) is True
          and "no disk controller" in (p.js(slot_js("DISKVIEW", ".querySelector('.switch').title")) or ""),
          "no disk controller: the disk activity display can't be fitted, and says why")
    p.js(slot_js("FIF", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    check(p.js("S.edits.size") == 0, "FIF back on: internal again, nothing to save")
    check(p.js(slot_js("DISKVIEW", ".querySelector('input[type=checkbox]').disabled")) is False,
          "FIF = internal: the disk activity display can be fitted")
    # One switch on a card greyed (DISK_DISPLAY.md 10.1): FIF_TIMING needs
    # the disks inside cpmemu.
    p.js(slot_js("FIF", ".click()"))
    p.wait("!!document.getElementById('key-FIF_TIMING')")
    tbox = "document.querySelector('#key-FIF_TIMING input[type=checkbox]')"
    check(p.js(f"{tbox}.disabled") is False, "FIF = internal: FIF_TIMING can be switched on")
    p.js("setValue('FIF', 'fdcserver')")
    p.idle()
    p.wait(f"{tbox}?.disabled === true")
    check(p.js(f"{tbox}.disabled") is True and "fdcServer's own Timing switch" in
          (p.js("document.getElementById('key-FIF_TIMING').textContent") or ""),
          "FIF = fdcserver: FIF_TIMING greyed out, with the reason")
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()
    check(p.js("S.edits.size") == 0, "revert: FIF = internal again")
    p.js(slot_js("SIO2", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    p.js("document.querySelector('#btn-save').click()")
    p.wait("S.edits.size === 0")
    check(not any(l.startswith("SIO2 ") or l.startswith("SIO2=") for l in
                  A.read("ui_made.cnf").decode("latin-1").splitlines()),
          "switching SIO2 off and saving removes its line from the file")

    print("[ui] companions (COMPANIONS.md section 9)")
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()
    p.js(slot_js("DAZZLER", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    p.js(slot_js("DAZZLER", ".click()"))
    p.wait("!!document.getElementById('key-DAZZLER_AUTOSTART')")
    disp = "document.getElementById('key-DAZZLER_DISPLAY')"
    check("not set: the card has no display" in p.js(f"{disp}.textContent") and
          p.js(f"[...{disp}.querySelectorAll('button')].some(b => b.textContent === 'Use 127.0.0.1:13750')"),
          "no display set: DAZZLER_DISPLAY says not set and offers Use 127.0.0.1:13750")
    check(p.js(f"{disp}.querySelector('[aria-label=\"DAZZLER_DISPLAY port\"]').placeholder") == "13750",
          "DAZZLER_DISPLAY port hint is 13750")
    p.shot("5-companion-unset")
    auto = "document.querySelector('#key-DAZZLER_AUTOSTART input[type=checkbox]')"
    check(p.js(f"{auto}.disabled") is False and
          "also sets DAZZLER_DISPLAY = 127.0.0.1:13750" in
          p.js("document.getElementById('key-DAZZLER_AUTOSTART').textContent"),
          "no display set: Start automatically can be switched on, and says it sets DAZZLER_DISPLAY")
    row = "document.querySelector('#key-DAZZLER_AUTOSTART .switch-row')"
    lbl = p.js(f"{row}.querySelector('.switch-label').textContent")
    check(lbl == "Start dazzler-display.exe with cpmemu" and
          p.js(f"{row}.querySelector('.switch-state').textContent") == "off",
          f"switch reads: fixed label + state off ({lbl})")
    p.js(f"{auto}.click()")
    p.idle()
    p.wait("!!document.querySelector('#key-DAZZLER_AUTOSTART .switch-row')")
    check(p.js("S.edits.get('DAZZLER_DISPLAY')?.value") == "127.0.0.1:13750" and
          p.js("S.edits.get('DAZZLER_AUTOSTART')?.value") == "on",
          "switching it on sets DAZZLER_DISPLAY = 127.0.0.1:13750 too")
    check(p.js(f"{row}.querySelector('.switch-label').textContent") == lbl and
          p.js(f"{row}.querySelector('.switch-state').textContent") == "on",
          "switched on: same label, state on")
    check(p.wait("document.querySelector('#card .companion .comp-cmd')?.textContent === "
                 "'dazzler-display.exe 13750'"),
          "the card shows its companion's command")
    check(p.js("!!document.querySelector('#card .companion button')"), "... with a Copy button")
    check(p.js("document.querySelector('#key-DAZZLER .switch-label')?.textContent") == "Fit this card",
          "the fit switch reads: Fit this card")
    check(p.wait("document.querySelector('#card .companion').textContent.includes('cpmemu starts it')"),
          "switched on: the companion box says cpmemu starts it")
    p.shot("5-companion")
    p.js("setValue('DAZZLER_DISPLAY', undefined); setValue('DAZZLER_AUTOSTART', undefined); renderCard()")
    p.idle()
    p.js(f"[...{disp}.querySelectorAll('button')].find(b => b.textContent === 'Use 127.0.0.1:13750').click()")
    p.idle()
    check(p.js("S.edits.get('DAZZLER_DISPLAY')?.value") == "127.0.0.1:13750",
          "Use 127.0.0.1:13750 sets DAZZLER_DISPLAY")
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()
    p.js(slot_js("SDI", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    p.js(slot_js("SDI", ".click()"))
    p.wait("!!document.getElementById('key-SDI_AUTOSTART')")
    check("not set: the card has no display" in p.js("document.getElementById('key-SDI_HOST').textContent") and
          p.js("document.querySelector('#key-SDI_AUTOSTART input[type=checkbox]').disabled") is False,
          "SDI: SDI_HOST says not set, Start automatically can be switched on")
    p.js("document.querySelector('#key-SDI_AUTOSTART input[type=checkbox]').click()")
    p.idle()
    check(p.js("S.edits.get('SDI_HOST')?.value") == "127.0.0.1" and
          p.wait("document.querySelector('#card .companion .comp-cmd')?.textContent === 'sdi-display.exe 13752'"),
          "SDI: switching it on sets SDI_HOST = 127.0.0.1; companion command sdi-display.exe 13752")
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()
    p.js("select(S.cardById.get('FRONTPANEL'), 'FRONTPANEL')")
    p.wait("!!document.getElementById('key-FRONTPANEL_DISPLAY')")
    check(p.js("document.querySelector('[aria-label=\"FRONTPANEL_DISPLAY port\"]').placeholder") == "13785" and
          "not set" not in p.js("document.getElementById('key-FRONTPANEL_DISPLAY').textContent"),
          "FRONTPANEL_DISPLAY port hint shows its default 13785, and no not-set note")
    p.js(slot_js("SOUND", ".querySelector('input[type=checkbox]').click()"))
    p.idle()
    p.js(slot_js("SOUND", ".click()"))
    p.wait("!!document.querySelector('[aria-label=\"Pick a file for SOUND_CART\"]')")
    check(p.wait("[...document.querySelector('[aria-label=\"Pick a file for SOUND_CART\"]').options]"
                 ".some(o => o.value === '..\\\\carts\\\\testcart')"),
          "SOUND_CART has a cartridge picker listing carts\\")
    p.js("document.querySelector('#btn-revert').click()")
    p.idle()

    print("[ui] file pickers fill without a focus (cromemco: CFDC_DISKS_DIR in an INCLUDE)")
    p.call("Page.navigate", url=base + "#cromemco")
    p.wait("S.name === 'cromemco'")
    p.idle()
    p.js("select(S.cardById.get('CFDC'), 'CFDC')")
    pick = "document.querySelector('[aria-label=\"Pick a file for CFDC_DRIVE_{}\"]')"
    for d in "ABCD":
        check(p.wait(f"[...{pick.format(d)}.options].map(o => o.value).join('|') === '|test.dsk'"),
              f"CFDC_DRIVE_{d} picker lists test.dsk (only CFDC_DISKS_DIR's disks), no click needed")

    print("[ui] docs button")
    p.js("window.__docs = null; (() => { const f = window.fetch; window.fetch = (u, o) => f(u, o).then(r => {"
         " if (String(u).endsWith('/api/docs')) r.clone().json().then(d => { window.__docs = [r.status, d]; });"
         " return r; }); })()")
    p.js("document.querySelector('#btn-docs').click()")
    check(p.wait("window.__docs !== null", timeout=10), "Docs button asks the editor (POST /api/docs)")
    st, d = p.js("window.__docs") or [0, {}]
    check(st == 200 and (d.get("opened") or "").lower().endswith("index.html"),
          f"... which opens the docs index ({st} {d})")
    check(p.js("document.querySelector('#banner').hidden") is True or
          "Couldn't" not in p.js("document.querySelector('#banner').textContent"), "no error banner")

    print("[ui] dark mode")
    p.call("Emulation.setEmulatedMedia", features=[{"name": "prefers-color-scheme", "value": "dark"}])
    p.call("Page.navigate", url=base + "#GameNight")
    p.wait("S.name === 'GameNight'")
    p.idle()
    p.js("document.querySelector('[data-tab=ports]').click()")
    bg = p.js("getComputedStyle(document.body).backgroundColor")
    check(bg != "rgb(247, 246, 242)", f"dark palette applies ({bg})")
    p.shot("5-dark-gamenight")


def editor_gone(p, ed, start_editor):
    """The page notices profile-editor.exe stopping (GET /api/ping every 2 s):
    a tab with one history entry and no edits closes itself; one with
    unsaved edits shows the notice instead, and drops it when an editor
    comes back on the same port. Returns the (restarted) editor."""
    print("[ui] editor gone")
    base = f"http://127.0.0.1:{PORT}/"
    tid = p.call("Target.createTarget", url=base + "#quiet")["targetId"]
    tabs = lambda: [t["id"] for t in json.load(  # noqa: E731
        urllib.request.urlopen(f"http://127.0.0.1:{CDP}/json/list", timeout=2)) if t["type"] == "page"]
    time.sleep(2.5)                                    # let the new tab load and ping once
    check(tid in tabs(), "a second tab is open on the editor")
    p.js(slot_js("SIO2B", ".querySelector('input[type=checkbox]').click()"))
    check(p.wait("S.edits.size > 0"), "the main tab has an unsaved edit")
    ed.kill()
    ed.wait()
    t0 = time.time()
    closed = False
    while time.time() - t0 < 12:
        if tid not in tabs():
            closed = True
            break
        time.sleep(0.25)
    check(closed, f"editor stopped: the tab with no edits closed itself ({time.time() - t0:.1f} s)")
    check(p.wait("!document.querySelector('#gone').hidden", timeout=12) and
          "unsaved changes" in p.js("document.querySelector('#gone').textContent"),
          "the tab with unsaved edits stays open and says the editor has stopped")
    check(p.js("S.edits.size > 0") and p.js("document.body.classList.contains('gone')"),
          "... its edits are kept and Save / New / Revert go dead")
    p.shot("6-editor-gone")
    ed = start_editor()
    check(p.wait("document.querySelector('#gone').hidden", timeout=15) and
          not p.js("document.body.classList.contains('gone')"),
          "editor started again on the same port: the notice goes away")
    return ed


if __name__ == "__main__":
    sys.exit(main())
