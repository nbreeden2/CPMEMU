"""cuts_tape.py - the CUTS cassette card (VDM1_CARD.md section 5, phase 5).

Runs the altair-vdm profile (CUTER-VDM in ROM, CUTS at 06/07) with its
tapes in tests\\vdm\\out\\tapes, and drives CUTER at the console, which
types into the VDM keyboard. Tapes are made and wound through the control
port's tape.* methods; MON> TAPE is checked too.

  1200 bps, real speed: SAVE a block through CUTER onto a new tape, GET
      it back into cleared memory and compare. The tape written on exit
      is a Solace .SVT file (SVT1, B 1200, D lines) that loads again,
      and CUTER's CAT lists it.
  300 bps (SET TAPE 1): the same.
  The wrong speed: the 300 bps tape read at 1200 finds nothing; Ctrl-@
      stops CUTER and the motor.
  Fast (CUTS_SPEED = fast): a 4K block, saved and read back.
  An .SVT made by hand: an H line and an F line naming an Intel .HEX
      file, read with GET.
  The recorder: NEW refuses a file that exists, LOAD a missing one,
      RECORD a READONLY tape; RESET stops the motor; a snapshot keeps
      the tape and its position.

    python tests\\vdm\\cuts_tape.py

Exit 0 = all pass. Uses control port 13866. Dev-only, not shipped.
"""
import os
import re
import shutil
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "boot"))
import boot_smoke as bs                                   # noqa: E402
import vdm_boot as vb                                     # noqa: E402

vb.CTRL_PORT = 13866
TAPES = os.path.join(HERE, "out", "tapes")
SNAP = os.path.join(HERE, "out", "cuts_snap")

fails = []


def check(cond, what):
    print(("PASS " if cond else "FAIL ") + what)
    if not cond:
        fails.append(what)


def boot(extra=""):
    vb.write_prof("_t_cuts", "altair-vdm", "CUTS_TAPES = %s\n" % TAPES + extra)
    emu, c = vb.start("_t_cuts")
    vb.wait_screen(c, r">", 5)
    return emu, c


def unit1(c):
    return c.rpc("tape.state", {})["units"][0]


def wait_motor(c, on, secs):
    end = time.time() + secs
    while time.time() < end:
        if unit1(c)["motor"] == on:
            return True
        time.sleep(0.2)
    return False


def cuter(c, line, secs):
    """Type a CUTER tape command; wait for the motor to start and stop."""
    vb.type_keys(c, line + "\r")
    started = wait_motor(c, True, 10)
    return started and wait_motor(c, False, secs)


def save_get(c, name, data, secs):
    """SAVE data from 1000 onto unit 1 (REC), rewind, clear, GET it back."""
    c.rpc("memory.write", {"addr": 0x1000, "bytes": data.hex()})
    c.rpc("tape.record", {"unit": 1})
    t0 = time.time()
    saved = cuter(c, "SAVE %s 1000 %04X" % (name, 0x1000 + len(data) - 1), secs)
    t_save = time.time() - t0
    c.rpc("tape.play", {"unit": 1})
    c.rpc("tape.rewind", {"unit": 1})
    c.rpc("memory.write", {"addr": 0x1000, "bytes": "00" * len(data)})
    t0 = time.time()
    got_ok = cuter(c, "GET %s" % name, secs)
    t_get = time.time() - t0
    got = bytes.fromhex(c.rpc("memory.read", {"addr": 0x1000, "len": len(data)})["bytes"])
    return saved, got_ok, got == data, t_save, t_get


def pattern(n, k):
    return bytes((i * k + 3) & 0xFF for i in range(n))


def case_1200():
    emu, c = boot()
    try:
        c.rpc("tape.new", {"unit": 1, "file": "t1200"})
        data = pattern(300, 7)
        saved, got_ok, same, ts, tg = save_get(c, "TEST", data, 60)
        print("   SAVE %.1f s, GET %.1f s" % (ts, tg))
        check(saved and got_ok, "1200: SAVE and GET run the tape and stop it")
        check(same, "1200: GET reads back the 300 bytes SAVE wrote")
        check(ts > 5.0, "1200: real speed - 370 bytes plus CUTER's start delay take over 5 s")
        check("ERROR" not in vb.screen(c), "1200: no ERROR on the screen")
        st = unit1(c)
        # CUTER times its carrier lead-in with a CPU loop: about 5 s at
        # altair-vdm's 4 MHz (7 s at 2 MHz).
        check(st["changed"] and st["length"] > 4.0, "1200: the tape is changed and about 5 s long")
        t = vb.mon(c, "TAPE")
        check("unit 1: t1200" in t and "PLAY" in t and "changed" in t,
              "MON> TAPE shows the tape, PLAY and changed")
    finally:
        vb.stop(emu, c)
    txt = open(os.path.join(TAPES, "t1200.svt")).read()
    check(txt.startswith("SVT1") and "B 1200" in txt and re.search(r"^D [0-9A-F]+", txt, re.M),
          "1200: written back at exit as a Solace .SVT (SVT1, B 1200, D lines)")
    emu, c = boot("CUTS_TAPE1 = t1200\nCUTS_SPEED = fast\n")
    try:
        st = unit1(c)
        check(st["file"] == "t1200" and not st["changed"], "CUTS_TAPE1 loads the tape at start")
        vb.type_keys(c, "CAT\r")
        s = vb.wait_screen(c, r"TEST\s+1000 012C", 15)
        check(re.search(r"TEST\s+1000 012C", s) is not None,
              "CAT lists the file from the written-back tape")
        c.send("\x00")
        check(wait_motor(c, False, 5), "Ctrl-@ stops CAT and the motor")
    finally:
        vb.stop(emu, c)


def case_300():
    emu, c = boot()
    try:
        c.rpc("tape.new", {"unit": 1, "file": "t300"})
        vb.type_keys(c, "SET TAPE 1\r")
        time.sleep(0.5)
        data = pattern(120, 13)
        saved, got_ok, same, ts, tg = save_get(c, "SLOW", data, 90)
        print("   SAVE %.1f s, GET %.1f s" % (ts, tg))
        check(saved and got_ok and same, "300: SAVE and GET at 300 bps read back the bytes")
        # CUTER writes 00 to the latch as it stops the tape, so the speed
        # bit shows 300 only while a tape runs: look during a CAT.
        c.rpc("tape.rewind", {"unit": 1})
        vb.type_keys(c, "CAT\r")
        wait_motor(c, True, 10)
        check(c.rpc("tape.state", {})["speed"] == 300, "300: the latch says 300 bps while CAT runs")
        c.send("\x00")
        wait_motor(c, False, 5)
        check(ts > 9.0, "300: four times slower - 190 bytes take over 9 s")
        # The same tape read at 1200: nothing CUTER can use.
        c.rpc("tape.rewind", {"unit": 1})
        c.rpc("memory.write", {"addr": 0x1000, "bytes": "00" * len(data)})
        vb.type_keys(c, "SET TAPE 0\r")
        time.sleep(0.5)
        vb.type_keys(c, "GET SLOW\r")
        wait_motor(c, True, 10)
        time.sleep(12)
        got = bytes.fromhex(c.rpc("memory.read", {"addr": 0x1000, "len": len(data)})["bytes"])
        check(got == bytes(len(data)) and unit1(c)["motor"],
              "wrong speed: a 300 bps tape read at 1200 loads nothing (CUTER still looking)")
        c.send("\x00")
        check(wait_motor(c, False, 5), "wrong speed: Ctrl-@ stops the search")
    finally:
        vb.stop(emu, c)
    txt = open(os.path.join(TAPES, "t300.svt")).read()
    check("B 300" in txt, "300: the .SVT says B 300")


def case_fast():
    emu, c = boot("CUTS_SPEED = fast\n")
    try:
        c.rpc("tape.new", {"unit": 1, "file": "tfast"})
        data = pattern(4096, 5)
        saved, got_ok, same, ts, tg = save_get(c, "BIG", data, 60)
        print("   SAVE %.1f s, GET %.1f s" % (ts, tg))
        check(saved and got_ok and same, "fast: a 4K block SAVEd and read back")
        check(tg < 12, "fast: GET of 4K takes seconds, not the 40 s of real speed")
        # A second file after the first: the tape goes on where BIG ended.
        c.rpc("tape.pos", {"unit": 1, "secs": unit1(c)["length"]})
        c.rpc("tape.record", {"unit": 1})
        cuter(c, "SAVE TWO 1000 10FF", 30)
        c.rpc("tape.play", {"unit": 1})
        c.rpc("tape.rewind", {"unit": 1})
        vb.type_keys(c, "CAT\r")
        s = vb.wait_screen(c, r"TWO\s+1000 0100", 20)
        c.send("\x00")
        wait_motor(c, False, 5)
        check(re.search(r"BIG\s+1000 1000", s) and re.search(r"TWO\s+1000 0100", s),
              "fast: a second SAVE after the first - CAT lists BIG and TWO")
        # Record over the start: ONE replaces the start of BIG; TWO stays.
        c.rpc("tape.rewind", {"unit": 1})
        c.rpc("tape.record", {"unit": 1})
        cuter(c, "SAVE ONE 1000 100F", 30)
        c.rpc("tape.play", {"unit": 1})
        c.rpc("tape.rewind", {"unit": 1})
        # Blank the screen so only the new CAT shows (CUTER keeps its cursor).
        c.rpc("memory.write", {"addr": 0xCC00, "bytes": "20" * 1024})
        vb.type_keys(c, "CAT\r")
        s = vb.wait_screen(c, r"TWO\s+1000 0100", 20)
        c.send("\x00")
        wait_motor(c, False, 5)
        check("ONE" in s and "TWO" in s and "BIG" not in s,
              "fast: recording over the start replaces BIG with ONE and keeps TWO")
    finally:
        vb.stop(emu, c)


def case_hand_made():
    with open(os.path.join(TAPES, "hext.hex"), "w") as f:
        data = pattern(64, 11)
        for off in range(0, 64, 16):
            rec = bytes([16, 0x20, off, 0]) + data[off:off + 16]
            f.write(":" + rec.hex().upper() + "%02X\n" % ((-sum(rec)) & 0xFF))
        f.write(":00000001FF\n")
    with open(os.path.join(TAPES, "hand.svt"), "w") as f:
        f.write("SVT1: Solace Virtual Tape Format 1\nL made by cuts_tape.py\n"
                "B 1200\nC 35\nH HEXT 50 0040 2000 2000\nF hext.hex\nC 10\n")
    emu, c = boot("CUTS_SPEED = fast\n")
    try:
        c.rpc("tape.load", {"unit": 1, "file": "hand"})
        ok = cuter(c, "GET HEXT", 30)
        got = bytes.fromhex(c.rpc("memory.read", {"addr": 0x2000, "len": 64})["bytes"])
        check(ok and got == data, "hand-made .SVT: H + F (Intel .HEX) loads at 2000 with GET")
    finally:
        vb.stop(emu, c)


def case_recorder():
    with open(os.path.join(TAPES, "prot.svt"), "w") as f:
        f.write("SVT1\nREADONLY\nB 1200\nC 10\n")
    emu, c = boot()
    try:
        t = vb.mon(c, "TAPE 1 NEW t1200")
        check("failed" in t and "exists" in t, "NEW refuses a file that exists")
        t = bs.mon_cmd(c, "TAPE 1 LOAD nosuch")
        check("failed" in t and "cannot open" in t, "LOAD refuses a missing tape")
        t = bs.mon_cmd(c, "TAPE 1 LOAD prot")
        check("write-protected" in t, "a READONLY tape shows write-protected")
        t = bs.mon_cmd(c, "TAPE 1 RECORD")
        check("failed" in t and "write-protected" in t, "RECORD refuses a READONLY tape")
        t = bs.mon_cmd(c, "TAPE 1 LOAD t1200")
        bs.mon_cmd(c, "TAPE 1 POS 4.5")
        c.send("GO\r")
        time.sleep(0.5)
        vb.type_keys(c, "CAT\r")
        check(wait_motor(c, True, 10), "CAT starts the motor")
        c.rpc("cpu.reset")
        time.sleep(0.3)
        check(not unit1(c)["motor"], "RESET stops the motor (power-on clear)")
        t = vb.mon(c, "TAPE 1 POS 5")
        check("5.0 s of" in t, "TAPE 1 POS 5 winds to 5.0 s")
        shutil.rmtree(SNAP, ignore_errors=True)
        os.makedirs(SNAP)
        c.rpc("emulator.save", {"path": SNAP})
        bs.mon_cmd(c, "TAPE 1 REWIND")
        bs.mon_cmd(c, "TAPE 2 LOAD t300")
        c.rpc("emulator.restore", {"path": SNAP})
        t = vb.mon(c, "TAPE")
        check("unit 1: t1200  5.0 s" in t and "unit 2: empty" in t,
              "a snapshot keeps the tape, its position and the empty unit 2")
        t = bs.mon_cmd(c, "TAPE 1 EJECT")
        check("unit 1: empty" in t, "TAPE 1 EJECT")
    finally:
        vb.stop(emu, c)


def main():
    bs.stage_runtime()
    shutil.rmtree(TAPES, ignore_errors=True)
    os.makedirs(TAPES)
    try:
        for case in (case_1200, case_300, case_fast, case_hand_made, case_recorder):
            print("--- " + case.__name__)
            case()
    finally:
        try:
            os.remove(os.path.join(vb.PROF, "_t_cuts.cnf"))
        except OSError:
            pass
    print("%d failure(s)" % len(fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
