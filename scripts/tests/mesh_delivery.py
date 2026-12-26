# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile mesh intake, delivery and the wearer's first-appearance gate against stand-ins."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
VIEWER = REPO / 'indra' / 'newview'


def extract(work):
    source = (VIEWER / 'llmeshrepository.cpp').read_text(encoding='utf-8-sig')
    header = (VIEWER / 'llmeshrepository.h').read_text(encoding='utf-8-sig')
    avatar = (VIEWER / 'llvoavatar.cpp').read_text(encoding='utf-8-sig')

    def section(text, first, after):
        begin = text.index(first)
        return text[begin:text.index(after, begin)] + '\n'

    license_text = source[:source.index('*/') + 2] + '\n'
    (work / 'requests.inc').write_text(license_text + section(
        header, 'typedef U64 MeshDemand;', 'class MeshLoadData\n'
    ), encoding='utf-8')
    (work / 'results.inc').write_text(license_text + section(
        header, '    class LODRequest : public RequestStats\n', '    //set of requested skin info'
    ), encoding='utf-8')
    (work / 'waiting.inc').write_text(license_text + section(
        header, 'class MeshLoadData\n', '\n};'
    ) + '};\n', encoding='utf-8')
    (work / 'intake.inc').write_text(license_text + section(
        source, 'void LLMeshRepoThread::notifyLoadedMeshes()', 'S32 LLMeshRepoThread::getActualMeshLOD('
    ) + section(
        source, '// The volumes that wait for a request which is answered now', 'void LLMeshRepository::notifyDecompositionReceived('
    ) + section(
        source, 'void LLMeshRepository::notifyMeshLoaded(', 'S32 LLMeshRepository::getActualMeshLOD('
    ), encoding='utf-8')
    (work / 'asking.inc').write_text(license_text + section(
        source, 'MeshDemand PendingRequestBase::demand() const', 'LLViewerFetchedTexture* LLMeshUploadThread::FindViewerTexture'
    ) + section(
        source, 'void LLMeshRepository::unregisterMesh(', '// Lots of dead objects make expensive calls'
    ) + section(
        source, 'S32 LLMeshRepository::loadMesh(', '    //do a quick search to see'
    ) + '    (void)last_lod;\n    return new_lod;\n}\n' + section(
        source, 'const LLMeshSkinInfo* LLMeshRepository::getSkinInfo(', 'void LLMeshRepository::fetchPhysicsShape('
    ), encoding='utf-8')
    (work / 'dispatch.inc').write_text(license_text + section(
        source, '        if (active_count < request_high_water)\n', '        //send decomposition requests'
    ), encoding='utf-8')
    volume = (VIEWER / 'llvovolume.cpp').read_text(encoding='utf-8-sig')
    (work / 'score.inc').write_text(license_text + section(
        source, 'F32 calculate_score(LLVOVolume* object)', 'MeshDemand PendingRequestBase::demand()'
    ), encoding='utf-8')
    (work / 'worn.inc').write_text(volume[:volume.index('*/') + 2] + '\n' + section(
        volume, 'S32 LLVOVolume::skinPendingLOD()', '\n}'
    ) + '}\n', encoding='utf-8')
    (work / 'leaving.inc').write_text(volume[:volume.index('*/') + 2] + '\n' + section(
        volume, 'void LLVOVolume::unregisterOldMeshAndSkin()', '\n}'
    ) + '}\n', encoding='utf-8')
    (work / 'change.inc').write_text(volume[:volume.index('*/') + 2] + '\n' + section(
        volume, '    // A mesh that cannot be used gets a plain shape', '    if ((LLPrimitive::setVolume(volume_params, lod,'
    ), encoding='utf-8')
    (work / 'skin.inc').write_text(volume[:volume.index('*/') + 2] + '\n' + section(
        volume, '// a given-up skin is asked for once more', '// sculpt replaces generate()'
    ), encoding='utf-8')
    (work / 'retry.inc').write_text(license_text + section(
        source, 'void LLMeshRepository::retryGivenUp(', '\n}'
    ) + '}\n' + section(
        avatar, 'static void retry_given_up_meshes(', '\n}'
    ) + '}\n' + section(
        avatar, 'void LLVOAvatar::retryGivenUpMeshes(', '\n}'
    ) + '}\n', encoding='utf-8')
    # what is drawn, what casts a shadow under lamps, and the menu
    assert volume.count('if (vobj->lacksSkin())') == 1
    assert (VIEWER / 'llproxygeometry.h').read_text(encoding='utf-8-sig').count('v->lacksSkin()') == 1
    menu = (VIEWER / 'llviewermenu.cpp').read_text(encoding='utf-8-sig')
    assert 'avatar->retryGivenUpMeshes(true);' in section(menu, 'static void reset_mesh_lod(', '\n}')
    # people left without what they wear: a request and the windows that ask for everything share one switch
    assert 'LLWornCompletion::getInstance()->reload(*avatar);' in section(menu, 'static void reset_mesh_lod(', '\n}')
    region = (VIEWER / 'llviewerregion.cpp').read_text(encoding='utf-8-sig')
    assert 'mWornRequest ? IL_MODE_360 : gAgent.getInterestListMode()' in section(
        region, 'void LLViewerRegion::updateInterestListMode()', '\n}')
    agent = (VIEWER / 'llagent.cpp').read_text(encoding='utf-8-sig')
    assert 'regionp->updateInterestListMode();' in section(agent, 'void LLAgent::changeInterestListMode(', '\n}')
    assert ('mListedWait.waiting(getAttachmentCount(), getSimAttachmentCount(), mFirstAppearanceMessageReceived,'
            in section(avatar, 'bool LLVOAvatar::updateIsFullyLoaded()', '\n}'))
    app = (VIEWER / 'llappviewer.cpp').read_text(encoding='utf-8-sig')
    assert 'LLWornCompletion::getInstance()->update();' in section(app, '    if (gTeleportDisplay)\n', '\n    }')
    objects = (VIEWER / 'llviewerobjectlist.cpp').read_text(encoding='utf-8-sig')
    assert objects.index('processUpdateCore(objectp, user_data, i, update_type, NULL') < objects.index(
        'if (justCreated && !objectp->flagTemporaryOnRez())')
    gate = avatar[avatar.index('bool LLVOAvatar::hasPendingAttachedMeshes()'):]
    (work / 'wearer.inc').write_text(avatar[:avatar.index('*/') + 2] + '\n' + section(
        gate, '        const int resident =', '\n    };'
    ), encoding='utf-8')


def main():
    scratch = Path(os.environ.get('TMPDIR') or REPO / '.fixture-tmp')
    scratch.mkdir(exist_ok=True)
    env = dict(os.environ, TEMP=str(scratch), TMP=str(scratch), TMPDIR=str(scratch))
    with tempfile.TemporaryDirectory(dir=scratch, prefix='mesh-delivery-') as name:
        work = Path(name)
        extract(work)
        cc = os.environ.get('CXX') or shutil.which('cl.exe') or 'c++'
        for test in ('mesh_delivery', 'first_mesh', 'mesh_order', 'worn_skin', 'worn_complete'):
            exe = work / (test + '.exe')
            if Path(cc).stem.lower() in ('cl', 'clang-cl'):
                viewer_code = ['/wd4244', '/wd4456'] if test == 'mesh_delivery' else []  # it holds functions of the viewer
                flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX', *viewer_code, '/I' + name,
                         '/I' + str(VIEWER), '/Fe:' + str(exe)]
            else:
                flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
                         '-I', name, '-I', VIEWER, '-o', exe]
            subprocess.run([cc, *flags, HERE / (test + '.cpp')], check=True, cwd=work, env=env)
            subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
