"""sources_check.py - the Linux CMake build and the Windows build.bat files
must compile the same sources (LINUX_PORT.md section 7, decision D4).

Compares, as sets, each CMakeLists.txt source list with the .c files its
build.bat compiles. A Windows file named *_win.c matches a Linux *_posix.c.
The display programs' display_target(<name> ...) lines are checked against
<name>/build.bat the same way.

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
    (("PROFILE_EDITOR_SOURCES",),          "profile-editor/build.bat"),
    (("PXSCONV_SOURCES",),                 "pxsconv/build.bat"),
]


def canon(name: str) -> str:
    """src/tty_posix.c and src\\tty_win.c both become tty.c; so do
    ../cpmemu/src/tty_posix.c and ../fifc/tty.c."""
    name = name.replace("\\", "/")
    name = re.sub(r"^(?:\.\./)*(?:[\w-]+/)?(src/|fifc/)", "", name)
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


def display_targets(text: str) -> dict:
    out = {}
    for m in re.finditer(r"display_target\(([\w-]+)\s+(.*?)\)", text, re.S):
        out[m.group(1)] = {canon(t) for t in m.group(2).split()}
    return out


def compare(want: set, have: set, bat: str, what: str) -> int:
    if want == have:
        return 0
    print(f"sources: {bat} and CMakeLists.txt {what} differ:")
    for f in sorted(want - have):
        print(f"  only in {bat}: {f}")
    for f in sorted(have - want):
        print(f"  only in CMakeLists.txt: {f}")
    return 1


def main() -> int:
    cm = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else REPO / "CMakeLists.txt"
    text = cm.read_text(encoding="utf-8")
    lists = cmake_lists(text)
    bad = 0
    checked = []
    for names, bat in PAIRS:
        have = set().union(*(lists.get(n, set()) for n in names))
        bad |= compare(bat_sources(REPO / bat), have, bat, "+".join(names))
        checked.append(bat)
    displays = display_targets(text)
    if not displays:
        print("sources: no display_target() lines found in CMakeLists.txt")
        bad = 1
    for name, have in sorted(displays.items()):
        bat = f"{name}/build.bat"
        bad |= compare(bat_sources(REPO / bat), have, bat, f"display_target({name})")
        checked.append(bat)
    if not bad:
        print(f"sources: CMakeLists.txt matches {', '.join(checked)}")
    return bad


if __name__ == "__main__":
    sys.exit(main())
