"""docs_check.py - MON> DOCS and F1 (the HTML manual in the browser).

Runs cpmemu on a one-byte program (HLT at 0000, so it drops straight to
MON>) with an HTML docs folder beside it, pipes MON> commands in, and
checks what DOCS says it opens. CPMEMU_DOCS_NOOPEN keeps the browser shut.

  index     DOCS alone opens docs\\index.html
  command   DOCS BR -> MONITOR.html#...breakpoints; second names (RESTORE,
            NMI), "... and `LOG`", PORTS / BPIO / LOGIO / CLOCK
  document  DOCS SDI -> SDI_CARD.html; exact name beats prefix (SEDIT);
            ambiguous (S) lists the choices; unknown says so
  F1        "BR" then ESC O P runs DOCS BR; bare F1 runs DOCS
  arrows    an arrow key no longer types "[A" into the line

    python tests\\docs\\docs_check.py
Exit 0 = all checks pass. Regenerates ..\\docs-html with md2html.py first.
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
CPMEMU = os.path.abspath(os.path.join(HERE, "..", ".."))
REPO = os.path.dirname(CPMEMU)
EXE = os.path.join(CPMEMU, "build", "cpmemu.exe")
RT = os.path.join(HERE, "rt")

fails = 0


def check(cond, what):
    global fails
    print(("  ok   " if cond else "  FAIL ") + what)
    if not cond:
        fails += 1


def main():
    if not os.path.exists(EXE):
        print("docs_check: build cpmemu first")
        return 2
    subprocess.run([sys.executable, os.path.join(REPO, "packaging", "md2html.py")],
                   check=True, stdout=subprocess.DEVNULL)
    shutil.rmtree(RT, ignore_errors=True)
    os.makedirs(os.path.join(RT, "docs"))
    shutil.copy2(EXE, os.path.join(RT, "cpmemu.exe"))
    src = os.path.join(REPO, "docs-html")
    for n in ("index.html", "MONITOR.html", "GUIDE.html", "SDI_CARD.html",
              "SEDIT.html", "SOUND_CARD.html"):
        shutil.copy2(os.path.join(src, n), os.path.join(RT, "docs", n))
    with open(os.path.join(RT, "halt.hex"), "w") as f:
        f.write(":010000007689\n:00000001FF\n")              # HLT at 0000

    cmds = [b"DOCS\r", b"DOCS BR\r", b"do restore\r", b"DOCS NMI\r", b"DOCS LOG\r",
            b"DOCS PORTS\r", b"DOCS BPIO\r", b"DOCS LOGI\r", b"DOCS CL\r", b"DOCS SDI\r", b"DOCS SEDIT\r", b"DOCS S\r", b"DOCS ZZZ\r",
            b"BR\x1bOP", b"\x1bOP", b"\x1b[AEX 0000\r", b"Q\r"]
    env = dict(os.environ, CPMEMU_DOCS_NOOPEN="1")
    p = subprocess.run([os.path.join(RT, "cpmemu.exe"), "--no-config", "--rom", "halt.hex"],
                       cwd=RT, input=b"".join(cmds), capture_output=True, env=env, timeout=30)
    out = (p.stdout + p.stderr).decode("latin-1").replace("\r", "")
    with open(os.path.join(RT, "out.txt"), "w") as f:
        f.write(out)
    docs = os.path.join(RT, "docs")

    def opened(page, anchor=None):
        want = os.path.join(docs, page) + (f"#{anchor}" if anchor else "")
        return want.lower() in out.lower()

    print("[docs] MON> DOCS")
    check("MON>" in out, "cpmemu reached MON>")
    check("Opening the document index" in out and opened("index.html"), "DOCS alone: index.html")
    check(opened("MONITOR.html", "break--breakpoints"), "DOCS BR: MONITOR.html#break--breakpoints")
    check(opened("MONITOR.html", "save--restore--snapshot-cpu--ram-tofrom-a-folder"),
          "do restore (lower case, DO prefix): the SAVE / RESTORE section")
    check(opened("MONITOR.html", "irq--nmi--raise-an-interrupt"), "DOCS NMI: the IRQ / NMI section")
    check(opened("MONITOR.html", "background-messages-and-log"), "DOCS LOG: \"Background messages and LOG\"")
    for cmd, anchor in (("PORTS", "ports--which-ports-were-used-and-the-last-value"),
                        ("BPIO", "bpio--io-breakpoints"),
                        ("LOGI", "logio--log-a-ports-output-to-a-file"),
                        ("CL", "clock--cpu-clock-speed")):
        check(opened("MONITOR.html", anchor), f"DOCS {cmd}: MONITOR.html#{anchor}")
    check(opened("SDI_CARD.html"), "DOCS SDI: SDI_CARD.html")
    check(opened("SEDIT.html"), "DOCS SEDIT: SEDIT.html (exact name)")
    check("? S could be: SDI_CARD SEDIT SOUND_CARD" in out, "DOCS S: ambiguous, lists the choices")
    check("? no command or document called ZZZ" in out, "DOCS ZZZ: says so")
    print("[docs] F1")
    check(out.count(os.path.join(docs, "MONITOR.html#break--breakpoints").lower()) >= 2
          or out.lower().count("monitor.html#break--breakpoints") >= 2,
          "BR then F1: DOCS BR again")
    check(out.count("Opening the document index") >= 2, "F1 on an empty line: the index")
    check("[A" not in out and "MON> EX 0000\n0000: 76" in out,
          "an arrow key types nothing; EX 0000 after it still runs")
    print(f"[docs] {'PASS' if fails == 0 else 'FAIL'} ({fails} failed check(s)); output in {RT}\\out.txt")
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
