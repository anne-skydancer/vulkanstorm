# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the region cache visitor and request builder against offline fixtures."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
REGION = REPO / 'indra' / 'newview' / 'llviewerregion.cpp'


def main():
    scratch = REPO / '.fixture-tmp'
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='attachment-batches-') as name:
        work = Path(name)
        source = REGION.read_text(encoding='utf-8-sig')
        with (work / 'batches.inc').open('w', encoding='utf-8') as inc:
            print(source[:source.index('*/') + 2], file=inc)
            for method in ('visitAttachmentPairs', 'addCacheMiss', 'addCacheMissFull', 'requestCacheMisses'):
                start = source.index('LLViewerRegion::' + method + '(')
                start = source.rfind('\n', 0, start) + 1
                end = source.index('\n}', start) + 2
                line = source.count('\n', 0, start) + 1
                print(f'#line {line} "{REGION.as_posix()}"', file=inc)
                print(source[start:end], file=inc)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        exe = work / 'attachment_batches.exe'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX', '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'attachment_batches.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
