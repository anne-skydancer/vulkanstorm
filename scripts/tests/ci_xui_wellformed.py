# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Every XML file the viewer reads at run time is well-formed.

No compiler reads the XUI, settings, character or font files, so a broken one
(an extra quote, an unclosed tag) builds green and only fails when the viewer
parses it: a floater or panel that does not open, settings or fonts that do not
load. This parses each of them with expat, the parser the viewer uses
(llxml, llui, llsdserialize_xml), and fails with file, line and column.

It checks well-formedness only, plus the declared encoding: the viewer's expat
has no unknown-encoding handler, so it reads UTF-8, UTF-16, ISO-8859-1 and
US-ASCII and nothing else (Python's expat would accept more through its codecs).
What the viewer checks after parsing (LLSD structure, XUI attributes) is not
checked here.

    python3 scripts/tests/ci_xui_wellformed.py              # check the tree
    python3 scripts/tests/ci_xui_wellformed.py --selftest   # check the checker
"""
from pathlib import Path
import re
import sys
import tempfile
import xml.parsers.expat

ROOT = Path(__file__).resolve().parents[2]
# The folders whose XML the viewer loads: skins (XUI, colours, textures lists), app_settings (settings, keys,
# shader lists), character (avatar definitions) and fonts (LLFontRegistry).
FOLDERS = ("indra/newview/skins", "indra/newview/app_settings", "indra/newview/character", "indra/newview/fonts")
# the encodings expat knows without an unknown-encoding handler, which the viewer does not install
VIEWER_ENCODINGS = {"utf-8", "utf-16", "iso-8859-1", "us-ascii"}
DECLARED_ENCODING = re.compile(rb'\s*<\?xml[^>]*?\bencoding\s*=\s*["\']([^"\']+)["\']')


def parse_error(data: bytes):
    """None if the viewer can parse data, else (line, column, message); the column counts from 1."""
    declared = DECLARED_ENCODING.match(data)
    if declared:
        encoding = declared.group(1).decode("ascii", "replace")
        if encoding.lower() not in VIEWER_ENCODINGS:
            return (1, declared.start(1) + 1, f"encoding {encoding!r} is not one the viewer can read")
    parser = xml.parsers.expat.ParserCreate()
    try:
        parser.Parse(data, True)
    except xml.parsers.expat.ExpatError as error:
        return (error.lineno, error.offset + 1, xml.parsers.expat.ErrorString(error.code))
    except (LookupError, ValueError) as error:
        return (1, 1, str(error))
    return None


def check_tree(root: Path) -> int:
    """0 when every file parses and every folder has XML files, else 1; prints one annotation per problem."""
    total = 0
    failures = []
    for folder in FOLDERS:
        base = root / folder
        files = sorted(base.rglob("*.xml")) if base.is_dir() else []
        if not files:
            # a moved or emptied folder would otherwise pass with nothing checked
            failures.append(f"::error::{folder}: no XML files found")
            continue
        total += len(files)
        for path in files:
            error = parse_error(path.read_bytes())
            if error:
                line, column, message = error
                failures.append(f"::error file={path.relative_to(root).as_posix()},line={line},col={column}::{message}")
    for failure in failures:
        print(failure)
    print(f"{total} XML files parsed, {len(failures)} problems")
    return 1 if failures else 0


def selftest() -> int:
    good = b'<?xml version="1.0" encoding="utf-8" standalone="yes" ?>\n<panel><combo_box name="a" tool_tip="Text."/></panel>'
    # the #636 mistake: an extra quote after the tool_tip attribute's value (column 44, counted from 1)
    bad = b'<panel><combo_box name="a" tool_tip="Text."">\n</combo_box></panel>'
    cases = [
        ("well-formed", parse_error(good), None),
        ("extra quote", parse_error(bad), (1, 44, "not well-formed (invalid token)")),
        ("unclosed tag", parse_error(b'<panel><button name="b"></panel>') is not None, True),
        ("windows-1252 refused", parse_error(b'<?xml version="1.0" encoding="windows-1252"?><a/>') is not None, True),
        ("unknown encoding refused", parse_error(b'<?xml version="1.0" encoding="bogus"?><a/>') is not None, True),
        ("us-ascii accepted", parse_error(b'<?xml version="1.0" encoding="US-ASCII"?><a/>'), None),
    ]
    with tempfile.TemporaryDirectory() as temp:
        tree = Path(temp)
        for folder in FOLDERS:
            (tree / folder).mkdir(parents=True)
            (tree / folder / "ok.xml").write_bytes(good)
        cases.append(("good tree", check_tree(tree), 0))
        (tree / FOLDERS[0] / "broken.xml").write_bytes(bad)
        cases.append(("one bad file", check_tree(tree), 1))
        (tree / FOLDERS[0] / "broken.xml").unlink()
        (tree / FOLDERS[3] / "ok.xml").unlink()
        cases.append(("empty folder", check_tree(tree), 1))
    failed = [f"{name}: got {got!r}, expected {expected!r}" for name, got, expected in cases if got != expected]
    for failure in failed:
        print(f"::error::selftest {failure}")
    print("selftest", "FAILED" if failed else "passed")
    return 1 if failed else 0


if __name__ == "__main__":
    arguments = sys.argv[1:]
    if arguments not in ([], ["--selftest"]):
        sys.exit(f"usage: {Path(sys.argv[0]).name} [--selftest]")
    sys.exit(selftest() if arguments else check_tree(ROOT))
