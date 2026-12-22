"""Draw PXSHOW's own pictures and make .PXS files of them with pxsconv.

    python makepics.py [OUTDIR]          (default: Demos/SDI-PXS/pictures/out)

Every picture is drawn here, from nothing, so they are ours to share.
Each is drawn at the SDI's own size (378 x 241 in 16 colours, or
756 x 482 in two) using only its own 16-colour Colour Map, then
converted with pxsconv (--stretch --dither none --palette), which then
has nothing to change. The result is checked: the .PXS decoded and
drawn by tests/sdi/pxs.py must give back exactly the picture drawn.

The screen is 4:3, so a pixel is narrower than it is tall (0.85:1);
round things are drawn in screen units to come out round.
"""
import math
import os
import random
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(REPO, "cpmemu", "tests", "sdi"))
import pxs                                                  # noqa: E402

PXSCONV = os.path.join(REPO, "pxsconv", "build",
                       "pxsconv" + (".exe" if os.name == "nt" else ""))
NW, NH = 378, 241        # nybble mode
BW, BH = 756, 482        # bit mode


class Pic:
    """A picture of Colour Map slots, w x h."""

    def __init__(self, w, h, cmap, fill=0):
        self.w, self.h, self.cmap = w, h, cmap
        self.px = bytearray([fill]) * (w * h)

    def set(self, x, y, c):
        if 0 <= x < self.w and 0 <= y < self.h:
            self.px[y * self.w + x] = c

    def get(self, x, y):
        return self.px[y * self.w + x]

    def su(self, x):          # pixel -> screen units (width 4/3, height 1)
        return x * (4 / 3) / self.w

    def line(self, x0, y0, x1, y1, c):
        n = int(max(abs(x1 - x0), abs(y1 - y0))) + 1
        for i in range(n + 1):
            t = i / n
            self.set(round(x0 + (x1 - x0) * t), round(y0 + (y1 - y0) * t), c)

    def rgb(self):
        pal = [bytes(v * 17 for v in self.cmap[i]) for i in range(16)]
        return b"".join(pal[c] for c in self.px)


def hexpal(s):
    """16 colours as 'RGB RGB ...' (one hex digit each) -> [(r, g, b)]."""
    cm = [tuple(int(ch, 16) for ch in t) for t in s.split()]
    assert len(cm) == 16
    return cm


# ---------------------------------------------------------------- pictures

def mandel():
    """The Mandelbrot set: blues to gold, black inside."""
    cm = hexpal("000 001 002 013 024 035 046 168 28A 4AC 6CE 9EF FFF FD8 FA4 F70")
    p = Pic(NW, NH, cm)
    for y in range(NH):
        ci = (y - NH / 2) * 2.4 / NH
        for x in range(NW):
            cr = -0.65 + (x - NW / 2) * 2.4 * (4 / 3) / NW
            zr = zi = 0.0
            for n in range(120):
                zr, zi = zr * zr - zi * zi + cr, 2 * zr * zi + ci
                if zr * zr + zi * zi > 4:
                    break
            else:
                continue
            p.set(x, y, 1 + min(13, int(math.log(n + 1) * 3.2)))
    return p


def julia():
    """A Julia set, c = -0.8 + 0.156i: purples and cyans."""
    cm = hexpal("000 102 204 306 408 50A 60C 72E 84F 66F 48F 2AF 0CF 4EF 9FF FFF")
    p = Pic(NW, NH, cm)
    cr, ci = -0.8, 0.156
    for y in range(NH):
        for x in range(NW):
            zr = (x - NW / 2) * 2.5 * (4 / 3) / NW
            zi = (y - NH / 2) * 2.5 / NH
            for n in range(100):
                zr, zi = zr * zr - zi * zi + cr, 2 * zr * zi + ci
                if zr * zr + zi * zi > 4:
                    break
            else:
                p.set(x, y, 15)
                continue
            p.set(x, y, min(14, int(15 * (n / 40) ** 0.6)))
    return p


def plasma():
    """Sine plasma round a 16-colour rainbow."""
    hues = []
    for i in range(16):
        h = i / 16 * 6
        k = int(h) % 6
        f = h - int(h)
        r, g, b = [(1, f, 0), (1 - f, 1, 0), (0, 1, f),
                   (0, 1 - f, 1), (f, 0, 1), (1, 0, 1 - f)][k]
        hues.append(tuple(round(v * 15) for v in (r, g, b)))
    p = Pic(NW, NH, hues)
    for y in range(NH):
        v = y / NH
        for x in range(NW):
            u = p.su(x)
            s = (math.sin(u * 7) + math.sin(v * 9 + u * 3)
                 + math.sin(math.hypot(u - 0.7, v - 0.5) * 14)
                 + math.sin(u * 4 - v * 6))
            p.set(x, y, int((s + 4) / 8 * 16 * 2) % 16)
    return p


def colours():
    """A test card: the 16 slots as bars, a grey wedge, a circle."""
    cm = hexpal("000 00F 0F0 0FF F00 F0F FF0 FFF 888 008 080 088 800 808 880 444")
    p = Pic(NW, NH, cm, fill=15)
    bw = NW / 8
    for x in range(NW):                         # two rows of eight bars
        i = int(x / bw)
        for y in range(20, 120):
            p.set(x, y, [7, 6, 3, 2, 5, 4, 1, 0][i])
        for y in range(120, 200):
            p.set(x, y, [8, 14, 11, 10, 13, 12, 9, 15][i])
    for x in range(NW):                         # black-to-white wedge
        c = [0, 15, 8, 7][min(3, x * 4 // NW)]
        for y in range(205, 230):
            p.set(x, y, c)
    cx, cy, r = NW / 2, 110, 95                 # a round circle
    for a in range(2000):
        t = a / 2000 * 2 * math.pi
        x = cx + r * math.cos(t) * NW / (NH * 4 / 3)
        y = cy + r * math.sin(t)
        for d in (-1, 0, 1):
            p.set(round(x) + d, round(y), 7)
    return p


def hills():
    """Fractal hills at sunset: sky, sun, three ranges, a lake."""
    cm = hexpal("102 204 413 723 A43 D64 F95 FD8 FFC 223 234 345 153 042 031 125")
    p = Pic(NW, NH, cm)
    for y in range(NH):                          # sky: violet to orange
        for x in range(NW):
            p.set(x, y, min(6, y * 7 // 150))
    sx, sy, sr = NW * 0.62, 120, 28              # the sun
    for y in range(NH):
        for x in range(NW):
            d = math.hypot(p.su(x) - p.su(sx), (y - sy) / NH)
            if d < sr / NH:
                p.set(x, y, 8 if d < sr * 0.8 / NH else 7)
    rnd = random.Random(1225)

    def ridge(base, rough):
        n = 513
        h = [0.0] * n
        step, amp = n - 1, rough
        while step > 1:
            for i in range(step // 2, n, step):
                h[i] = (h[i - step // 2] + h[i + step // 2]) / 2 + rnd.uniform(-amp, amp)
            step //= 2
            amp *= 0.55
        return [base + h[int(x * (n - 1) / (NW - 1))] for x in range(NW)]

    for base, rough, c in ((120, 40, 9), (145, 35, 10), (170, 30, 12)):
        top = ridge(base, rough)
        for x in range(NW):
            for y in range(max(0, int(top[x])), 195):
                p.set(x, y, c)
    for y in range(195, NH):                     # the lake, with the sun in it
        for x in range(NW):
            c = 15 if (x + y * 3) % 23 else 11
            if abs(x - sx) < 30 - (y - 195) * 0.4 and (y % 3):
                c = 7
            p.set(x, y, c)
    return p


def xmas():
    """A Christmas tree in the snow, with a star and baubles."""
    cm = hexpal("002 013 024 FFF 031 052 073 0A4 420 F00 FF0 F80 0CF F0C CCF 89B")
    p = Pic(NW, NH, cm)
    for y in range(NH):                          # night sky
        for x in range(NW):
            p.set(x, y, min(2, y * 3 // 200))
    rnd = random.Random(2512)
    for y in range(200, NH):                     # snowy ground
        for x in range(NW):
            p.set(x, y, 14 if (y > 205 or rnd.random() < 0.8) else 15)
    cx = NW // 2
    for y in range(185, 205):                    # trunk
        for x in range(cx - 10, cx + 11):
            p.set(x, y, 8)
    tiers = ((40, 95, 50), (75, 140, 75), (110, 190, 100))
    for top, bot, half in tiers:                 # three tiers of branches
        for y in range(top, bot):
            w = half * (y - top) / (bot - top)
            for x in range(int(cx - w), int(cx + w) + 1):
                shade = 4 + (2 if (x - cx) < -w * 0.3 else
                             3 if (x - cx) > w * 0.5 else 1)
                if (x * 7 + y * 13) % 17 == 0:
                    shade = 7
                p.set(x, y, shade)
    for i in range(26):                          # baubles on the tree
        top, bot, half = tiers[i % 3]
        y = rnd.randrange(top + 12, bot - 3)
        w = half * (y - top) / (bot - top) - 6
        x = cx + rnd.uniform(-w, w)
        col = rnd.choice((9, 10, 11, 12, 13))
        for dy in range(-3, 4):
            for dx in range(-3, 4):
                if dx * dx * 0.72 + dy * dy <= 9:
                    p.set(round(x) + dx, y + dy, col)
        p.set(round(x) - 1, y - 1, 3)
    star = [(cx + (15 if k % 2 == 0 else 6) * math.cos(-math.pi / 2 + k * math.pi / 5) / 0.85,
             34 + (15 if k % 2 == 0 else 6) * math.sin(-math.pi / 2 + k * math.pi / 5))
            for k in range(10)]                  # the star: a filled outline
    for y in range(15, 55):
        for x in range(cx - 25, cx + 26):
            inside = False
            for (x0, y0), (x1, y1) in zip(star, star[1:] + star[:1]):
                if (y0 > y) != (y1 > y) and x < x0 + (y - y0) * (x1 - x0) / (y1 - y0):
                    inside = not inside
            if inside:
                p.set(x, y, 10)
    for i in range(260):                         # falling snow
        x, y = rnd.randrange(NW), rnd.randrange(195)
        if p.get(x, y) <= 2 or rnd.random() < 0.3:
            p.set(x, y, 3)
            if rnd.random() < 0.3:
                p.set(x + 1, y, 3)
    return p


def spiro():
    """Bit mode: a spirograph, yellow lines on navy."""
    cm = [(0, 0, 5)] + [(0, 0, 0)] * 14 + [(15, 14, 0)]
    p = Pic(BW, BH, cm)
    cx, cy = BW / 2, BH / 2
    R, r, d = 105, 34, 80
    pts = []
    for i in range(6001):
        t = i / 6000 * 2 * math.pi * 17
        x = (R - r) * math.cos(t) + d * math.cos((R - r) / r * t)
        y = (R - r) * math.sin(t) - d * math.sin((R - r) / r * t)
        pts.append((cx + x * 1.0 / 0.85 * 1.15, cy + y * 1.15))
    for (x0, y0), (x1, y1) in zip(pts, pts[1:]):
        p.line(x0, y0, x1, y1, 15)
    return p


def moire():
    """Bit mode: two sets of rings, white on deep red."""
    cm = [(6, 0, 1)] + [(0, 0, 0)] * 14 + [(15, 15, 15)]
    p = Pic(BW, BH, cm)
    c1 = (p.su(BW * 0.4), 0.42)
    c2 = (p.su(BW * 0.6), 0.58)
    for y in range(BH):
        v = y / BH
        for x in range(BW):
            u = p.su(x)
            a = int(math.hypot(u - c1[0], v - c1[1]) * 36) & 1
            b = int(math.hypot(u - c2[0], v - c2[1]) * 36) & 1
            p.px[y * BW + x] = 15 if a ^ b else 0
    return p


def snowflake():
    """Bit mode: a Koch snowflake, ice blue on midnight."""
    cm = [(0, 1, 3)] + [(0, 0, 0)] * 14 + [(12, 14, 15)]
    p = Pic(BW, BH, cm)

    def koch(a, b, n):
        if n == 0:
            return [a]
        (x0, y0), (x1, y1) = a, b
        dx, dy = (x1 - x0) / 3, (y1 - y0) / 3
        p1, p3 = (x0 + dx, y0 + dy), (x0 + 2 * dx, y0 + 2 * dy)
        p2 = (p1[0] + dx * 0.5 + dy * math.sqrt(3) / 2,
              p1[1] + dy * 0.5 - dx * math.sqrt(3) / 2)
        return koch(a, p1, n - 1) + koch(p1, p2, n - 1) + \
            koch(p2, p3, n - 1) + koch(p3, b, n - 1)

    flakes = [(BW / 2, BH / 2, 165, 5)] + [      # a big one, six small
        (BW / 2 + dx, BH / 2 + dy, 32, 3)
        for dx, dy in ((-290, -175), (290, -175), (-290, 175), (290, 175),
                       (-300, 0), (300, 0))]
    for fx, fy, size, n in flakes:
        tri = [(math.cos(a) * size, math.sin(a) * size)
               for a in (-math.pi / 2, math.pi / 6, 5 * math.pi / 6)]
        pts = []
        for i in range(3):
            pts += koch(tri[i], tri[(i + 1) % 3], n)
        pts.append(pts[0])
        sc = [(fx + x / 0.85, fy + y) for x, y in pts]
        for (x0, y0), (x1, y1) in zip(sc, sc[1:]):
            p.line(x0, y0, x1, y1, 15)
    return p


PICTURES = {          # 8.3 names; nybble unless the size says bit mode
    "MANDEL": mandel, "JULIA": julia, "PLASMA": plasma, "COLOURS": colours,
    "HILLS": hills, "XMASTREE": xmas, "SPIRO": spiro, "MOIRE": moire,
    "SNOWFLAK": snowflake,
}


def make(name, p, outdir):
    png = os.path.join(outdir, name + ".PNG")
    pal = os.path.join(outdir, name + ".PAL")
    out = os.path.join(outdir, name + ".PXS")
    pxs.write_png(png, p.w, p.h, p.rgb())
    with open(pal, "w") as f:
        f.write("".join("%X%X%X\n" % c for c in p.cmap))
    mode = "bit" if p.w == BW else "nybble"
    subprocess.run([PXSCONV, "-m", mode, "--stretch", "--dither", "none",
                    "--palette", pal, png, out], check=True,
                   stdout=subprocess.DEVNULL)
    page = pxs.decode(open(out, "rb").read())
    w, h, rgb = pxs.render(page)
    if (w, h, rgb) != (p.w, p.h, p.rgb()):
        raise SystemExit(f"{name}: the PXS file does not show what was drawn")
    os.remove(pal)
    return os.path.getsize(out)


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "out")
    os.makedirs(outdir, exist_ok=True)
    if not os.path.exists(PXSCONV):
        raise SystemExit(f"{PXSCONV} not built (pxsconv\\build.bat)")
    for name, fn in PICTURES.items():
        size = make(name, fn(), outdir)
        print(f"{name + '.PXS':13s} {size:6d} bytes")


if __name__ == "__main__":
    main()
