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
    app = (VIEWER / 'llappviewer.cpp').read_text(encoding='utf-8-sig')
    render = (VIEWER / 'pipeline.cpp').read_text(encoding='utf-8-sig')
    call = 'gMeshRepo.notifyLoadedMeshes();'
    assert call not in render and app.count(call) == 1
    frame = app[app.index('bool LLAppViewer::doFrame()'):app.index('bool LLAppViewer::cleanup()')]
    assert frame.index('    idle();') < frame.index(call) < frame.index('    display();')

    def section(text, first, after):
        begin = text.index(first)
        return text[begin:text.index(after, begin)] + '\n'

    license_text = source[:source.index('*/') + 2] + '\n'
    llmath = REPO / 'indra' / 'llmath'
    storage = (llmath / 'llvolume.cpp').read_text(encoding='utf-8-sig')
    interface = (llmath / 'llvolume.h').read_text(encoding='utf-8-sig')
    volume_header = interface[:interface.index('*/') + 2] + '\n'
    (work / 'sculpt.inc').write_text(volume_header + section(
        interface, 'constexpr U8 LL_SCULPT_TYPE_NONE', 'constexpr S32 LL_SCULPT_MESH_MAX_FACES'
    ), encoding='utf-8')
    (work / 'faces.inc').write_text(volume_header + section(
        interface, '    const face_list_t& getVolumeFaces() const', '    void shareMeshFaces('
    ) + section(
        interface, '    bool hasSharedMeshFaces()', '    LLVector2 getTextureExtentScale('
    ) + section(
        interface, '    LLVector2 getTextureExtentScale(', '\n    }'
    ) + '    }\n', encoding='utf-8')
    (work / 'release.inc').write_text(storage[:storage.index('*/') + 2] + '\n' + section(
        storage, 'void LLVolume::releaseMeshFaces()', '\n}'
    ) + '}\n', encoding='utf-8')
    # Keep the entire transfer body, with the fixture's invocation count outside it.
    transfer = storage[storage.index('void LLVolume::shareMeshFaces(LLVolume* decoded)'):]
    (work / 'share.inc').write_text(storage[:storage.index('*/') + 2] + '\n' + section(
        transfer, '\n{', '\n}'
    ) + '}\n', encoding='utf-8')
    (work / 'requests.inc').write_text(license_text + section(
        header, 'typedef U64 MeshDemand;', 'class MeshLoadData\n'
    ), encoding='utf-8')
    (work / 'skin_jobs.inc').write_text(license_text + section(
        source, 'void RequestStats::updateTime()', '// How urgent an object'
    ) + section(
        source, 'static bool contains_skin(', '// Mutex:  LLMeshRepoThread::mMutex must be held on entry'
    ), encoding='utf-8')
    (work / 'results.inc').write_text(license_text + section(
        header, '    class HeaderRequest : public RequestStats\n', '    //set of requested skin info'
    ) + section(
        header, '    struct PendingLODs\n', '    // Requests in mSkinRequests,'
    ), encoding='utf-8')
    (work / 'ownership.inc').write_text(license_text + section(
        source, 'static bool subscribed_lod(', 'void LLMeshRepoThread::loadMeshLOD(const LLVolumeParams&'
    ) + section(
        source, 'void LLMeshRepoThread::loadMeshLOD(const LLUUID&', 'U8* LLMeshRepoThread::getDiskCacheBuffer('
    ) + section(
        source, 'bool LLMeshRepoThread::headerPending(', 'bool LLMeshRepoThread::hasCapabilities('
    ) + section(
        source, 'void LLMeshRepoThread::headerFailed(', 'bool LLMeshRepoThread::headerGaveUp('
    ) + section(
        source, 'void LLMeshRepoThread::noteLoadFailure(', 'U8 LLMeshRepoThread::restartGivenUp('
    ), encoding='utf-8')
    (work / 'cancellation.inc').write_text(license_text + ''.join(
        section(source, f'LLMesh{name}Handler::~LLMesh{name}Handler()', f'void LLMesh{name}Handler::processFailure(')
        for name in ('Header', 'LOD', 'SkinInfo')
    ), encoding='utf-8')
    (work / 'header_lods.inc').write_text(license_text + section(
        source, '        if (has_pending_lods)', '\n    }\n\n    return MESH_OK;'
    ), encoding='utf-8')
    (work / 'waiting.inc').write_text(license_text + section(
        header, 'class MeshLoadData\n', '\n};'
    ) + '};\n', encoding='utf-8')
    (work / 'intake.inc').write_text(license_text + section(
        source, 'struct MeshSkinBatch\n', 'S32 LLMeshRepoThread::getActualMeshLOD('
    ) + section(
        source, 'S32 LLMeshRepository::getActualMeshLOD(LLMeshHeader&', '// Handle failed or successful requests'
    ) + section(
        source, '// The volumes that wait for a request which is answered now', 'void LLMeshRepository::notifyDecompositionReceived('
    ) + section(
        source, 'void LLMeshRepository::notifyMeshLoaded(', 'S32 LLMeshRepository::getActualMeshLOD('
    ), encoding='utf-8')
    (work / 'asking.inc').write_text(license_text + section(
        source, 'static bool wants_mesh(', 'LLViewerFetchedTexture* LLMeshUploadThread::FindViewerTexture'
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
    (work / 'admission.inc').write_text(license_text + section(
        source, '        S32 active_count = LLMeshRepoThread::sActiveHeaderRequests',
        '        const S32 request_high_water = LLMeshRepoThread::sRequestHighWater'
    ), encoding='utf-8')
    (work / 'cache_hit.inc').write_text(license_text + section(
        source[source.index('bool LLMeshRepoThread::fetchMeshLOD('):],
        '            if (in_cache)\n', '            //reading from cache failed'
    ), encoding='utf-8')
    (work / 'cache_reads.inc').write_text(license_text + section(
        source, 'S32 LLMeshRepoThread::refillCachedLODs()', '//return false if failed to get mesh lod.'
    ), encoding='utf-8')
    (work / 'lod_pass.inc').write_text(license_text + section(
        source, '        S32 reads_left = refillCachedLODs();',
        '        if (const auto count = have_caps && can_issue() ? queued(mHeaderReqQ)'
    ), encoding='utf-8')
    (work / 'stop.inc').write_text(license_text + section(
        source[source.index('void LLMeshRepository::shutdown()'):],
        '    delete mThread;', '    for (U32 i = 0; i < mUploads.size();'
    ), encoding='utf-8')
    volume = (VIEWER / 'llvovolume.cpp').read_text(encoding='utf-8-sig')
    # Reuse the same transport and subscriber fixtures with the actual volume
    # callbacks and pipeline queue instead of counting mock method entries.
    fixture = (HERE / 'mesh_delivery.cpp').read_text(encoding='utf-8-sig')
    (work / 'before_volume.inc').write_text(fixture[:fixture.index('struct LLVOVolume\n')], encoding='utf-8')
    (work / 'volume_members.inc').write_text(section(
        fixture, 'struct LLVOVolume\n', '    LLMeshSkinInfo* skin ='
    ) + section(
        fixture, '    std::function<void()> changed;', '    bool isAnimatedObject()'
    ) + section(fixture, '    bool isSkinInfoUnavaliable()', '    LLMeshSkinInfo* getSkinInfo()'), encoding='utf-8')
    (work / 'after_volume.inc').write_text(section(
        fixture, '    void notifySkinInfoUnavailable()', '} gMeshRepo;'
    ) + '    bool hasSkinInfo(LLUUID) const { return true; }\n' + section(
        fixture, '} gMeshRepo;', 'static void sharedDestinations('
    ), encoding='utf-8')
    (work / 'notify.inc').write_text(volume[:volume.index('*/') + 2] + '\n' + section(
        volume, 'void LLVOVolume::notifyMeshLoaded()', '// a given-up skin'
    ), encoding='utf-8')
    (work / 'rebuild.inc').write_text(render[:render.index('*/') + 2] + '\n' + section(
        render, 'void LLPipeline::markRebuild(LLDrawable *drawablep,', 'void LLPipeline::stateSort('
    ), encoding='utf-8')
    (work / 'score.inc').write_text(license_text + section(
        source, 'F32 calculate_score(LLVOVolume* object)', 'static bool wants_mesh('
    ), encoding='utf-8')
    (work / 'worn.inc').write_text(volume[:volume.index('*/') + 2] + '\n' + section(
        volume, 'S32 LLVOVolume::skinPendingLOD()', '\n}'
    ) + '}\n', encoding='utf-8')
    (work / 'leaving.inc').write_text(volume[:volume.index('*/') + 2] + '\n' + section(
        volume, 'void LLVOVolume::unregisterOldMeshAndSkin()', '\n}'
    ) + '}\n' + section(
        volume, 'U32 LLVOVolume::getLODTriangleCount(', '\n}'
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
        packages = next((path for path in sorted(REPO.glob('build-*/packages/include'))
                         if (path / 'boost/unordered/unordered_flat_set.hpp').is_file()), None)
        if not packages:
            raise RuntimeError('Mesh delivery needs the Autobuild Boost headers under build-*/packages/include')
        for test in ('mesh_delivery', 'mesh_notifications', 'first_mesh', 'mesh_order', 'worn_skin'):
            exe = work / (test + '.exe')
            if Path(cc).stem.lower() in ('cl', 'clang-cl'):
                flags = ['/nologo', '/std:c++20', '/O2', '/EHsc', '/W4', '/WX',
                         '/I' + name, '/I' + str(VIEWER), '/Fe:' + str(exe)]
                if test in ('mesh_delivery', 'mesh_notifications'):
                    flags += ['/external:I' + str(packages), '/external:W0']
            else:
                flags = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror',
                         '-I', name, '-I', VIEWER, '-o', exe]
                if test in ('mesh_delivery', 'mesh_notifications'):
                    flags += ['-isystem', packages]
            subprocess.run([cc, *flags, HERE / (test + '.cpp')], check=True, cwd=work, env=env)
            subprocess.run([exe], check=True, cwd=work, env=env, timeout=30)


if __name__ == '__main__':
    main()
