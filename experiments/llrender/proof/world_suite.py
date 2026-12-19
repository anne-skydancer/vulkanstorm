# SPDX-License-Identifier: GPL-3.0-or-later
"""M4 host contracts. Optional private M1LT replay and native GL controls."""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
TMP = REPO / '.fixture-tmp/m01'
OUT = HERE.parent / 'evidence/world-suite.json'
TESTS = ('texture_stream', 'world_draws', 'world_extract', 'world_submission', 'world_history',
         'world_proxy', 'light_work')
SOURCE = ('core/scene_lists.h', 'core/resources.h', 'core/frame_plan.h', 'core/view_family.h',
          'core/presentation.h', 'core/lamp_plan.h', 'core/material_family.h', 'core/texture_stream.h',
          'core/world_draws.h', 'core/world_submission.h', 'core/world_history.h', 'core/world_proxy.h',
          'core/light_work.h',
          'adapters/scene_extract.h', 'adapters/world_extract.h')
FIELDS = ('displays', 'lamp_submissions', 'observed_faces', 'complete_faces', 'shared_second_view')
LINE = re.compile(r'M1LT displays (\d+), lamp submissions (\d+), observed faces (\d+), '
                  r'complete faces (\d+), shared second view (\d+)')


def compile_and_run(name, work, extra):
    exe = work / (name + ('.exe' if os.name == 'nt' else ''))
    subprocess.run(['g++', '-std=c++20', '-Wall', '-Wextra', '-Werror', '-O2',
                    HERE / (name + '_test.cpp'), '-o', exe], cwd=work, check=True)
    lines = subprocess.check_output([exe, *extra], cwd=work, timeout=180, text=True).splitlines()
    if len(lines) != 1 + len(extra) or not lines[0]:
        raise RuntimeError('missing or unexpected output in ' + name)
    print(name, lines[0], flush=True)
    return lines


def host(layouts):
    sources = [Path(__file__).resolve(), REPO / 'indra/newview/render_extract/scene.h']
    sources.extend(HERE.parent / path for path in SOURCE)
    sources.extend(HERE / (name + '_test.cpp') for name in TESTS)
    hashes = {p.relative_to(REPO).as_posix(): sha256(p.read_bytes().replace(b'\r\n', b'\n')).hexdigest()
              for p in sources}
    tests = {}
    records = {}
    with tempfile.TemporaryDirectory(dir=TMP, prefix='world-suite-') as name:
        for subject in TESTS:
            extra = layouts if subject == 'light_work' else []
            status, *rows = compile_and_run(subject, Path(name), extra)
            tests[subject] = status
            for file, line in zip(extra, rows, strict=True):
                match = LINE.fullmatch(line)
                key = sha256(file.read_bytes()).hexdigest()
                if not match or key in records:
                    raise RuntimeError('invalid or duplicate layout replay')
                records[key] = dict(zip(FIELDS, map(int, match.groups()), strict=True))
    result = dict(spdx='GPL-3.0-or-later', source_sha256_lf=hashes, controls=tests)
    if records:
        totals = {k: sum(row[k] for row in records.values()) for k in FIELDS}
        print('M1LT', totals, flush=True)
        result['private_layouts'] = dict(sha256=records, totals=totals,
            scope='Recorded light identities within each display, layout and aperture. The second consumer '
                  'is synthetic and traverses the reverse order. No observed caster, visibility or speed claim.')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('layouts', type=Path, nargs='*', help='Optional M1LT v1 layouts.bin files')
    parser.add_argument('--gpu', action='store_true', help='Also run the three native Windows GL controls')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--record', action='store_true', help='Write host evidence including the private replay')
    mode.add_argument('--verify', action='store_true', help='Compare the requested host controls to recorded evidence')
    args = parser.parse_args()
    if args.record and not args.layouts:
        parser.error('Recording the complete host receipt requires the M1LT inputs')
    TMP.mkdir(parents=True, exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = os.environ['TMPDIR'] = str(TMP)
    result = host([p.resolve(strict=True) for p in args.layouts])
    if args.verify:
        expected = json.loads(OUT.read_bytes())
        if not args.layouts:
            expected.pop('private_layouts', None)
        if expected != result:
            raise SystemExit('World host evidence differs')
    if args.gpu:
        for script in ('texture_stream', 'material_family', 'world_replay'):
            options = [] if script == 'world_replay' else ['--verify']
            subprocess.run([sys.executable, '-B', HERE / (script + '.py'), *options], cwd=REPO, check=True)
    if args.record:
        OUT.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    print('PASS M4 host' + (' and GL' if args.gpu else ''))


if __name__ == '__main__':
    main()
