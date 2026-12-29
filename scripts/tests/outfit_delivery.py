# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise outfit planning, object delivery and teleport callbacks without a simulator."""
import argparse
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
             ('void LLSelfAttachmentTrace::metadata(', '    if (auto ws_server = LLScriptEditorWSServer::getServer())'))
    print('}', file=out)  # omit the script editor notification at the end of setNameValueList
    sections('llviewerobject.cpp',
             ('void LLViewerObject::addNVPair(', 'bool LLViewerObject::removeNVPair('),
             ('bool    LLViewerObject::isTempAttachment()', 'bool LLViewerObject::isHiglightedOrBeacon('),
             ('const LLUUID &LLViewerObject::getAttachmentItemID()', 'EObjectUpdateType LLViewerObject::getLastUpdateType('),
             ('LLUUID LLViewerObject::getAttachmentItemIDFromNV()', 'const std::string& LLViewerObject::getAttachmentItemName('))
    # Stamp the accepted packet before late registration, as in the viewer.
    # Omit transforms, extended attributes and parenting.
    print('bool LLViewerObject::readFull(LLMessageSystem* mesgsys) {\n'
          'constexpr int block_num = 0, update_type = OUT_FULL;\n'
          'bool received_names = false; const auto* cur_parentp = getParent();\n'
          'constexpr U32 cached_packet = LLAttachmentIdentity::NONE; '
          'constexpr U32 cached_content = LLAttachmentIdentity::NONE;', file=out)
    sections('llviewerobject.cpp',
             ('const U32 packet_id = mesgsys ? mesgsys->getCurrentRecvPacketID()', '    if (cur_parentp)'),
             ('S32 nv_size = mesgsys->getSizeFast(_PREHASH_ObjectData, block_num, _PREHASH_NameValue);',
              '// Clear out any existing generic data'))
    print('if (!stale_update) mLatestRecvPacketID = packet_id;', file=out)
    sections('llviewerobject.cpp',
             ('    if (received_names && cur_parentp &&', '    if (sPingInterpolate && mesgsys != NULL)'))
    print('return !stale_update; }', file=out)
    sections('llviewerjointattachment.cpp',
             ('bool LLViewerJointAttachment::isObjectAttached(', None),
             ('bool LLViewerJointAttachment::addObject(', '    setupDrawable(object);'))
    print('return true; }', file=out)  # stop after joint admission, before rendering
    sections('llvoavatar.cpp',
             ('void LLVOAvatar::addChild(', 'void LLVOAvatar::removeChild('),
             ('void LLVOAvatar::lazyAttach()', 'void LLVOAvatar::resetHUDAttachments('),
             ('S32 LLVOAvatar::getAttachmentCount()', 'bool LLVOAvatar::isWearingWearableType('),
             ('const LLViewerJointAttachment *LLVOAvatar::attachObject(', '    if (!viewer_object->isAnimatedObject())'))
    print('return attachment; }', file=out)  # omit rigging, appearance and UI
    sections('llvoavatarself.cpp',
             ('bool LLVOAvatarSelf::isWearingAttachment(', 'boost::signals2::connection LLVOAvatarSelf::setAttachmentCallback('),
             ('const LLViewerJointAttachment *LLVOAvatarSelf::attachObject(', 'bool LLVOAvatarSelf::detachObject('))
    # Unused callback argument in process_name_value, S32 vs size_type in the planner.
    print('#ifdef _MSC_VER\n#pragma warning(push)\n#pragma warning(disable: 4018 4100)\n'
          '#else\n#pragma GCC diagnostic push\n#pragma GCC diagnostic ignored "-Wsign-compare"\n'
          '#pragma GCC diagnostic ignored "-Wunused-parameter"\n#endif', file=out)
    sections('llviewermessage.cpp', ('void process_name_value(', 'void process_remove_name_value('))
    sections('llagentwearables.cpp',
             ('void LLAgentWearables::findAttachmentsAddRemoveInfo(', 'std::vector<LLViewerObject*> LLAgentWearables::getTempAttachments()'))
    print('#ifdef _MSC_VER\n#pragma warning(pop)\n#else\n#pragma GCC diagnostic pop\n#endif', file=out)
    sections('llagentwearables.cpp',
             ('void LLAgentWearables::userRemoveMultipleAttachments(', '// Returns false if the given wearable'))
    print('void LLAppearanceMgr::plan(LLInventoryModel::item_array_t obj_items) {\n'
          'const auto current_outfit_id = getCOF();', file=out)
    sections('llappearancemgr.cpp',
             ('    // Update attachments to match those requested.', '    if(!wear_items.size())'))
    print('}', file=out)

    # Drive the actual request and display timeout together. Omit the progress
    # panel and camera, but keep the timer resets on both state transitions.
    sections('llagent.cpp',
             ('bool LLAgent::hasPendingTeleportRequest()', 'void LLAgent::handleTeleportFinished()'),
             ('bool LLAgent::hasHeldTeleport()', 'void LLAgent::setTeleportState('))
    sections('llviewerdisplay.cpp', ('constexpr F32 TELEPORT_EXPIRY =', 'U32 gRecentFrameCount'))
    print('void display_teleport(S32 attach_count) {', file=out)
    sections('llviewerdisplay.cpp',
             ('    F32 teleport_save_time =', '    // Make sure the TP progress panel'),
             ('    switch (gAgent.getTeleportState())', '            std::string msg;'))
    print('break; } case LLAgent::TELEPORT_START: {', file=out)
    sections('llviewerdisplay.cpp',
             ('            gTeleportDisplayTimer.reset();\n            const std::string& msg',
              '            FSData::instance().selectNextMOTD();'))
    print('break; } default: break; } }', file=out)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--registration-csv', type=Path, help='save one row per registration replay')
    args = parser.parse_args()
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
        if args.registration_csv:
            shutil.copyfile(work / 'registration.csv', args.registration_csv)


if __name__ == '__main__':
    main()
