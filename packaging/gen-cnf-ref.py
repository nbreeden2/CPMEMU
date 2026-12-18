"""gen-cnf-ref.py - generate GUIDE.md Appendix A from the card descriptors.

Runs "cpmemu --dump-schema" (PROFILE_EDITOR.md section 8.4) and writes one
table per card between the marker comments in GUIDE.md:

    <!-- BEGIN GENERATED: cnf-keys ... -->
    <!-- END GENERATED: cnf-keys -->

    python packaging\\gen-cnf-ref.py            rewrite GUIDE.md
    python packaging\\gen-cnf-ref.py --check    exit 1 if GUIDE.md is stale
                                               (cpmemu\\build.bat runs this)

Build-time only; not shipped.
"""
import json
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.normpath(os.path.join(HERE, ".."))
EXE = os.path.join(REPO, "cpmemu", "build", "cpmemu" + (".exe" if os.name == "nt" else ""))
GUIDE = os.path.join(REPO, "GUIDE.md")
BEGIN = ("<!-- BEGIN GENERATED: cnf-keys (packaging\\gen-cnf-ref.py from "
         "cpmemu --dump-schema; edit card_desc.c, not this) -->")
END = "<!-- END GENERATED: cnf-keys -->"


def html_safe(text):
    """'<exe>' or 'ESC<ETX>' would vanish as HTML tags in rendered markdown."""
    return (text or "").replace("<", "&lt;").replace(">", "&gt;")


def cell(text):
    return html_safe(text).replace("|", "\\|").replace("\n", " ")


def values(k):
    t = k["type"]
    if t == "bool":
        return "on / off"
    if t == "enum":
        return " / ".join(f"`{c}`" for c in k["choices"])
    if t == "int":
        return f"{k['min']}–{k['max']}"
    if t == "hex8":
        return f"hex {k['min']:02X}–{k['max']:02X}"
    if t == "hex16":
        return "hex 0000–FFFF"
    if t == "path":
        return "path" + (" (relative to the .cnf)" if "relative_to_cnf" in k["flags"]
                         else "")
    return {"host": "IPv4 host", "hostport": "host:port",
            "backend": "serial backend", "drives": "drive letters",
            "string": "text"}.get(t, t)


def default(k, card):
    if "required" in k["flags"]:
        return "**required**"
    if k["per_instance"] and k["key"].endswith("_BASE"):
        return " / ".join(i["base_default"] or "none" for i in card["instances"])
    return f"`{k['default']}`" if k["default"] else "none"


def key_name(k, card):
    if not k["per_instance"]:
        return f"`{k['key']}`"
    names = [k["key"].replace("@", i["name"]) for i in card["instances"]]
    return " / ".join(f"`{n}`" for n in names)


def card_section(card):
    out = [f"### {card['title']}"]
    facts = []
    if card["maker"] != "emulator":
        facts.append(card["maker"])
    inst = card["instances"]
    ports = [f"{i['name']} {i['ports_at_default']}" if len(inst) > 1
             else i["ports_at_default"] for i in inst if i["ports_at_default"]]
    if ports:
        facts.append("ports " + ", ".join(ports))
    if card["decode"].startswith("block"):
        facts.append(f"decodes a {card['decode'][5:]}-port block")
    out.append("")
    if facts:
        line = "; ".join(facts) + "."
        out.append(line[0].upper() + line[1:])
    if card["notes"]:
        out.append(html_safe(card["notes"]))
    out += ["", "| Key | Values | Default | Meaning |",
            "|-----|--------|---------|---------|"]
    aliases = {}
    for k in card["keys"]:
        if "alias" in k["flags"]:
            aliases.setdefault(k["alias_of"], []).append(k["key"])
    for k in card["keys"]:
        if "alias" in k["flags"]:
            continue
        meaning = k["help"]
        if k["key"] in aliases:
            meaning += " Also accepted: " + ", ".join(f"`{a}`" for a in aliases[k["key"]]) + "."
        out.append(f"| {cell(key_name(k, card))} | {cell(values(k))} | "
                   f"{cell(default(k, card))} | {cell(meaning)} |")
    return "\n".join(out)


def generate():
    raw = subprocess.run([EXE, "--dump-schema"], capture_output=True,
                         check=True).stdout
    schema = json.loads(raw.decode("utf-8"))
    parts = [BEGIN, "",
             f"Generated from the card descriptors of CPMEMU "
             f"{schema['cpmemu_version']}.", ""]
    for card in schema["cards"]:
        parts.append(card_section(card))
        parts.append("")
    parts.append(END)
    return "\n".join(parts)


def main():
    with open(GUIDE, encoding="utf-8", newline="") as f:
        text = f.read()
    nl = "\r\n" if "\r\n" in text else "\n"
    body = text.replace("\r\n", "\n")
    m = re.search(re.escape(BEGIN) + r".*?" + re.escape(END), body, re.S)
    if not m:
        print("gen-cnf-ref: GUIDE.md has no generated-block markers")
        return 1
    new = body[:m.start()] + generate() + body[m.end():]
    if "--check" in sys.argv[1:]:
        if new == body:
            print("gen-cnf-ref: GUIDE.md Appendix A up to date")
            return 0
        print("gen-cnf-ref: GUIDE.md Appendix A is stale. Regenerate with:")
        print("    python packaging\\gen-cnf-ref.py")
        return 1
    with open(GUIDE, "w", encoding="utf-8", newline="") as f:
        f.write(new.replace("\n", nl))
    print("gen-cnf-ref: GUIDE.md Appendix A regenerated")
    return 0


if __name__ == "__main__":
    sys.exit(main())
