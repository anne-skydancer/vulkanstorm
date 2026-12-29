# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise cached-child delivery from decoded parent IDs to drawable activation."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def extract(work, read=lambda name: (VIEWER / name).read_text(encoding='utf-8-sig')):
    region = read('llviewerregion.cpp')
    cache = read('llvocache.cpp')
    header = read('llvocache.h')
    drawable = read('lldrawable.cpp')

    def section(text, start, end):
        first = text.index(start)
        return text[first:text.index(end, first)]

    def method(text, signature):
        return section(text, signature, '\n}') + '\n}\n'

    def write(name, data, source):
        license_text = source[:source.index('*/') + 2]
        (work / name).write_text(license_text + '\n' + data, encoding='utf-8')

    states = section(header[header.index('class LLVOCacheEntry\n'):], 'enum\n', '};') + '};\n'
    states += '\n'.join(line for line in header.splitlines()
                        if 'bool isState(U32 state)' in line or 'getState() const' in line)
    write('states.inc', states + '\n', header)
    write('pair.inc', section(header, 'void setValid(bool valid = true)', 'void setUpdateFlags('), header)
    write('activate.inc', section(drawable, 'getRegion()->addActiveCacheEntry(vo_entry);',
                                  'llassert(!vo_entry->getGroup());'), drawable)
    message = read('llviewermessage.cpp')
    kill = method(message, 'void process_kill_object(')
    write('unmapped.inc', section(kill, 'if (id == LLUUID::null)', 'if (id == gAgentID)'), message)
    write('children.inc', ''.join(method(cache, sig) for sig in (
        'bool LLVOCacheEntry::acceptCachePacket(', 'void LLVOCacheEntry::setParentID(',
        'void LLVOCacheEntry::removeAllChildren(',
        'void LLVOCacheEntry::addChild(', 'void LLVOCacheEntry::removeChild(',
        'LLVOCacheEntry* LLVOCacheEntry::getChild(')), cache)
    write('region.inc', ''.join(method(region, sig) for sig in (
        'static void recordCacheReceipt(', 'void LLViewerRegion::addVisibleChildCacheEntry(',
        'void LLViewerRegion::addActiveCacheEntry(',
        'void LLViewerRegion::decodeBoundingInfo(', 'void LLViewerRegion::findOrphans(',
        'void LLViewerRegion::unlinkCachedChild(', 'void LLViewerRegion::killCacheEntry(LLVOCacheEntry*',
        'void LLViewerRegion::cancelPendingChild(', 'void LLViewerRegion::addToCreatedList(',
        'bool LLViewerRegion::retireReplacedEntry(', 'bool LLViewerRegion::updateCacheEntry(',
        'LLViewerRegion::eCacheUpdateResult LLViewerRegion::cacheFullUpdate(LLDataPackerBinaryBuffer',
        'bool LLViewerRegion::probeCache(',
        'LLVOCacheEntry* LLViewerRegion::getCacheEntry(',
        'bool LLViewerRegion::isNonCacheableObjectCreated(')), region)


def main():
    scratch = Path(os.environ.get('TMPDIR') or REPO / '.fixture-tmp')
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='cached-child-') as name:
        work = Path(name)
        extract(work)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        exe = work / 'cached_child.exe'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX',
                     '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'cached_child.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
