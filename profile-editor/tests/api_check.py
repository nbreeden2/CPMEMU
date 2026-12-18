"""api_check.py - exercise every profile-editor endpoint (PROFILE_EDITOR.md 10).

Stages a throw-away runtime in tests\\rt (cpmemu.exe, the profiles, the ROMs,
a few dummy disk images), starts profile-editor on port 13791 with
--no-browser, and checks:

  schema / profiles / profile    the line model and the INCLUDE graph
  validate                       dry-run of in-memory edits; files untouched
  save                           exact text of edited lines (value replaced in
                                 place, comment column kept, new keys in their
                                 card block / [SECTION], removals), mtime
                                 conflicts (409), errors block the save (422),
                                 edits to an INCLUDEd file land in that file
  new                            copy of a profile; name rules
  files / host / static          pickers, host devices, the embedded UI
  security                       foreign Host / Origin (403), non-JSON POST (415)

    python profile-editor\\tests\\api_check.py

Needs cpmemu\\build\\cpmemu.exe and profile-editor\\build\\profile-editor.exe.
Exit 0 = all checks pass. Dev-only tool.
"""
import http.client
import json
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
PE = os.path.normpath(os.path.join(HERE, ".."))
REPO = os.path.normpath(os.path.join(PE, ".."))
EXE = ".exe" if os.name == "nt" else ""     # program names in #> lines
EDITOR = os.path.join(PE, "build", "profile-editor" + EXE)
CPMEMU = os.path.join(REPO, "cpmemu", "build", "cpmemu" + EXE)
RT = os.path.join(HERE, "rt")
PROF = os.path.join(RT, "profiles")
PORT = 13791

fails = []


def check(cond, what):
    print(f"  {'ok  ' if cond else 'FAIL'} {what}")
    if not cond:
        fails.append(what)


def stage():
    # Empty rt\ rather than delete it: a shell parked in the folder would
    # make deleting the folder itself fail on Windows.
    os.makedirs(RT, exist_ok=True)
    for entry in os.listdir(RT):
        path = os.path.join(RT, entry)
        if os.path.isdir(path):
            shutil.rmtree(path)
        else:
            os.remove(path)
    shutil.copy2(CPMEMU, os.path.join(RT, "cpmemu" + EXE))
    shutil.copytree(os.path.join(REPO, "cpmemu", "profiles"), PROF)
    shutil.copytree(os.path.join(REPO, "cpmemu", "build", "rom"), os.path.join(RT, "rom"))
    d = os.path.join(RT, "disks")
    os.makedirs(os.path.join(d, "CFDC"))
    os.makedirs(os.path.join(d, "FIF", "hd-A.unpacked", "0"))
    with open(os.path.join(d, "CFDC", "test.dsk"), "wb") as f:
        f.write(b"\xE5" * 256256)
    with open(os.path.join(d, "FIF", "diskmap.json"), "w") as f:
        f.write("{}")
    with open(os.path.join(d, "FIF", "hd-A.unpacked", "0", "inside.dsk"), "wb") as f:
        f.write(b"x")
    os.makedirs(os.path.join(RT, "carts", "testcart"))


def req(method, path, body=None, headers=None, raw=None):
    h = {"Host": f"127.0.0.1:{PORT}"}
    if body is not None:
        h["Content-Type"] = "application/json"
    h.update(headers or {})
    c = http.client.HTTPConnection("127.0.0.1", PORT, timeout=60)
    data = raw if raw is not None else (json.dumps(body) if body is not None else None)
    c.request(method, path, body=data, headers=h)
    r = c.getresponse()
    text = r.read().decode("utf-8", "replace")
    c.close()
    try:
        return r.status, json.loads(text)
    except ValueError:
        return r.status, text


def read(name):
    with open(os.path.join(PROF, name), "rb") as f:
        return f.read()


def lines(name):
    return read(name).decode("latin-1").splitlines()


def mtimes(profile):
    _, d = req("GET", f"/api/profile?name={profile}")
    return {f["file"]: f["mtime"] for f in d["profile"]["files"]}


def main():
    for exe in (EDITOR, CPMEMU):
        if not os.path.exists(exe):
            print(f"[api] missing {exe} - build it first")
            return 2
    stage()
    p = subprocess.Popen([EDITOR, "--cpmemu", os.path.join(RT, "cpmemu" + EXE),
                          "--port", str(PORT), "--no-browser"],
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        for _ in range(50):
            try:
                req("GET", "/api/host")
                break
            except OSError:
                time.sleep(0.2)
        run()
    finally:
        p.kill()
        p.wait()
    left = [f for f in os.listdir(PROF) if f.startswith(".~pe") or ".~pe" in f]
    check(not left, f"no temp files left in profiles\\ ({left})")
    print(f"[api] {'PASS' if not fails else 'FAIL'} ({len(fails)} failed check(s))")
    return 1 if fails else 0


def run():
    print("[api] schema, profiles, profile")
    s, d = req("GET", "/api/schema")
    check(s == 200 and any(c["id"] == "SIO2" for c in d["cards"]), "schema has the SIO2 card")
    s, d = req("GET", "/api/profiles")
    names = {x["name"]: x for x in d["profiles"]}
    check({"quiet", "default", "cromemco"} <= set(names), "profiles lists quiet/default/cromemco")
    check("cromemco.cnf" in names["CFDC.disks"]["included_by"],
          "CFDC.disks.cnf is included_by cromemco.cnf")
    s, d = req("GET", "/api/profile?name=quiet")
    keys = {k["key"]: k for k in d["profile"]["keys"]}
    check(keys.get("SIO2_CHA", {}).get("value") == "cmd", "[SIO2] CHA = cmd resolves to SIO2_CHA")
    line = next(l for l in d["profile"]["files"][0]["lines"] if l.get("key") == "SIO2")
    check(line["value"] == "on" and line["comment"].startswith("# ports 02-05"),
          "key line carries value and inline comment")
    s, d = req("GET", "/api/profile?name=cromemco")
    check([f["file"] for f in d["profile"]["files"]] == ["cromemco.cnf", "CFDC.disks.cnf"],
          "cromemco loads its INCLUDE")
    s, d = req("GET", "/api/profile?name=..%5Cquiet")
    check(s == 400, "profile name with a path is refused")

    print("[api] validate")
    before = read("quiet.cnf")
    s, d = req("POST", "/api/validate", {"name": "quiet", "edits": []})
    check(s == 200 and d["exit_code"] == 0 and d["changed"] == [], "quiet validates clean")
    s, d = req("POST", "/api/validate", {"name": "quiet", "edits": [
        {"op": "set", "key": "D7A", "value": "on"}]})
    check(any(c["card"] == "D7A" for c in d["dryrun"]["cards"]), "edit D7A=on shows the card")
    check(d["changed"] == ["quiet.cnf"] and read("quiet.cnf") == before,
          "validate leaves the file untouched")
    s, d = req("POST", "/api/validate", {"name": "quiet", "edits": [
        {"op": "set", "key": "SIO2B_BASE", "value": "21"}]})
    err = d["dryrun"]["errors"][0] if d["dryrun"]["errors"] else {}
    check(d["exit_code"] == 2 and err.get("file", "").endswith(os.sep + "quiet.cnf") and
          ".~pe" not in json.dumps(d), "bad base: exit 2, error names quiet.cnf (no temp name)")
    s, d = req("POST", "/api/validate", {"name": "quiet", "edits": [
        {"op": "set", "key": "ROM", "value": "x # y"}]})
    check(s == 400, "a value that would become a comment is refused")

    print("[api] new")
    s, d = req("POST", "/api/new", {"name": "pe_test", "from": "quiet"})
    check(s == 200 and read("pe_test.cnf") == read("quiet.cnf"), "new copies quiet byte for byte")
    s, d = req("POST", "/api/new", {"name": "pe_test", "from": "quiet"})
    check(s == 409, "new refuses an existing name")
    s, d = req("POST", "/api/new", {"name": "CON", "from": "quiet"})
    check(s == 400, "new refuses a reserved name")

    print("[api] save")
    edits = [
        {"op": "set", "key": "FIF", "value": "fdcserver"},        # in place, comment kept
        {"op": "set", "key": "D7A", "value": "on"},               # new card line, flat area
        {"op": "set", "key": "SIO2_CHA_BAUD", "value": "19200"},  # inside [SIO2]
        {"op": "set", "key": "SIO2_CHB", "value": "file:x.txt"},  # new, into [SIO2]
        {"op": "set", "key": "CPU", "value": "8080"},             # new, flat area
        {"op": "remove", "key": "CPU_SPEED"},
    ]
    s, d = req("POST", "/api/save", {"name": "pe_test", "mtimes": mtimes("pe_test"),
                                     "edits": edits})
    check(s == 200 and d["saved"] == ["pe_test.cnf"], f"save succeeds ({s})")
    L = lines("pe_test.cnf")
    q = lines("quiet.cnf")
    fif = [l for l in L if l.startswith("FIF ")]
    check(fif == ["FIF     = fdcserver # port FD         - IMSAI FIF disk (internal | fdcserver | off)"],
          f"FIF value replaced, comment kept ({fif})")
    d7a = [l for l in L if l.startswith("D7A ")]
    check(d7a == ["D7A     = on"] and L.index(d7a[0]) < L.index("[SIO2]"),
          f"D7A = on added, aligned, in the flat part ({d7a})")
    i = L.index("[SIO2]")
    check(L[i + 1:i + 4] == ["CHA      = cmd", "CHA_BAUD = 19200", "CHB      = file:x.txt"],
          "SIO2 section: CHA_BAUD changed, CHB added aligned after it")
    check(not any(l.startswith("CPU_SPEED") for l in L), "CPU_SPEED removed")
    cpu = [l for l in L if l.startswith("CPU ")]
    check(cpu and L.index(cpu[0]) < L.index("# Console: SIO-2 card 1, channel A on the cpmemu window."),
          "new CPU key goes in the flat part, above the [SIO2] block's comment")
    check(L[L.index(d7a[0]) + 1].startswith(f"#> d7a-player{EXE} "),
          f"#> command line written under D7A = on ({L[L.index(d7a[0]) + 1]})")
    check(len(L) == len(q) + 3, "one line removed, three added, plus the #> line")
    raw = read("pe_test.cnf")
    check((b"\r\n" in raw) == (b"\r\n" in read("quiet.cnf")), "new lines use the file's line ending")
    s, d = req("POST", "/api/validate", {"name": "pe_test", "edits": []})
    check(d["exit_code"] == 0, "saved profile validates clean")

    s, d = req("POST", "/api/save", {"name": "pe_test", "mtimes": mtimes("pe_test"), "edits": []})
    check(s == 200 and d["saved"] == [] and read("pe_test.cnf") == raw,
          "save with no edits writes nothing")

    old = mtimes("pe_test")
    time.sleep(0.05)
    with open(os.path.join(PROF, "pe_test.cnf"), "ab") as f:
        f.write(b"# changed underneath\r\n")
    s, d = req("POST", "/api/save", {"name": "pe_test", "mtimes": old, "edits": [
        {"op": "set", "key": "APU", "value": "on"}]})
    check(s == 409 and d.get("conflicts") == ["pe_test.cnf"], "file changed on disk: 409 conflict")

    raw = read("pe_test.cnf")
    s, d = req("POST", "/api/save", {"name": "pe_test", "mtimes": mtimes("pe_test"), "edits": [
        {"op": "set", "key": "SIO2B_BASE", "value": "21"}]})
    check(s == 422 and read("pe_test.cnf") == raw, "a profile with errors is not saved (422)")

    req("POST", "/api/new", {"name": "pe_cro", "from": "cromemco"})
    s, d = req("POST", "/api/save", {"name": "pe_cro", "mtimes": mtimes("pe_cro"), "edits": [
        {"op": "set", "key": "CFDC_DRIVE_B", "value": "test.dsk"}]})
    check(s == 200 and d["saved"] == ["CFDC.disks.cnf"], "a key from an INCLUDE is saved in that file")

    print("[api] companions (COMPANIONS.md section 9)")
    req("POST", "/api/new", {"name": "pe_comp", "from": "quiet"})
    before = lines("pe_comp.cnf")
    s, d = req("POST", "/api/validate", {"name": "pe_comp"})
    check(s == 200 and d["changed"] == [], "validate with no edits adds no #> lines")
    s, d = req("POST", "/api/save", {"name": "pe_comp", "mtimes": mtimes("pe_comp"), "edits": [
        {"op": "set", "key": "DAZZLER", "value": "on"},
        {"op": "set", "key": "DAZZLER_DISPLAY", "value": "127.0.0.1:13750"},
        {"op": "set", "key": "SOUND", "value": "on"},
        {"op": "set", "key": "SOUND_CART", "value": "../carts/testcart"},
        {"op": "set", "key": "SIO2_CHB", "value": "tcp-listen:13770"},
        {"op": "set", "key": "SIO2_CHB_DEVICE", "value": "tek"}]})
    L = lines("pe_comp.cnf")
    check(s == 200, f"save with companions ({s})")
    di = next((i for i, l in enumerate(L) if l.startswith("DAZZLER ")), -1)
    check(di >= 0 and L[di + 1] == f"#> dazzler-display{EXE} 13750",
          f"#> dazzler-display line under DAZZLER = on ({L[di + 1] if di >= 0 else None})")
    so = next((i for i, l in enumerate(L) if l.startswith("SOUND ")), -1)
    check(so >= 0 and L[so + 1].startswith(f"#> sound-player{EXE} --cart ") and
          L[so + 1].endswith("--port 13751 --exit-on-disconnect"),
          f"#> sound-player line under SOUND = on ({L[so + 1] if so >= 0 else None})")
    si = next((i for i, l in enumerate(L) if l.startswith("SIO2 ")), -1)
    check(si >= 0 and L[si + 1] == f"#> tek-display{EXE} --connect 13770",
          "#> tek-display line under SIO2 = on (CHB_DEVICE = tek)")
    check(sum(l.startswith("#>") for l in L) == 3, "exactly three #> lines")
    check([l for l in L if l.startswith("#") and not l.startswith("#>")] ==
          [l for l in before if l.startswith("#")], "ordinary # comments untouched")
    s, d = req("POST", "/api/validate", {"name": "pe_comp"})
    check(not any("#>" in w["message"] for w in d["dryrun"]["warnings"]),
          "the saved #> lines match: no warning")
    comp = {c["id"]: c for c in d["dryrun"]["companions"]}
    check(comp.get("DAZZLER", {}).get("command") == f"dazzler-display{EXE} 13750",
          "dry-run lists the dazzler-display command")

    s, d = req("POST", "/api/save", {"name": "pe_comp", "mtimes": mtimes("pe_comp"), "edits": [
        {"op": "set", "key": "DAZZLER_DISPLAY", "value": "127.0.0.1:13760"}]})
    L = lines("pe_comp.cnf")
    check(s == 200 and f"#> dazzler-display{EXE} 13760" in L and
          f"#> dazzler-display{EXE} 13750" not in L, "a changed port rewrites its #> line")
    s, d = req("POST", "/api/save", {"name": "pe_comp", "mtimes": mtimes("pe_comp"), "edits": [
        {"op": "remove", "key": "DAZZLER"}]})
    L = lines("pe_comp.cnf")
    check(s == 200 and not any(l.startswith("#> dazzler") for l in L),
          "removing the card removes its #> line")

    raw = read("pe_comp.cnf").replace((f"#> tek-display{EXE} --connect 13770").encode(),
                                      (f"#> tek-display{EXE} --connect 9999").encode())
    with open(os.path.join(PROF, "pe_comp.cnf"), "wb") as f:
        f.write(raw)
    s, d = req("POST", "/api/validate", {"name": "pe_comp"})
    stale = [w for w in d["dryrun"]["warnings"] if "out of date" in w["message"]]
    tl = lines("pe_comp.cnf").index(f"#> tek-display{EXE} --connect 9999") + 1
    check(len(stale) == 1 and stale[0]["line"] == tl and "--connect 13770" in stale[0]["message"],
          f"--dry-run warns about a hand-edited #> line, at its line ({stale})")
    s, d = req("POST", "/api/save", {"name": "pe_comp", "mtimes": mtimes("pe_comp"), "edits": [
        {"op": "set", "key": "SIO2_CHB_BAUD", "value": "1200"}]})
    check(s == 200 and f"#> tek-display{EXE} --connect 13770" in lines("pe_comp.cnf"),
          "the next save fixes it")
    s, d = req("GET", "/api/files?kind=cart")
    check([f["path"] for f in d["files"]] == [os.path.join("..", "carts", "testcart")], "cartridge picker lists carts\\")

    print("[api] files, host, static")
    s, d = req("GET", "/api/files?kind=rom")
    memon = [f for f in d["files"] if f["path"].endswith("memon80.hex")]
    check(memon and memon[0]["first"] == "F800", "ROM picker: memon80.hex loads at F800")
    s, d = req("GET", "/api/files?kind=disk")
    paths = [f["path"] for f in d["files"]]
    check(os.path.join("..", "disks", "CFDC", "test.dsk") in paths and not any("unpacked" in x for x in paths),
          "disk picker finds images, skips .unpacked trees")
    check([f["format"] for f in d["files"] if f["path"].endswith("test.dsk")] ==
          ["8in single density (77 x 26 x 128)"], "disk format from its size")
    s, d = req("GET", "/api/files?kind=diskmap")
    check([f["path"] for f in d["files"]] == [os.path.join("..", "disks", "FIF", "diskmap.json")], "diskmap picker")
    s, d = req("GET", "/api/host")
    check(s == 200 and "com_ports" in d and "midi_out" in d, "host lists COM ports and MIDI outs")
    s, d = req("GET", "/")
    check(s == 200 and "<title>Profile Editor</title>" in d, "embedded UI served at /")

    print("[api] security")
    s, _ = req("GET", "/api/profiles", headers={"Host": "evil.example:13791"})
    check(s == 403, "foreign Host header: 403")
    s, _ = req("POST", "/api/validate", {"name": "quiet"},
               headers={"Origin": "http://evil.example"})
    check(s == 403, "foreign Origin: 403")
    s, _ = req("POST", "/api/validate", raw='{"name":"quiet"}',
               headers={"Content-Type": "text/plain"})
    check(s == 415, "non-JSON POST: 415")


if __name__ == "__main__":
    sys.exit(main())
