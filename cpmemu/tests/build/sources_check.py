"""sources_check.py - the Linux CMake build and the Windows build.bat files
must compile the same sources (LINUX_PORT.md section 7, decision D4).

Compares, as sets, each CMakeLists.txt source list with the .c files its
build.bat compiles. A Windows file named *_win.c matches a Linux *_posix.c.

    python cpmemu/tests/build/sources_check.py [CMakeLists.txt]

Exit 0 when they match, 1 with the differences listed otherwise.
"""
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent.parent

# (CMake list names, the build.bat whose cl line they mirror)
PAIRS = [
    (("CPMEMU_SOURCES", "FIFC_SOURCES"),   "cpmemu/build.bat"),
    (("CPMEMUTK_SOURCES", "FIFC_SOURCES"), "cpmemu/build-tk.bat"),
]


def canon(name: str) -> str:
    """src/tty_posix.c and src\\tty_win.c both become tty.c."""
    name = name.replace("\\", "/")
    name = re.sub(r"^(\.\./)?(src/|fifc/)", "", name)
    return re.sub(r"_(win|posix)\.c$", ".c", name)


def cmake_lists(text: str) -> dict:
    out = {}
    for m in re.finditer(r"set\((\w+_SOURCES)\s+(.*?)\)", text, re.S):
        out[m.group(1)] = {canon(t) for t in m.group(2).split()}
    return out


def bat_sources(path: pathlib.Path) -> set:
    text = path.read_text(encoding="utf-8", errors="replace")
    toks = re.findall(r"(?:\.\.\\fifc\\|src\\)[\w\\.-]+\.c", text)
    return {canon(t) for t in toks}


def main() -> int:
    cm = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else REPO / "CMakeLists.txt"
    lists = cmake_lists(cm.read_text(encoding="utf-8"))
    bad = 0
    for names, bat in PAIRS:
        want = bat_sources(REPO / bat)
        have = set().union(*(lists.get(n, set()) for n in names))
        if want != have:
            bad = 1
            print(f"sources: {bat} and CMakeLists.txt {'+'.join(names)} differ:")
            for f in sorted(want - have):
                print(f"  only in {bat}: {f}")
            for f in sorted(have - want):
                print(f"  only in CMakeLists.txt: {f}")
    if not bad:
        print(f"sources: CMakeLists.txt matches {', '.join(b for _, b in PAIRS)}")
    return bad


if __name__ == "__main__":
    sys.exit(main())
