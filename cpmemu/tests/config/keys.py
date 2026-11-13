"""keys.py - check the card descriptors against the CNF parser.

Every key config.c accepts (each `ieq(key, "NAME")` literal) must appear in
a card descriptor in card_desc.c, and every descriptor key must be one the
parser accepts. Per-instance keys ("@_CHA") are expanded over the card's
instances ("SIO2_CHA", "SIO2B_CHA").

    python tests\\config\\keys.py

Exit 0 = they agree; 1 = a mismatch (listed). build.bat runs this after a
successful compile. Dev-only tool, not shipped.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.normpath(os.path.join(HERE, "..", "..", "src"))


def read(name):
    with open(os.path.join(SRC, name), encoding="utf-8", errors="replace") as f:
        return f.read()


def parser_keys():
    return {k.upper() for k in re.findall(r'ieq\(\s*key\s*,\s*"([^"]+)"\s*\)',
                                          read("config.c"))}


def descriptor_keys():
    text = read("card_desc.c")
    arrays = {}
    for kind, name, body in re.findall(
            r'static const (card_inst_t|key_desc_t) (\w+)\[\] = \{(.*?)\};[ \t]*$',
            text, re.S | re.M):
        if kind == "card_inst_t":
            arrays[name] = re.findall(r'\{\s*"([A-Z0-9_]+)"', body)
        else:
            arrays[name] = re.findall(r'(?:\bK[A-Z0-9]+\(|\{)\s*"([A-Z0-9_@]+)"',
                                      body)
    table = re.search(r'g_cards\[\] = \{(.*?)\n\};', text, re.S)
    if not table:
        sys.exit("keys.py: g_cards table not found in card_desc.c")
    keys, dups = {}, []
    for inst, kset in re.findall(r'(\w+_inst)\b.*?(\w+_keys)\b', table.group(1),
                                 re.S):
        for k in arrays[kset]:
            names = ([k.replace("@", i) for i in arrays[inst]] if "@" in k
                     else [k])
            for n in names:
                if n in keys:
                    dups.append(n)
                keys[n] = kset
    return keys, dups


def main():
    parsed = parser_keys()
    desc, dups = descriptor_keys()
    missing = sorted(parsed - set(desc))
    extra = sorted(set(desc) - parsed)
    for k in missing:
        print(f"keys: config.c accepts {k} but no card descriptor lists it")
    for k in extra:
        print(f"keys: descriptor {desc[k]} lists {k} but config.c doesn't parse it")
    for k in sorted(set(dups)):
        print(f"keys: {k} is listed by more than one descriptor")
    if missing or extra or dups:
        return 1
    print(f"keys: {len(desc)} keys - descriptors match config.c")
    return 0


if __name__ == "__main__":
    sys.exit(main())
