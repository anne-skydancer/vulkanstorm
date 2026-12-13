# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Every XML file the viewer reads at run time is well-formed.

No compiler reads the XUI, settings or character files, so a broken one (an
extra quote, an unclosed tag) builds green and only fails when the viewer
parses it: a floater or panel that does not open, settings that do not load.
This parses each of them with expat, which is as strict as the viewer's own
parser about well-formedness, and fails with file, line and column.

    python3 scripts/tests/ci_xui_wellformed.py              # check the tree
    python3 scripts/tests/ci_xui_wellformed.py --selftest   # check the checker
"""
from pathlib import Path
import sys
import xml.parsers.expat

ROOT = Path(__file__).resolve().parents[2]
# The folders whose XML the viewer loads: skins (XUI, colours, textures lists),
# app_settings (settings, keys, shaders lists) and character (avatar definitions).
FOLDERS = ("indra/newview/skins", "indra/newview/app_settings", "indra/newview/character")


def parse_error(data: bytes):
    """None if data is well-formed XML, else (line, column, message)."""
    parser = xml.parsers.expat.ParserCreate()
    try:
        parser.Parse(data, True)
    except xml.parsers.expat.ExpatError as error:
        return (error.lineno, error.offset + 1, xml.parsers.expat.ErrorString(error.code))
    return None


def check_tree(root: Path) -> int:
    count = 0
    failures = []
    for folder in FOLDERS:
        base = root / folder
        if not base.is_dir():
            failures.append(f"{folder}: folder missing")
            continue
        for path in sorted(base.rglob("*.xml")):
            count += 1
            error = parse_error(path.read_bytes())
            if error:
                line, column, message = error
                failures.append(f"{path.relative_to(root).as_posix()}:{line}:{column}: {message}")
    for failure in failures:
        print(f"::error::{failure}")
    print(f"{count} XML files parsed, {len(failures)} not well-formed")
    if count == 0:
        print("::error::no XML files found")
        return 1
    return 1 if failures else 0


def selftest() -> int:
    good = b'<panel><combo_box name="a" tool_tip="Text."></combo_box></panel>'
    # the #636 mistake: an extra quote closing the tool_tip attribute
    bad = b'<panel><combo_box name="a" tool_tip="Text."">\n</combo_box></panel>'
    unclosed = b'<panel><button name="b"></panel>'
    ok = parse_error(good) is None and parse_error(bad) is not None and parse_error(unclosed) is not None
    print("selftest", "passed" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(selftest() if "--selftest" in sys.argv[1:] else check_tree(ROOT))
