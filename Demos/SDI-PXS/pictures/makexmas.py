"""Convert the Christmas cards in Christmas/ to xmas/XMAS01.PXS ...

    python makexmas.py

Every picture in Christmas/ (in name order) goes through pxsconv with
its defaults (the whole card, 16 colours, Floyd-Steinberg dithering)
and becomes xmas/XMASnn.PXS, an 8.3 name; xmas/XMAS.TXT says which card
each one is. The cards are public domain, from publicdomainpictures.net
(https://www.publicdomainpictures.net/en/hledej.php?hleda=christmas);
Christmas/ is not in git. pxsconv's JPEG reader (stb_image) refuses some progressive
JPEGs; those are read with Pillow (if installed) and passed on as PNG.
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
PXSCONV = os.path.join(REPO, "pxsconv", "build",
                       "pxsconv" + (".exe" if os.name == "nt" else ""))
SRC = os.path.join(HERE, "Christmas")
OUT = os.path.join(HERE, "xmas")
KINDS = (".jpg", ".jpeg", ".png", ".bmp", ".gif", ".tga")


def convert(src, dst):
    r = subprocess.run([PXSCONV, src, dst], capture_output=True, text=True)
    if r.returncode == 0:
        return None
    try:
        from PIL import Image
    except ImportError:
        return r.stderr.strip() + " (and Pillow is not installed)"
    with tempfile.TemporaryDirectory() as tmp:
        png = os.path.join(tmp, "card.png")
        Image.open(src).convert("RGB").save(png)
        r = subprocess.run([PXSCONV, png, dst], capture_output=True, text=True)
        return None if r.returncode == 0 else r.stderr.strip()


def main():
    if not os.path.exists(PXSCONV):
        raise SystemExit(f"{PXSCONV} not built (pxsconv\\build.bat)")
    cards = sorted(f for f in os.listdir(SRC) if f.lower().endswith(KINDS))
    if len(cards) > 99:
        raise SystemExit("more than 99 cards: XMASnn has two digits")
    os.makedirs(OUT, exist_ok=True)
    for f in os.listdir(OUT):                    # no cards left from before
        if f.startswith("XMAS") and f.endswith(".PXS"):
            os.remove(os.path.join(OUT, f))
    index, bad = [], 0
    for i, card in enumerate(cards, 1):
        name = f"XMAS{i:02d}"
        err = convert(os.path.join(SRC, card), os.path.join(OUT, name + ".PXS"))
        if err:
            print(f"{name}  {card}: {err}")
            bad += 1
        index.append(f"{name} {card}\n")
    with open(os.path.join(OUT, "XMAS.TXT"), "w") as f:
        f.writelines(index)
    print(f"{len(cards) - bad} of {len(cards)} cards converted")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
