# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the viewer tracker and its bounded startup observers offline."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def main():
    scratch = REPO / '.fixture-tmp'
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='attachment-delivery-') as name:
        work = Path(name)
        with (work / 'delivery.inc').open('w', encoding='utf-8') as inc:
            for suffix in ('.h', '.cpp'):
                path = VIEWER / ('llattachmentdelivery' + suffix)
                print(f'#line 1 "{path.as_posix()}"', file=inc)
                for line in path.read_text(encoding='utf-8-sig').splitlines():
                    print('' if line.startswith(('#include "', '#pragma once')) else line, file=inc)
        # Exercise the actual early decoder hooks as well as the tracker.
        listing = (VIEWER / 'llviewerobjectlist.cpp').read_text(encoding='utf-8-sig')
        first = listing.index('bool LLViewerObjectList::matchesAttachmentSlot(')
        end = listing.index('void LLViewerObjectList::getUUIDFromLocal(', first)
        (work / 'slot.inc').write_text(listing[:listing.index('*/') + 2] + '\n' +
                                       listing[first:end], encoding='utf-8')
        region = (VIEWER / 'llviewerregion.cpp').read_text(encoding='utf-8-sig')
        first = region.index('bool LLViewerRegion::visitAttachmentPairs(')
        end = region.index('\n}', first) + 2
        (work / 'visitor.inc').write_text(region[:region.index('*/') + 2] + '\n' +
                                          region[first:end], encoding='utf-8')
        # Exercise the actual mode posting, crossing and menu state transitions.
        agent = (VIEWER / 'llagent.cpp').read_text(encoding='utf-8-sig')
        with (work / 'interest.inc').open('w', encoding='utf-8') as inc:
            inc.write(agent[:agent.index('*/') + 2] + '\n')
            inc.write(agent[agent.index('bool LLAgent::wants360('):
                            agent.index('bool LLAgent::requestPostCapability(')])
            inc.write('void LLAgent::enter(LLViewerRegion* regionp)\n{\n')
            first = agent.index('    auto* previous = mRegionp;')
            inc.write(agent[first:agent.index('    // TODO - most of what follows', first)])
            inc.write('}\n')
            inc.write(region[:region.index('*/') + 2] + '\n')
            first = region.index('    if (!mAlive ||', region.index('void LLViewerRegion::updateNetStats('))
            inc.write('void LLViewerRegion::circuitLive()\n{\n' +
                      region[first:region.index('    mDeltaTime = dt;', first)] + '}\n')
            first = region.index('    if (!mImpl->mInterestPost.isDead()', region.index('void LLViewerRegion::setSeedCapability('))
            inc.write('void LLViewerRegion::replaceSeed()\n{\n' +
                      region[first:region.index('    mImpl->mCapabilities.clear();', first)] + '}\n')
            inc.write(region[region.index('bool LLViewerRegion::interestList360Ready('):
                             region.index('void LLViewerRegion::resetInterestList()')])
        cache = (VIEWER / 'llvocache.h').read_text(encoding='utf-8-sig')
        first = cache.index('void setValid(bool valid = true)')
        end = cache.index('void setUpdateFlags(', first)
        (work / 'pair.inc').write_text(cache[:cache.index('*/') + 2] + '\n' +
                                       cache[first:end], encoding='utf-8')

        def extract(filename, begin, end):
            first = listing.index(begin, listing.index('void LLViewerObjectList::processObjectUpdate('))
            body = listing[first:listing.index(end, first)]
            (work / filename).write_text(listing[:listing.index('*/') + 2] + '\n' + body, encoding='utf-8')

        extract('compressed.inc', 'const bool got_id = compressed_dp.', 'if (pcode == 0)')
        extract('ordinary.inc', 'mesgsys->getUUIDFast(_PREHASH_ObjectData, _PREHASH_FullID, fullid, i);',
                'LL_DEBUGS("ObjectUpdate") << "Full Update, obj "')
        extract('admit.inc', 'if (update_cache && !regionp->updateCacheEntry(', '// This looks like it will break')
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        for stem in ('attachment_delivery', 'attachment_intake', 'attachment_traffic', 'attachment_presentation',
                     'attachment_timing'):
            exe = work / (stem + '.exe')
            if Path(cc).stem.lower() in ('cl', 'clang-cl'):
                flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX', '/I' + name, '/Fe:' + str(exe)]
            else:
                flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
            subprocess.run([cc, *flags, HERE / (stem + '.cpp')], check=True, cwd=work, env=env)
            subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
