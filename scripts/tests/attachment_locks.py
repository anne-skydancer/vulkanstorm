# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay RLVa locked-point registration using the viewer's watchdog methods."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def extract(out):
    def sections(filename, *ranges):
        path = VIEWER / filename
        text = path.read_text(encoding='utf-8-sig')
        print(text[:text.index('*/') + 2], file=out)
        for first, stop in ranges:
            begin = text.index(first)
            end = text.index(stop, begin)
            print(f'#line {text.count(chr(10), 0, begin) + 1} "{path.as_posix()}"', file=out)
            print(text[begin:end], file=out)

    sections('rlvlocks.h', ('class RlvAttachmentLockWatchdog :', '// RlvWearableLocks class declaration'))
    sections('rlvlocks.cpp',
             ('bool RlvAttachmentLockWatchdog::RlvWearInfo::isAddLockedAttachPt(',
              'void RlvAttachmentLockWatchdog::RlvWearInfo::dumpInstance('),
             ('void RlvAttachmentLockWatchdog::detach(', '// RlvWearableLocks member functions'))


def main():
    scratch = REPO / '.fixture-tmp'
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='attachment-locks-') as name:
        work = Path(name)
        with (work / 'watchdog.inc').open('w', encoding='utf-8') as inc:
            extract(inc)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        exe = work / 'attachment_locks.exe'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX', '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'attachment_locks.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
