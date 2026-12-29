# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the owner's outfit and teleport callbacks without a simulator."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def extract(out):
    trace = VIEWER / 'llselfattachmenttrace.h'
    print(f'#line 1 "{trace.as_posix()}"', file=out)
    for line in trace.read_text(encoding='utf-8-sig').splitlines():
        if not line.startswith('#include "'):
            print(line, file=out)

    header = VIEWER / 'llattachmentsmgr.h'
    print(f'#line 1 "{header.as_posix()}"', file=out)
    for line in header.read_text(encoding='utf-8-sig').splitlines():
        # Substitute viewer services and expose state for assertions in this translation unit.
        if line.startswith('#include "'):
            line = ''
        if line in ('private:', 'protected:'):
            line = 'public:'
        print(line, file=out)

    def sections(filename, *ranges):
        path = VIEWER / filename
        text = path.read_text(encoding='utf-8-sig')
        print(text[:text.index('*/') + 2], file=out)
        for first, stop in ranges:
            begin = text.index(first)
            end = text.index(stop, begin) if stop else len(text)
            line = text.count('\n', 0, begin) + 1
            print(f'#line {line} "{path.as_posix()}"', file=out)
            print(text[begin:end], file=out)

    sections('llattachmentsmgr.cpp',
             ('const F32 COF_LINK_BATCH_TIME', 'void LLAttachmentsMgr::detachPhantomByUser('),
             ('bool LLAttachmentsMgr::detachAttachmentByItem(', None))
    sections('llappearancemgr.cpp',
             ('void LLAppearanceMgr::registerAttachment(', 'bool LLAppearanceMgr::getIsInCOF('))
    sections('llviewerobject.cpp',
             ('void LLSelfAttachmentTrace::metadata(', 'void LLViewerObject::setNameValueList('))


def main():
    scratch = REPO / '.fixture-tmp'
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='outfit-delivery-') as name:
        work = Path(name)
        with (work / 'outfit.inc').open('w', encoding='utf-8') as inc:
            extract(inc)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        exe = work / 'outfit_delivery.exe'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX', '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'outfit_delivery.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
