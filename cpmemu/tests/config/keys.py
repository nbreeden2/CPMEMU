"""keys.py - check the card descriptors against the CNF parser.

Every key config.c accepts must appear in a card descriptor in card_desc.c,
and every descriptor key must be one the parser accepts. Per-instance keys
("@_CHA") are expanded over the card's instances ("SIO2_CHA", "SIO2B_CHA").

config.c accepts keys two ways:
  - a literal:          ieq(key, "NAME")
  - an instance family: the families listed in config.c's g_uart_fam
    (SIO2, SIO88) match "<instance><suffix>" for every instance their
    descriptor lists, with each suffix tested as ieq(suf, "_CHA").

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


def parser():
    """(literal keys, instance-family card ids, family suffixes)."""
    text = read("config.c")
    literals = {k.upper() for k in
                re.findall(r'ieq\(\s*key\s*,\s*"([^"]+)"\s*\)', text)}
    fam = re.search(r'g_uart_fam\[\] = \{(.*?)\};', text, re.S)
    families = set(re.findall(r'\{\s*"(\w+)"', fam.group(1))) if fam else set()
    suffixes = {s.upper() for s in
                re.findall(r'ieq\(\s*suf\s*,\s*"([^"]*)"\s*\)', text)}
    return literals, families, suffixes


def descriptors():
    """{expanded key: (card id, template)}, duplicate keys."""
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
    for cid, inst, kset in re.findall(r'\{\s*"(\w+)",.*?(\w+_inst)\b.*?(\w+_keys)\b',
                                      table.group(1), re.S):
        for t in arrays[kset]:
            names = [t.replace("@", i) for i in arrays[inst]] if "@" in t else [t]
            for n in names:
                if n in keys:
                    dups.append(n)
                keys[n] = (cid, t)
    return keys, dups


def main():
    literals, families, suffixes = parser()
    desc, dups = descriptors()
    problems = []

    def handled(key, cid, template):
        if key in literals:
            return True
        return (cid in families and "@" in template and
                template.replace("@", "") in suffixes)

    for k in sorted(literals - set(desc)):
        problems.append(f"config.c accepts {k} but no card descriptor lists it")
    for k, (cid, t) in sorted(desc.items()):
        if not handled(k, cid, t):
            problems.append(f"descriptor {cid} lists {k} but config.c doesn't "
                            "parse it")
    # Every family suffix the parser tests must be a template of that family.
    for cid in sorted(families):
        templates = {t.replace("@", "") for (c, t) in desc.values()
                     if c == cid and "@" in t}
        for s in sorted(suffixes - templates):
            problems.append(f"config.c parses {cid} instance suffix "
                            f"'{s or '(none)'}' but descriptor {cid} has no "
                            f"'@{s}' key")
    for k in sorted(set(dups)):
        problems.append(f"{k} is listed by more than one descriptor")

    for p in problems:
        print("keys: " + p)
    if problems:
        return 1
    print(f"keys: {len(desc)} keys - descriptors match config.c")
    return 0


if __name__ == "__main__":
    sys.exit(main())
