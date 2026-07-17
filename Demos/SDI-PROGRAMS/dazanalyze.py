#!/usr/bin/env python3
"""
Analyse how each program drives the Cromemco Dazzler, from its disassembly.

Dazzler control ports (write-only):
  0EH  control/address:  bit7 = display on/off, bits0-6 = base addr >> 9
  0FH  format:           bit5 = X4 (2K hi-res), bit4 = colour

Programs write these either as `OUT (0EH),A` or, on a Z80, `OUT (C),r`
(port in C).  A light register tracker recovers the value: it follows
`LD r,imm`, `LD r,r'`, `XOR A`/`SUB A`->0, and INC/DEC; anything else makes
the register 'unknown' (value computed at runtime).

Writes TECH.DOC into each program folder.  Run:  python dazanalyze.py
"""
import os, re, glob

def decode_fmt(v):
    if v is None:
        return "computed at runtime"
    x4, colour = bool(v & 0x20), bool(v & 0x10)
    if colour:
        res, cols = ("64x64" if x4 else "32x32"), "16 colours"
    else:
        res, cols = ("128x128" if x4 else "64x64"), "monochrome"
    return "%02XH: %s %s, %s buffer (%s)" % (
        v, res, cols, "2K" if x4 else "512-byte", "X4 hi-res" if x4 else "X1")

def decode_ctl(v):
    if v is None:
        return None, None, "computed at runtime"
    on, base = bool(v & 0x80), (v & 0x7F) << 9
    return on, base, "%02XH: display %s, base %04XH" % (
        v, "ON" if on else "OFF", base)

REG_SET = set('ABCDEHL')
def analyse(mac):
    ctl, fmt, other_out, in_ports = [], [], {}, set()
    reg = {r: None for r in REG_SET}
    def record(port, val):
        if port == 0x0E: ctl.append(val)
        elif port == 0x0F: fmt.append(val)
        else: other_out.setdefault(port, []).append(val)
    for raw in open(mac, encoding='latin-1').read().splitlines():
        s = raw.split(';')[0].strip()
        if not s:
            continue
        if s.endswith(':'):                      # label = basic-block boundary
            for r in REG_SET: reg[r] = None
            continue
        m = re.match(r'OUT\s+\(([0-9A-F]+)H\),A$', s)
        if m:
            record(int(m.group(1), 16), reg['A']); continue
        m = re.match(r'OUT\s+\(C\),([ABCDEHL])$', s)
        if m:
            if reg['C'] is not None:
                record(reg['C'], reg[m.group(1)])
            continue
        m = re.match(r'LD\s+([ABCDEHL]),([0-9A-F]+)H$', s)
        if m:
            reg[m.group(1)] = int(m.group(2), 16); continue
        m = re.match(r'LD\s+([ABCDEHL]),([ABCDEHL])$', s)
        if m:
            reg[m.group(1)] = reg[m.group(2)]; continue
        if s in ('XOR A', 'SUB A'):
            reg['A'] = 0; continue
        m = re.match(r'(INC|DEC)\s+([ABCDEHL])$', s)
        if m:
            r = m.group(2)
            reg[r] = None if reg[r] is None else \
                (reg[r] + (1 if m.group(1) == 'INC' else -1)) & 0xFF
            continue
        m = re.match(r'IN\s+A,\(([0-9A-F]+)H\)$', s)
        if m:
            in_ports.add(int(m.group(1), 16)); reg['A'] = None; continue
        m = re.match(r'IN\s+([ABCDEHL]),\(C\)$', s)
        if m:
            reg[m.group(1)] = None; continue
        m = re.match(r'LD\s+([ABCDEHL]),\(', s)          # load from memory
        if m:
            reg[m.group(1)] = None; continue
        if re.match(r'(ADD\s+A,|ADC\s+A,|SUB\s|SBC\s+A,|AND\s|OR\s|XOR\s|'
                    r'RLCA|RRCA|RLA|RRA|DAA|CPL|NEG)', s):
            reg['A'] = None; continue
        m = re.match(r'POP\s+(BC|DE|HL|AF)$', s)
        if m:
            for r in (['A'] if m.group(1) == 'AF' else list(m.group(1))):
                reg[r] = None
            continue
        if s in ('EX DE,HL', 'EXX'):
            for r in 'DEHL': reg[r] = None
    return ctl, fmt, other_out, sorted(in_ports)

PORT_NAMES = {
    0x0E: "Dazzler control/base", 0x0F: "Dazzler format",
    0x18: "JS-1 joystick 1 buttons", 0x19: "JS-1 joystick 2 buttons",
    0x1A: "JS-1 joystick 1 X", 0x1B: "JS-1 joystick 1 Y",
    0x1C: "JS-1 joystick 2 X", 0x1D: "JS-1 joystick 2 Y",
    0x82: "SDI control/status", 0x83: "SDI secondary control",
}
def pname(p): return PORT_NAMES.get(p, "(other I/O)")

# Hand-analysed notes for programs whose Dazzler set-up is computed at
# runtime (double-buffering) or which turn out not to be Dazzler programs.
# Appended after the auto section so the file stays regenerable.
MANUAL = {
 'DOGFIGHT': [
   "HAND-ANALYSED (base is computed, so the auto pass shows '??'):",
   "  Video mode: format L = 30H -> 64x64, 16 colours (X4).  Fixed.",
   "  Base: DOUBLE-BUFFERED.  Control+format are written with Z80",
   "  OUT (C),H / OUT (C),L (C = 0EH then 0FH).  The base byte is built",
   "  from the CONFIG page byte: (page | 80H) and its +4 partner - a pair",
   "  of 2K Dazzler pages 0800H apart.  It shows one page while drawing the",
   "  other and flips.  See DOGFIGHT.MAC around 0392H.",
 ],
 'AMBUSH': [
   "HAND-ANALYSED (base/format flip through variables, shown '??' above):",
   "  Video mode: format = 7AH -> 64x64, 16 colours (X4).  Fixed.",
   "  Base: DOUBLE-BUFFERED.  Initial frame is base 2000H (control 90H).",
   "  Two (base,format) pairs are held at M0824/M0826 and M0825/M0827 and",
   "  selected by the flag M0831, so the display flips between two pages.",
 ],
 'TANKWAR': [
   "HAND-ANALYSED (format via a subroutine, base computed - '??' above):",
   "  TWO video modes are used (routine L055B sets format then base):",
   "    10H -> 32x32, 16 colours (X1)   - e.g. the menu/title",
   "    6FH -> 128x128 monochrome (X4)  - e.g. the battlefield",
   "  Base: display is turned OFF (00H) at start-up, then the base is",
   "  computed as (page>>1 | 80H) - a DOUBLE-BUFFERED page pair.",
 ],
 'INIT': [
   "This is the CP/M 'Initialize Disks' utility (v02.71) - NOT a Dazzler",
   "program.  Its OUT ports (E0H-EEH etc.) drive the disk controller.",
 ],
 'SCREEN': [
   "This is a text 'Screen Editor' (v01.45) - NOT a Dazzler program.",
 ],
 'SDDRAW': [
   "This drives the Cromemco SDI, NOT the Dazzler: OUT 40H (48KTP bank),",
   "80H/81H (colour map), 82H/83H (control/secondary).  See the SDI docs.",
 ],
}

def uniq(xs):
    seen, out = set(), []
    for x in xs:
        if x not in seen:
            seen.add(x); out.append(x)
    return out

def gen(folder):
    name = os.path.basename(folder)
    mac = os.path.join(folder, name + ".MAC")
    if not os.path.exists(mac):
        return None
    ctl, fmt, other_out, in_ports = analyse(mac)
    uses_daz = bool(ctl or fmt)

    L = ["%s - Dazzler usage" % name, "=" * (len(name) + 16), ""]
    if not uses_daz:
        L.append("This program does NOT write the Dazzler control (0EH) or")
        L.append("format (0FH) ports in its traced code.")
        if 0x82 in other_out or 0x83 in other_out:
            L.append("It drives the Cromemco SDI instead (ports 82H/83H) - see")
            L.append("the cromemco-sdi documentation, not the Dazzler.")
        else:
            L.append("It appears to be a non-graphics utility (or it relies on")
            L.append("the Dazzler mode already set by another program).")
        L.append("")
    else:
        fv = uniq(fmt)
        L += ["VIDEO MODE(S)   (OUT 0FH, format register)",
              "-" * 44]
        if not fv:
            L.append("  (format port not written - mode inherited from prior state)")
        for v in fv:
            L.append("  " + decode_fmt(v))
        # compare by decoded mode (X4, colour), not raw byte - the Dazzler
        # ignores the format register's other bits.
        modes = uniq([(bool(v & 0x20), bool(v & 0x10)) for v in fv if v is not None])
        if len(modes) > 1:
            L.append("  => the video MODE changes during execution.")
        elif len(modes) == 1:
            L.append("  => one fixed video mode.")
        L.append("")

        L += ["BASE ADDRESS    (OUT 0EH, control register; bit7 = on/off)",
              "-" * 44]
        bases = []
        for v in ctl:
            on, base, desc = decode_ctl(v)
            L.append("  " + desc)
            if base is not None and on:
                bases.append(base)
        ub = uniq(bases)
        L.append("")
        if len(ub) > 1:
            L.append("  => base address CHANGES during run: %s" %
                     ", ".join("%04XH" % b for b in ub))
            L.append("     (page flipping / double-buffering across pages).")
        elif len(ub) == 1:
            L.append("  => single frame buffer at %04XH." % ub[0])
        if any(v is not None and not (v & 0x80) for v in ctl):
            L.append("  => display is explicitly turned OFF (bit7=0) at some")
            L.append("     point - typically blanked on exit.")
        if any(v is None for v in ctl):
            L.append("  => at least one base value is computed at runtime - read")
            L.append("     the .MAC around that OUT (often a double-buffer flip).")
        L.append("")

    used = set()
    if ctl: used.add(0x0E)
    if fmt: used.add(0x0F)
    used |= set(other_out) | set(in_ports)
    if used:
        L += ["I/O PORTS TOUCHED", "-" * 44]
        for p in sorted(used):
            L.append("  %02XH  %s" % (p, pname(p)))
        L.append("")
    if name in MANUAL:
        L += ["NOTES", "-" * 44] + ["  " + x for x in MANUAL[name]] + [""]
    L.append("(Auto-generated by dazanalyze.py from the validated disassembly;")
    L.append(" values recovered by tracking registers into each OUT.  Entries")
    L.append(" under NOTES are hand-verified.)")
    with open(os.path.join(folder, "TECH.DOC"), "w") as f:
        f.write("\n".join(L) + "\n")

    fs = ",".join("%02X" % v if v is not None else "??" for v in uniq(fmt)) or "-"
    cs = ",".join("%02X" % v if v is not None else "??" for v in uniq(ctl)) or "-"
    op = " OUT:" + ",".join("%02X" % p for p in sorted(other_out)) if other_out else ""
    return "%-10s fmt=[%s] ctl=[%s]%s" % (name, fs, cs, op)

if __name__ == "__main__":
    for folder in sorted(glob.glob("*/")):
        r = gen(folder.rstrip("/\\"))
        if r: print(r)
