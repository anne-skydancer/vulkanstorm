# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the actual region cache admission loop without a simulator or viewer."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def extract(work):
    region = (VIEWER / 'llviewerregion.cpp').read_text(encoding='utf-8-sig')
    cache = (VIEWER / 'llvocache.cpp').read_text(encoding='utf-8-sig')
    header = (VIEWER / 'llvocache.h').read_text(encoding='utf-8-sig')

    def licensed(text):
        return text[:text.index('*/') + 2] + '\n'

    def methods(text, names):
        result = licensed(text)
        for signature in names:
            start = text.index(signature)
            result += text[start:text.index('\n}', start) + 2] + '\n'
        return result

    start = header.index('    enum\n', header.index('class LLVOCacheEntry\n'))
    end = header.index('\n    };', header.index('    struct CompareVOCacheEntry', start)) + 7
    method = header.index('    void setActiveParentID(')
    method_end = header.index('\n    }', method) + 6
    (work / 'states.inc').write_text(licensed(header) + header[start:end] + '\n' +
                                     header[method:method_end] + '\n', encoding='utf-8')
    start = region.index('    LLVOCacheEntry::vocache_entry_map_t   mCacheMap;')
    end = region.index('\n', region.index(' mWaitingList;', start))
    (work / 'queues.inc').write_text(licensed(region) + region[start:end] + '\n', encoding='utf-8')
    (work / 'admission.inc').write_text(methods(cache, [
        'void LLVOCacheEntry::setParentID(', 'void LLVOCacheEntry::removeAllChildren(',
        'void LLVOCacheEntry::removeChild(', 'void LLVOCacheEntry::setState(', 'void LLVOCacheEntry::addChild(',
        'LLVOCacheEntry* LLVOCacheEntry::getChild(', 'void LLVOCachePartition::setCullHistory(',
    ]) + methods(region, [
        'LLVOCacheEntry* LLViewerRegion::getCacheEntry(', 'bool LLViewerRegion::addVisibleGroup(',
        'void LLViewerRegion::decodeBoundingInfo(', 'void LLViewerRegion::killCacheEntry(LLVOCacheEntry*',
        'void LLViewerRegion::killCacheEntry(U32',
        'void LLViewerRegion::addActiveCacheEntry(', 'void LLViewerRegion::addVisibleChildCacheEntry(',
        'U32 LLViewerRegion::admissionAge(', 'bool LLViewerRegion::updateVisibleEntries(',
        'void LLViewerRegion::createVisibleObjects(', 'LLViewerObject* LLViewerRegion::addNewObject(',
        'void LLViewerRegion::idleUpdate(', 'void LLViewerRegion::lightIdleUpdate(',
        'void LLViewerRegion::clearVOCacheFromMemory(',
    ]), encoding='utf-8')


def main():
    scratch = Path(os.environ.get('TMPDIR') or REPO / '.fixture-tmp')
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='scene-admission-') as name:
        work = Path(name)
        extract(work)
        exe = work / 'scene_admission.exe'
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++17', '/O2', '/EHsc', '/W4', '/WX',
                     '/I' + name, '/I' + str(VIEWER), '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                     '-I', name, '-I', VIEWER, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'scene_admission.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
