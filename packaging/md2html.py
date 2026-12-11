"""md2html.py - turn the project's Markdown docs into standalone HTML pages.

Each page is one self-contained .html file (styling built in, no scripts,
no network), readable in any browser offline: tables, code blocks, heading
anchors and a contents sidebar. CommonMark + tables, like GitHub and the
VS Code preview, so 2-space nested lists render as they do there.

Links: a link to another .md being converted in the same run becomes a link
to its .html (the #section part kept); other relative links are re-aimed so
they still reach their file from where the .html is written. Heading ids
follow GitHub's rule, so the docs' existing #section links work.

    python packaging\\md2html.py
        every top-level *.md, program-manuals\\*.md and packaging\\CHANGELOG.md
        -> docs-html\\ (plus docs-html\\index.html)

    python packaging\\md2html.py -o OUTDIR FILE.md ...
        just those files -> OUTDIR\\

    python packaging\\md2html.py --beside FILE.md ...
        each FILE.html next to its FILE.md (make-dist.ps1 uses this on the
        staged package, so links between the shipped docs stay relative)

    --index   also write OUTDIR\\index.html (a list of the pages); with
              --beside it goes next to the first file

Needs:  python -m pip install markdown-it-py mdit-py-plugins
"""
import argparse
import html
import os
import re
import sys

try:
    from markdown_it import MarkdownIt
    from mdit_py_plugins.anchors import anchors_plugin
except ImportError:
    sys.stderr.write("md2html: needs markdown-it-py and mdit-py-plugins:\n"
                     "    python -m pip install markdown-it-py mdit-py-plugins\n")
    sys.exit(2)

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
DEFAULT_OUT = os.path.join(REPO, "docs-html")


def default_sources():
    out = sorted(os.path.join(REPO, f) for f in os.listdir(REPO)
                 if f.lower().endswith(".md"))
    pm = os.path.join(REPO, "program-manuals")
    if os.path.isdir(pm):
        out += sorted(os.path.join(pm, f) for f in os.listdir(pm) if f.lower().endswith(".md"))
    out.append(os.path.join(HERE, "CHANGELOG.md"))
    return [f for f in out if os.path.isfile(f)]


def github_slug(text):
    """GitHub's heading id: lower case, drop punctuation, spaces -> '-'."""
    s = text.strip().lower()
    s = re.sub(r"[^\w\- ]", "", s)
    return s.replace(" ", "-")


def make_md():
    md = MarkdownIt("commonmark", {"html": True, "typographer": False})
    md.enable(["table", "strikethrough"])
    md.use(anchors_plugin, min_level=1, max_level=6, slug_func=github_slug)
    return md


EXTERNAL = re.compile(r"^([a-z][a-z0-9+.-]*:|//|#)", re.I)


def fix_link(href, src_dir, out_dir, pages):
    """pages: abs .md path (lower case) -> abs .html path."""
    if not href or EXTERNAL.match(href):
        return href
    path, frag = (href.split("#", 1) + [""])[:2]
    target = os.path.normpath(os.path.join(src_dir, path.replace("/", os.sep)))
    page = pages.get(target.lower())
    if page:
        target = page
    rel = os.path.relpath(target, out_dir).replace(os.sep, "/")
    if path.endswith("/") and not rel.endswith("/"):
        rel += "/"
    return rel + ("#" + frag if frag else "")


def walk(tokens):
    for t in tokens:
        yield t
        if t.children:
            yield from walk(t.children)


CSS = """
:root { --bg:#fbfaf7; --fg:#1f1f1d; --muted:#6a6862; --line:#dedbd3; --code:#f1efe9;
        --accent:#2a5d8f; --side:#f3f1ec; }
@media (prefers-color-scheme: dark) {
  :root { --bg:#18191b; --fg:#e7e5e0; --muted:#9a978f; --line:#34363a; --code:#232528;
          --accent:#8ab6e3; --side:#1f2023; }
}
* { box-sizing: border-box; }
html { scroll-padding-top: 12px; }
body { margin: 0; background: var(--bg); color: var(--fg);
       font: 15px/1.6 system-ui, "Segoe UI", sans-serif; }
.wrap { display: flex; align-items: flex-start; }
nav.toc { position: sticky; top: 0; flex: 0 0 270px; height: 100vh; overflow-y: auto;
          padding: 18px 14px 30px 18px; background: var(--side); border-right: 1px solid var(--line);
          font-size: 13px; line-height: 1.4; }
nav.toc .home { display: block; margin-bottom: 10px; color: var(--muted); }
nav.toc ul { list-style: none; margin: 0; padding: 0; }
nav.toc li { margin: 3px 0; }
nav.toc li.l3 { padding-left: 14px; font-size: 12.5px; }
nav.toc a { color: var(--fg); text-decoration: none; }
nav.toc a:hover { color: var(--accent); }
main { flex: 1 1 auto; min-width: 0; max-width: 980px; padding: 24px 40px 60px; }
@media (max-width: 900px) { nav.toc { display: none; } main { padding: 16px 18px 40px; } }
@media print { nav.toc { display: none; } main { max-width: none; padding: 0; } }
h1, h2, h3, h4 { line-height: 1.25; margin: 1.6em 0 .5em; }
h1 { font-size: 1.9em; margin-top: .3em; padding-bottom: .25em; border-bottom: 1px solid var(--line); }
h2 { font-size: 1.45em; padding-bottom: .2em; border-bottom: 1px solid var(--line); }
h3 { font-size: 1.18em; }
a { color: var(--accent); }
code, pre { font-family: ui-monospace, "Cascadia Mono", Consolas, monospace; font-size: 13px; }
code { background: var(--code); padding: .1em .35em; border-radius: 4px; }
pre { background: var(--code); padding: 12px 14px; border-radius: 6px; overflow-x: auto;
      line-height: 1.45; }
pre code { background: none; padding: 0; }
table { border-collapse: collapse; margin: 1em 0; display: block; overflow-x: auto; }
th, td { border: 1px solid var(--line); padding: 5px 10px; vertical-align: top; }
th { background: var(--code); text-align: left; }
blockquote { margin: 1em 0; padding: 0 1em; color: var(--muted); border-left: 3px solid var(--line); }
hr { border: 0; border-top: 1px solid var(--line); margin: 2em 0; }
img { max-width: 100%; }
.foot { margin-top: 3em; color: var(--muted); font-size: 12.5px; }
"""


def page_html(title, body, toc, home):
    nav = ""
    if toc:
        items = "".join(f'<li class="l{lvl}"><a href="#{html.escape(i)}">{html.escape(t)}</a></li>'
                        for lvl, i, t in toc)
        homelink = f'<a class="home" href="{home}">&larr; All documents</a>' if home else ""
        nav = f'<nav class="toc" aria-label="Contents">{homelink}<ul>{items}</ul></nav>'
    return (f'<!DOCTYPE html>\n<html lang="en">\n<head>\n<meta charset="utf-8">\n'
            f'<meta name="viewport" content="width=device-width, initial-scale=1">\n'
            f'<title>{html.escape(title)}</title>\n<style>{CSS}</style>\n</head>\n<body>\n'
            f'<div class="wrap">{nav}<main>\n{body}'
            f'<p class="foot">Generated from the Markdown source by md2html.py.</p>\n'
            f'</main></div>\n</body>\n</html>\n')


def convert(md, src, out_path, pages, home):
    with open(src, encoding="utf-8-sig") as f:
        text = f.read()
    env = {}
    tokens = md.parse(text, env)
    src_dir, out_dir = os.path.dirname(src), os.path.dirname(out_path)
    for t in walk(tokens):
        if t.type == "link_open":
            t.attrSet("href", fix_link(t.attrGet("href"), src_dir, out_dir, pages))
        elif t.type == "image":
            t.attrSet("src", fix_link(t.attrGet("src"), src_dir, out_dir, pages))
    title, toc = None, []
    for i, t in enumerate(tokens):
        if t.type == "heading_open":
            lvl = int(t.tag[1])
            txt = "".join(c.content for c in (tokens[i + 1].children or [])
                          if c.type in ("text", "code_inline"))
            if lvl == 1 and title is None:
                title = txt
            if lvl in (2, 3):
                toc.append((lvl, t.attrGet("id"), txt))
    body = md.renderer.render(tokens, md.options, env)
    title = title or os.path.splitext(os.path.basename(src))[0]
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(page_html(title, body, toc if len(toc) > 2 else [], home))
    return title


def write_index(path, entries):
    rows = "".join(f'<li><a href="{html.escape(h)}">{html.escape(n)}</a>'
                   f' <span style="color:var(--muted)">&mdash; {html.escape(t)}</span></li>'
                   for n, h, t in entries)
    body = f"<h1>CPMEMU documents</h1>\n<ul>{rows}</ul>\n"
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(page_html("CPMEMU documents", body, [], None))


def main():
    ap = argparse.ArgumentParser(description="Markdown -> standalone HTML")
    ap.add_argument("files", nargs="*")
    ap.add_argument("-o", "--out", help="output folder (default docs-html\\)")
    ap.add_argument("--beside", action="store_true", help="write each .html next to its .md")
    ap.add_argument("--index", action="store_true", help="also write index.html")
    a = ap.parse_args()

    srcs = [os.path.abspath(f) for f in a.files] or default_sources()
    if not a.files:
        a.index = True
    missing = [f for f in srcs if not os.path.isfile(f)]
    if missing:
        sys.stderr.write("md2html: no such file: " + ", ".join(missing) + "\n")
        return 2
    out_dir = None if a.beside else os.path.abspath(a.out or DEFAULT_OUT)

    def out_for(src):
        name = os.path.splitext(os.path.basename(src))[0] + ".html"
        return os.path.join(os.path.dirname(src) if a.beside else out_dir, name)

    pages = {s.lower(): out_for(s) for s in srcs}
    seen = {}
    for s in srcs:
        o = out_for(s).lower()
        if o in seen:
            sys.stderr.write(f"md2html: {s} and {seen[o]} would both write {out_for(s)}\n")
            return 2
        seen[o] = s
    index_path = os.path.join(os.path.dirname(out_for(srcs[0])) if a.beside else out_dir,
                              "index.html") if a.index else None

    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
    md = make_md()
    entries = []
    for s in srcs:
        o = out_for(s)
        home = os.path.relpath(index_path, os.path.dirname(o)).replace(os.sep, "/") if index_path else None
        title = convert(md, s, o, pages, home)
        entries.append((os.path.basename(o), os.path.relpath(o, os.path.dirname(index_path or o))
                        .replace(os.sep, "/"), title))
        print(f"  {os.path.relpath(s, REPO) if s.startswith(REPO) else s} -> {os.path.basename(o)}")
    if index_path:
        write_index(index_path, entries)
        print(f"  index -> {index_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
