"""PXS - Cromemco's compressed SDI picture format: reference code.

A .PXS file (Cromemco PIXSAVE / PIXLOAD / PRESENT, 1980-82) holds the
whole 48K of one 48KTP page, 4000h-FFFFh, in memory order - control
columns included, so the port 82h/83h bytes (40F1h/40F2h) and the
Colour Map (40F8h-40FFh red, 41F8h-41FFh green, 42F8h-42FFh blue; byte
i low nybble = slot 2i, high nybble = slot 2i+1) travel with the
picture. The format is described in PXS_TOOLS.md; it was worked out
from PIXLOAD 0.29 and checked byte for byte against PIXLOAD 1.21.

This module is the yardstick for pxsconv (C) and PXSHOW.COM (Z80):

    decode(pxs)        -> 48K page
    encode(page)       -> pxs bytes (Cromemco's PIXLOAD accepts them)
    render(page)       -> (w, h, rgb) as sdi-display draws it
    write_png(path, w, h, rgb)

Command line:
    python pxs.py info  FILE.PXS ...
    python pxs.py png   FILE.PXS OUT.PNG      decode and draw
    python pxs.py raw   FILE.PXS OUT.RAW      decode to the 48K page
    python pxs.py pack  IN.RAW OUT.PXS        encode a 48K page
"""
import heapq
import struct
import sys
import zlib

PAGE = 0xC000           # 4000h-FFFFh
HDR = 0x342             # header length (834)
ALG = 3                 # the only algorithm PIXLOAD knows
HDR1 = 0x14             # header byte 1: 14h in all of Cromemco's files
MIN_RUN = 2             # PIXLOAD copies a run with LDIR, count n-1:
                        # n = 1 would give BC = 0 = a 64K copy.

# Control bytes in the page (offsets from 4000h).
P82, P83 = 0xF1, 0xF2
CMAP_R, CMAP_G, CMAP_B = 0x0F8, 0x1F8, 0x2F8


class PXSError(Exception):
    pass


# ---------------------------------------------------------------- decode

def _bits255(b):
    """32 bytes -> list[256] of flags for nodes 1..255 (MSB first)."""
    out = [0]
    for i in range(255):
        out.append((b[i >> 3] >> (7 - (i & 7))) & 1)
    return out


def parse_header(d):
    if len(d) < HDR:
        raise PXSError("insufficient header")    # PIXLOAD's own words
    if d[0] != ALG:
        raise PXSError(f"algorithm {d[0]}, only {ALG} is known")
    return {
        "run_bits": d[2],
        "escape": d[3],
        "sym": [d[0x103]] + list(d[0x004:0x103]),
        "left": [0] + list(d[0x104:0x203]),
        "left_leaf": _bits255(d[0x203:0x223]),
        "right": [0] + list(d[0x223:0x322]),
        "right_leaf": _bits255(d[0x322:0x342]),
    }


def decode(d, stats=None):
    """PXS bytes -> the 48K page (bytes). Follows PIXLOAD exactly."""
    h = parse_header(d)
    sym, esc, rb = h["sym"], h["escape"], h["run_bits"]
    child = (h["left"], h["right"])
    leaf = (h["left_leaf"], h["right_leaf"])
    pos, nbit = HDR, 0

    def bit():
        nonlocal pos, nbit
        if pos >= len(d):
            raise PXSError("file ends inside the picture")
        b = (d[pos] >> (7 - nbit)) & 1
        nbit += 1
        if nbit == 8:
            nbit, pos = 0, pos + 1
        return b

    out = bytearray()
    prev, node = 0, 0xFF
    runs = 0
    while len(out) < PAGE:
        b = bit()
        nxt = child[b][node]
        if not leaf[b][node]:
            node = nxt
            continue
        node = 0xFF
        s = sym[nxt]
        if s != esc:
            prev = (prev + s) & 0xFF
            out.append(prev)
            continue
        n = 0
        for _ in range(rb):
            n = (n << 1) | bit()
        if n == 0:
            prev = (prev + esc) & 0xFF
            out.append(prev)
        else:
            if n < MIN_RUN:
                raise PXSError("run of 1 (PIXLOAD would copy 64K)")
            out += bytes((prev,)) * n
            runs += 1
    if len(out) > PAGE:
        raise PXSError("a run goes past FFFFh")
    if stats is not None:
        stats.update(used=pos + (nbit > 0), runs=runs, **{
            k: h[k] for k in ("run_bits", "escape")})
    return bytes(out)


# ---------------------------------------------------------------- encode

def _tokens(page, esc, rb, min_run):
    """The page as ('d', delta) / ('r', n) tokens. A delta equal to the
    escape is sent as ('r', 0)."""
    top = (1 << rb) - 1
    toks = []
    prev, i, n = 0, 0, len(page)
    while i < n:
        j = i
        while j < n and page[j] == prev:
            j += 1
        run = j - i
        if run >= min_run:
            while run >= min_run:
                k = min(run, top)                # >= min_run >= 2
                toks.append(("r", k))
                run -= k
                i += k
            continue                     # 0-1 left: plain deltas below
        s = (page[i] - prev) & 0xFF
        toks.append(("r", 0) if s == esc else ("d", s))
        prev = page[i]
        i += 1
    return toks


def _huffman(freq):
    """freq {symbol: count} -> the tree as nested tuples (leaf = int
    symbol) and {symbol: code length}. At least two leaves. Ties go to
    the lower symbol, then to the older node (pxsconv does the same, so
    the two write identical files)."""
    items = [(freq[s], s) for s in sorted(freq) if freq[s] > 0]
    if len(items) == 0:
        items = [(1, 0)]
    if len(items) == 1:                  # a tree needs two leaves
        s = items[0][1]
        items.append((0, (s + 1) & 0xFF))
    heap = [(c, k, s) for k, (c, s) in enumerate(items)]
    heapq.heapify(heap)
    k = len(heap)
    while len(heap) > 1:
        c1, _, a = heapq.heappop(heap)
        c2, _, b = heapq.heappop(heap)
        heapq.heappush(heap, (c1 + c2, k, (a, b)))
        k += 1
    tree = heap[0][2]
    lens = {}

    def walk(t, depth):
        if isinstance(t, tuple):
            walk(t[0], depth + 1)
            walk(t[1], depth + 1)
        else:
            lens[t] = depth
    walk(tree, 0)
    return tree, lens


def _cost(toks, esc, rb):
    """Size in bits of a token stream under its own Huffman code."""
    freq = {}
    for t, v in toks:
        s = v if t == "d" else esc
        freq[s] = freq.get(s, 0) + 1
    _, lens = _huffman(freq)
    bits = sum(c * lens[s] for s, c in freq.items())
    return bits + rb * freq.get(esc, 0), freq


def _choose_escape(page):
    """The least-used byte delta (ideally one that never occurs)."""
    count = [0] * 256
    prev = 0
    for b in page:
        count[(b - prev) & 0xFF] += 1
        prev = b
    return min(range(256), key=lambda s: (count[s], s))


def encode(page, run_bits=None, min_run=None):
    """48K page -> PXS bytes. With no arguments it tries run widths 4-14
    and a few minimum run lengths and keeps the smallest file."""
    page = bytes(page)
    if len(page) != PAGE:
        raise PXSError(f"page is {len(page)} bytes, want {PAGE}")
    esc = _choose_escape(page)
    best = None
    for rb in ([run_bits] if run_bits else range(4, 15)):
        for mr in ([min_run] if min_run else (2, 3, 4, 6, 8)):
            if mr < MIN_RUN:
                raise PXSError(f"minimum run is {MIN_RUN}")
            toks = _tokens(page, esc, rb, mr)
            bits, freq = _cost(toks, esc, rb)
            if best is None or bits < best[0]:
                best = (bits, rb, toks, freq)
    _, rb, toks, freq = best
    tree, _ = _huffman(freq)

    # Tables. Inner nodes are numbered from FFh (the root) down; a leaf's
    # number is its symbol, and the symbol table is the identity.
    left, right = [0] * 256, [0] * 256
    lleaf, rleaf = [0] * 256, [0] * 256
    codes = {}
    nxt = [0xFF]

    def number(t, code):
        me = nxt[0]
        nxt[0] -= 1
        if me < 1:
            raise PXSError("tree has more than 255 inner nodes")
        for side, sub in enumerate(t):
            c = code + str(side)
            if isinstance(sub, tuple):
                n = number(sub, c)
                leaf = 0
            else:
                n, leaf = sub, 1
                codes[sub] = c
            if side == 0:
                left[me], lleaf[me] = n, leaf
            else:
                right[me], rleaf[me] = n, leaf
        return me
    number(tree, "")

    def pack_bits(flags):
        out = bytearray(32)
        for i in range(255):
            if flags[i + 1]:
                out[i >> 3] |= 0x80 >> (i & 7)
        return bytes(out)

    hdr = bytearray(HDR)
    hdr[0], hdr[1], hdr[2], hdr[3] = ALG, HDR1, rb, esc
    sym = list(range(256))
    hdr[0x004:0x103] = bytes(sym[1:256])
    hdr[0x103] = sym[0]
    hdr[0x104:0x203] = bytes(left[1:256])
    hdr[0x203:0x223] = pack_bits(lleaf)
    hdr[0x223:0x322] = bytes(right[1:256])
    hdr[0x322:0x342] = pack_bits(rleaf)

    bits = []
    for t, v in toks:
        if t == "d":
            bits.append(codes[v])
        else:
            bits.append(codes[esc] + format(v, f"0{rb}b"))
    s = "".join(bits)
    s += "0" * (-len(s) % 8)
    data = int(s, 2).to_bytes(len(s) // 8, "big") if s else b""
    out = bytes(hdr) + data
    out += b"\x1a" * (-len(out) % 128)         # whole CP/M records
    return out


# ---------------------------------------------------------------- render

BITMASK_X4 = (0x01, 0x02, 0x10, 0x20, 0x04, 0x08, 0x40, 0x80)


def colour_map(page):
    """16 (r, g, b) 0-15 from the page's control columns."""
    cm = []
    for slot in range(16):
        i, hi = slot >> 1, slot & 1
        def nyb(base):
            v = page[base + i]
            return (v >> 4) if hi else (v & 0x0F)
        cm.append((nyb(CMAP_R), nyb(CMAP_G), nyb(CMAP_B)))
    return cm


def set_colour_map(page, cm):
    """Write 16 (r, g, b) 0-15 into a bytearray page."""
    for slot, (r, g, b) in enumerate(cm):
        i, hi = slot >> 1, slot & 1
        for base, v in ((CMAP_R, r), (CMAP_G, g), (CMAP_B, b)):
            o = base + i
            page[o] = ((page[o] & 0x0F) | (v << 4)) if hi else \
                      ((page[o] & 0xF0) | v)


def render(page, cm=None):
    """Draw a 48K page as sdi-display does (48K nybble 378x241; with
    the F bit, the 756x482 hi-res grid with per-segment dual
    resolution; Auto-Fill from 83h). Returns (w, h, rgb bytes)."""
    cm = cm or colour_map(page)
    pal = [bytes((r * 17, g * 17, b * 17)) for r, g, b in cm]
    c82, c83 = page[P82], page[P83]
    at = lambda col, row: page[col * 0x100 + row]           # noqa: E731
    rgb = bytearray()
    if c82 & 0x04:                                   # bit option (F)
        w, h = 189 * 4, 241 * 2
        one, zero = 15, (1 if c82 & 0x08 else 0)
        for y in range(h):
            row = y >> 1
            for x in range(w):
                col = 3 + (x >> 2)
                byte = at(col, row)
                seg = col >> 3
                subx, suby = x & 3, y & 1
                if (at(seg >> 3, row) >> (seg & 7)) & 1:
                    mask = BITMASK_X4[(suby << 2) | subx]
                    rgb += pal[one if byte & mask else zero]
                else:
                    rgb += pal[(byte & 0x0F) if subx < 2 else (byte >> 4)]
    else:
        w, h = 189 * 2, 241
        af = c83 & 0x08
        for y in range(h):
            left = pal[0]
            for x in range(w):
                byte = at(3 + (x >> 1), y)
                nyb = (byte >> 4) if x & 1 else (byte & 0x0F)
                if af and nyb == 0:
                    rgb += left
                else:
                    left = pal[nyb]
                    rgb += left
    return w, h, bytes(rgb)


def write_png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, c):
        return (struct.pack(">I", len(c)) + t + c
                + struct.pack(">I", zlib.crc32(t + c)))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n"
                + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


# ---------------------------------------------------------------- CLI

def main(argv):
    if len(argv) < 2:
        sys.exit(__doc__)
    cmd, args = argv[1], argv[2:]
    if cmd == "info":
        for f in args:
            d = open(f, "rb").read()
            st = {}
            page = decode(d, st)
            mode = "bit option" if page[P82] & 0x04 else "nybble"
            print(f"{f}: {len(d)} bytes, data ends at {st['used']}, "
                  f"run width {st['run_bits']}, escape {st['escape']:02X}h, "
                  f"{st['runs']} runs, 82h={page[P82]:02X}h "
                  f"83h={page[P83]:02X}h ({mode})")
    elif cmd == "png" and len(args) == 2:
        write_png(args[1], *render(decode(open(args[0], "rb").read())))
    elif cmd == "raw" and len(args) == 2:
        open(args[1], "wb").write(decode(open(args[0], "rb").read()))
    elif cmd == "pack" and len(args) == 2:
        open(args[1], "wb").write(encode(open(args[0], "rb").read()))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main(sys.argv)
