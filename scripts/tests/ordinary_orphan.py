# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the viewer's ordinary parenting decisions and orphan bookkeeping."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def extract(work):
    objects = (VIEWER / 'llviewerobject.cpp').read_text(encoding='utf-8-sig')
    listing = (VIEWER / 'llviewerobjectlist.cpp').read_text(encoding='utf-8-sig')

    def section(source, start, end):
        first = source.index(start)
        return source[first:source.index(end, first)]

    def write(name, source, body):
        header = source[:source.index('*/') + 2]
        (work / name).write_text(header + '\n' + body + '\n', encoding='utf-8')

    write('orphan.inc', listing, section(listing, 'void LLViewerObjectList::cancelOrphan(',
                                         'LLDebugBeacon::~LLDebugBeacon('))
    write('cleanup.inc', listing, section(listing, 'void LLViewerObjectList::cleanupReferences(',
                                          'bool LLViewerObjectList::killObject('))
    update = section(objects, 'U32 LLViewerObject::processUpdateMessage(', '    // Set the change flags for scale')
    write('metadata.inc', objects, section(update, '    const U32 packet_id = mesgsys ?', '    if (cur_parentp)')
          + section(update, '        // A CRC-only reannouncement', '        switch(update_type)'))
    visit = section(objects, 'void LLViewerObject::setRegion(', '    mRegionp = regionp;')
    write('visit.inc', objects, section(visit, '    if(regionp != mRegionp)', '        if (mAttachmentItemID.isNull()') + '    }')
    parenting = section(update, '    const U32 packet_id = mesgsys ?', '    const bool accept_state =')
    parenting += section(update, '    // Fix object parenting.', '    new_rot.normQuat();')
    # Omit only ping interpolation between parenting and the subsequent packet check.
    parenting += update[update.index('    // Set the generic change flags...'):]
    parenting += section(objects, '    if (mDrawable.notNull())\n    {\n        // Don\'t clear invisibility',
                         '    // Update special hover cursor status')
    # The self-RLV attachment callback is unrelated to orphan ownership.
    parenting = parenting[:parenting.index('                            if ( (RlvActions::')] + parenting[
        parenting.index('                            sent_parentp->addChild(this);', parenting.index('RlvActions::')):]
    write('parenting.inc', objects, parenting)
    write('links.inc', objects, section(objects, 'bool LLViewerObject::setParent(', '    mExtrap.changedlink(')
          + '}\n' + section(objects, 'void LLViewerObject::removeChild(', '    mExtrap.changedlink(') + '}\n')


def main():
    scratch = Path(os.environ.get('TMPDIR') or REPO / '.fixture-tmp')
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='ordinary-orphan-') as name:
        work = Path(name)
        extract(work)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        exe = work / 'ordinary_orphan.exe'
        if Path(cc).stem.lower() in ('cl', 'clang-cl'):
            flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX',
                     '/I' + name, '/Fe:' + str(exe)]
        else:
            flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-I', name, '-o', exe]
        subprocess.run([cc, *flags, HERE / 'ordinary_orphan.cpp'], check=True, cwd=work, env=env)
        subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
