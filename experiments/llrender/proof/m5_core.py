# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the GL modernization viewer without replacing the accepted M5 LOD stage."""
import argparse
import contextlib
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import m5_viewer as m


def inputs(cluster=False,records=False):
    files = [m.HERE/name for name in ('m5_contracts.cmd','texture_units_test.cpp',
                                       'skin_palette_wait.cpp','skin_palette_wait.py')]
    files += [m.REPO/'indra/newview'/name for name in
              ('llskinpalettessbo.cpp','llskinpalettessbo.h','lldrawpool.cpp','qtoolalign.cpp')]
    if cluster:
        files += [m.HERE/name for name in ('cluster_fence.py','cluster_fence.cpp',
                                           'window_admission.py','window_admission.cpp')]
        files += [m.REPO/'indra/newview'/name for name in
                  ('llslangcluster.cpp','llslangcluster.h','llslangbindings.h','pipeline.cpp',
                   'llviewerwindow.cpp','render_extract/m5_display.cpp')]
        files += [m.REPO/'indra/llwindow'/name for name in ('llwindowgl46.h','llwindowwin32.cpp')]
    if records:
        files += [m.HERE/name for name in ('live_records.py','record_look_test.cpp','record_journal_test.cpp',
                                           'upload_context.py','upload_context.cpp','upload_post_test.cpp',
                                           'vertex_upload.py','vertex_upload.cpp')]
        files += [m.HERE.parent/f for f in ('core/record_journal.h','core/alpha_stream.h',
                  'core/alpha_submission.h','gl46/api.h','gl46/device.h','proof/alpha_submission_test.cpp',
                  'core/alpha_material.h','core/alpha_owned.h','gl46/alpha_owned.h',
                  'proof/alpha_material_test.cpp','proof/alpha_owned_test.cpp','proof/owned_handoff.py',
                  'proof/mesh_supply_test.cpp','proof/shared_handoff.py',
                  'gl46/alpha_indirect.h','gl46/geometry_arena.h','proof/alpha_indirect_test.cpp',
                  'proof/geometry_arena_test.cpp','proof/batch_handoff.py',
                  'proof/opaque_gbuffer_test.cpp','proof/opaque_handoff.py','proof/opaque_profile.py',
                  'proof/first_mesh_test.cpp','proof/rigged_lod.py',
                  'proof/transparent_handoff.py','proof/alpha_submission_gpu.py',
                  'proof/alpha_stream_test.cpp','proof/texture_handoff.py','proof/texture_handoff_test.cpp')]
        files += [m.REPO/'indra/newview'/f for f in ('lldrawpoolalpha.cpp','lldrawpoolalpha.h','llspatialpartition.h',
                  'lldrawpoolmaterials.cpp','lldrawpoolbump.cpp','render_extract/m5_mesh.h',
                  'render_extract/m5_opaque.h','render_extract/m5_gbuffer.h','render_extract/m5_opaque_compare.h',
                  'llfirstmesh.h','llavatarpresentation.h','llvoavatar.cpp','llvoavatar.h',
                  'llprojectorshadows.cpp','lldrawpoolavatar.cpp')]
        files += [m.REPO/'indra'/name for name in ('llrender/llimagegl.h','llrender/llimagegl.cpp',
                 'llmath/llvolume.cpp','llmath/llvolumeobserver.h','llprimitive/lltextureentry.cpp',
                 'llprimitive/lltextureentry.h','newview/llfetchedgltfmaterial.cpp','newview/llgltfmateriallist.cpp',
                 'newview/llfetchedgltfmaterial.h','newview/llselectmgr.cpp',
                 'llwindow/llwindowsdl2.cpp','newview/llviewertexture.cpp','newview/llviewerobject.cpp',
                 'newview/llviewertexture.h','newview/llface.h','newview/llface.cpp',
                 'newview/llviewerobjectlist.cpp','newview/llvovolume.cpp','newview/llvovolume.h','newview/lldrawable.cpp')]
        files += list((m.REPO/'indra/newview/render_extract').glob('record_*.h'))
        files += [m.REPO/'indra/llappearance'/name for name in ('llavatarappearance.h','llavatarjoint.h',
                  'llavatarjointmesh.h','llavatarjointmesh.cpp')]
        files += [m.REPO/'indra/newview'/name for name in ('llprojectorshadows.cpp','llproxypass.h',
                  'llproxygeometry.h','llproxyclassic.h','llcompositeperson.h','llproxyfit.h',
                  'llproxyvisibility.h','render_extract/body_source.h')]
        files += [m.HERE.parent/file for file in (
            'core/sun_batch.h','core/mesh_store.h','core/resources.h','core/light_work.h','gl46/raster.h',
            'gl46/sun_check.h','adapters/input_diagnostics.h','proof/sun_depth.py','proof/sun_depth_test.cpp',
            'proof/generated/sun_depth.inl','shaders/sun_depth.slang','proof/input_diagnostics_test.cpp',
            'proof/mesh_store_test.cpp','proof/stall_test.cpp','proof/sun_replay.py','proof/sun_replay.cpp',
            'proof/proxy_visibility_test.cpp','proof/composite_person_test.cpp',
            'proof/image_alpha_test.py','proof/proxy_appearance.py',
            'core/sun_ranges.h','proof/sun_ranges_test.cpp')]
        files += [m.REPO/'indra/newview'/name for name in ('lldrawpool.h','render_extract/m5_sun_draw.h')]
        files += [m.REPO/'indra/newview'/name for name in
                  ('llworld.cpp','llviewerregion.cpp','render_extract/teardown.h','render_extract/m5_stall.h')]
        files += [m.REPO/'indra/newview/render_extract'/file for file in
                  ('sun_capture.h','m5_world.cpp','m5_world.h','m5_alpha.cpp','m5_alpha.h','m5_material.h')]
        files += [m.REPO/'indra'/name for name in ('llrender/llvertexbuffer.cpp','llrender/llvertexbuffer.h',
                 'llrender/llriggedrevision.h','llrender/llmeshsupply.h','newview/llviewerdisplay.cpp',
                 'newview/render_extract/m5_display.h','newview/render_extract/mesh_source.h',
                 'newview/render_extract/mesh_packet.h','newview/render_extract/scene.h')]
    return {(path.parent.name+'/'+path.name if path.name=='alpha_owned.h' else path.name):m.digest(path)
            for path in files}


def contracts(cluster=False,records=False):
    pinned = inputs(cluster,records)
    subprocess.run([sys.executable,'-B',m.HERE/'sun_depth.py'],check=True,cwd=m.REPO)
    # Verify the new executable actually ran even when cmd.exe continues
    # past a malformed line inside the batch loop.
    output = io.StringIO()
    try:
        with contextlib.redirect_stdout(output):
            m.contracts()
    finally:
        print(output.getvalue(),end='')
    m.require('PASS 256 borrowed texture/sampler masks, zero-name control, 9 owned ranges'
              in output.getvalue(), 'texture state test missing')
    for check in ('PASS M5 lamp and texture diagnostics','PASS M5 solid sun D24',
                  'PASS proxy visibility','sun ranges PASS','PASS M5 transparent indexed submission',
                  'PASS M5 alpha indirect','PASS M5 geometry arena',
                  'PASS M5 mesh supply','PASS M5 owned alpha','PASS M5 opaque G-buffer','PASS M5 first mesh',
                  'M5 alpha material packet and host uniform order passed'):
        m.require(check in output.getvalue(),'missing check '+check)
    subprocess.run([sys.executable,'-B',m.HERE/'skin_palette_wait.py','--gpu'],check=True,cwd=m.REPO)
    if cluster:
        subprocess.run([sys.executable,'-B',m.HERE/'cluster_fence.py'],check=True,cwd=m.REPO)
        subprocess.run([sys.executable,'-B',m.HERE/'window_admission.py'],check=True,cwd=m.REPO)
    if records:
        for script in ('live_records.py','upload_context.py','vertex_upload.py','image_alpha_test.py',
                       'texture_handoff.py','transparent_handoff.py','owned_handoff.py','shared_handoff.py','batch_handoff.py',
                       'opaque_handoff.py','alpha_submission_gpu.py'):
            subprocess.run([sys.executable,'-B',m.HERE/script],check=True,cwd=m.REPO)
        subprocess.run([sys.executable,'-B',m.HERE/'proxy_appearance.py','--self-test'],check=True,cwd=m.REPO)
    m.require(pinned == inputs(cluster,records),'inputs changed during checks')
    m.save(m.REPORTS/'core.json',dict(inputs_sha256=pinned,texture_masks=256,
                                       owned_ranges=9,scripted_palette_waits=True,
                                       palette_vertices_per_route=16384))


def check_objects(cluster=False,records=False):
    # After an interrupted /Zi build, MSBuild can lose header dependencies
    # and report success using object files older than the changed headers.
    cache = m.BUILD/'newview/vulkanstorm-virtual.dir/RelWithDebInfo'
    viewer = m.REPO/'indra/newview'
    palette = viewer/'llskinpalettessbo.h'
    files = {name:[palette] for name in ('llskinpalettessbo','pipeline','llviewerdisplay','lldrawpool')}
    files['qtoolalign'] = []
    files['m5_display'] = [m.HERE.parent/'gl46'/f for f in ('alpha_measure.h','api.h','device.h')]
    if cluster:
        files['pipeline'].append(viewer/'llslangcluster.h')
        files['llslangcluster'] = [viewer/'llslangcluster.h']
        window = m.REPO/'indra/llwindow'
        header = window/'llwindowgl46.h'
        files['m5_display'].append(header)
        files['llviewerwindow'] = [header]
        obj = m.BUILD/'llwindow/llwindow.dir/RelWithDebInfo/llwindowwin32.obj'
        lib = m.BUILD/'llwindow/RelWithDebInfo/llwindow.lib'
        m.require(max(header.stat().st_mtime_ns,(window/'llwindowwin32.cpp').stat().st_mtime_ns) <=
                  obj.stat().st_mtime_ns <= lib.stat().st_mtime_ns <= m.EXE.stat().st_mtime_ns,
                  'stale llwindow or viewer link')
    if records:
        events = viewer/'render_extract/record_events.h'
        files['llprojectorshadows']=[viewer/name for name in ('llproxypass.h','llproxygeometry.h',
                  'llproxyclassic.h','llcompositeperson.h','llproxyfit.h','llproxyvisibility.h',
                  'render_extract/body_source.h','../llappearance/llavatarappearance.h','../llappearance/llavatarjoint.h',
                  '../llappearance/llavatarjointmesh.h','../llrender/llimagegl.h')]
        for name in ('llworld','llviewerregion','llviewerobjectlist','m5_display'):
            files.setdefault(name,[]).extend([events.parent/'teardown.h',events.parent/'m5_stall.h'])
        for name in ('pipeline','lldrawable','llviewerobject','llviewerobjectlist','llvovolume'):
            files.setdefault(name,[]).append(events)
        for name in ('m5_display','llvovolume'):
            files[name].append(viewer/'llvovolume.h')
        files['m5_display'].extend(events.parent.glob('record_*.h'))
        for name in ('pipeline','lldrawpool','m5_display'):
            files[name].extend([viewer/'lldrawpool.h',events.parent/'m5_sun_draw.h'])
        files['m5_display'].append(m.HERE.parent/'core/sun_ranges.h')
        files['m5_display'] += [events.parent/'sun_capture.h',events.parent/'m5_world.h']
        files['m5_display'] += [m.HERE.parent/f for f in ('core/sun_batch.h','core/mesh_store.h',
            'core/resources.h','gl46/sun_check.h','proof/generated/sun_depth.inl')]
        files['pipeline'].append(events.parent/'m5_display.h')
        for name in ('m5_world','m5_alpha'):
            files[name]=[events.parent/(name+'.h'),m.HERE.parent/'adapters/input_diagnostics.h',
                         m.HERE.parent/'core/light_work.h']
        files['lldrawpoolalpha']=[viewer/'lldrawpoolalpha.h',viewer/'llfetchedgltfmaterial.h']
        for name in ('m5_display','m5_alpha'):
            files[name].extend([m.HERE.parent/'core/alpha_submission.h',viewer.parent/'llrender/llvertexbuffer.h'])
        for name in ('m5_alpha','llvovolume','llspatialpartition','lldrawpoolalpha'):
            files.setdefault(name,[]).append(viewer/'llspatialpartition.h')
        for name in ('m5_alpha','m5_display','lldrawpoolalpha','llfetchedgltfmaterial'):
            files.setdefault(name,[]).extend([events.parent/'m5_alpha.h',m.HERE.parent/'core/alpha_stream.h'])
            files[name].extend([events.parent/'m5_material.h',m.HERE.parent/'core/alpha_material.h',
                                m.HERE.parent/'core/alpha_owned.h'])
        files['m5_display'] += [m.HERE.parent/'gl46'/name for name in
                                ('alpha_owned.h','alpha_indirect.h','geometry_arena.h','device.h')]
        for name in ('lldrawpool','m5_alpha'):
            files[name].extend([viewer.parent/'llrender/llmeshsupply.h',events.parent/'m5_display.h'])
        files['m5_display'].append(viewer.parent/'llrender/llmeshsupply.h')
        for name in ('llviewerdisplay','m5_display','lldrawpool','lldrawpoolmaterials','lldrawpoolbump'):
            files.setdefault(name,[]).append(events.parent/'m5_opaque.h')
        for name in ('m5_display','m5_alpha'):
            files[name].append(events.parent/'m5_mesh.h')
        files['m5_display'].append(events.parent/'m5_gbuffer.h')
        files['m5_display'].append(events.parent/'m5_opaque_compare.h')
        for name in ('llvoavatar','llvovolume','lldrawpoolavatar','llprojectorshadows'):
            files.setdefault(name,[]).extend([viewer/'llvoavatar.h',viewer/'llfirstmesh.h'])
        files['llvoavatar'].append(viewer/'llvovolume.h')
        for name in ('llvoavatar','lldrawpoolavatar','llprojectorshadows'):
            files[name].append(viewer/'llavatarpresentation.h')
        files['m5_display'].append(m.HERE/'generated/alpha_measure.inl')
        for name in ('m5_display','llviewerdisplay'):
            files[name].append(events.parent/'m5_display.h')
        files['m5_display'].extend(events.parent/h for h in ('mesh_source.h','mesh_packet.h','scene.h'))
        for name in ('llviewerobject','llselectmgr','llfetchedgltfmaterial','m5_display'):
            files.setdefault(name,[]).append(viewer/'llfetchedgltfmaterial.h')
        files['m5_display'].append(m.HERE.parent/'core/record_journal.h')
        math = m.REPO/'indra/llmath'
        files['m5_display'].append(math/'llvolumeobserver.h')
        obj = m.BUILD/'llmath/llmath.dir/RelWithDebInfo/llvolume.obj'
        lib = m.BUILD/'llmath/RelWithDebInfo/llmath.lib'
        m.require(max((math/name).stat().st_mtime_ns for name in ('llvolume.cpp','llvolumeobserver.h')) <=
                  obj.stat().st_mtime_ns <= lib.stat().st_mtime_ns <= m.EXE.stat().st_mtime_ns,
                  'stale llmath or viewer link')
        render = m.REPO/'indra/llrender'
        appearance = m.REPO/'indra/llappearance'
        obj = m.BUILD/'llappearance/llappearance.dir/RelWithDebInfo/llavatarjointmesh.obj'
        lib = m.BUILD/'llappearance/RelWithDebInfo/llappearance.lib'
        m.require(max(p.stat().st_mtime_ns for p in (appearance/'llavatarjointmesh.cpp',
                  appearance/'llavatarjointmesh.h',render/'llimagegl.h')) <=
                  obj.stat().st_mtime_ns <= lib.stat().st_mtime_ns <= m.EXE.stat().st_mtime_ns,
                  'stale llappearance or viewer link')
        files['llviewertexture'] = [render/'llimagegl.h']
        for name in ('llface','llviewertexture','llvovolume','m5_display'):
            files.setdefault(name,[]).extend([events,viewer/'llface.h',viewer/'llviewertexture.h'])
        obj = m.BUILD/'llrender/llrender.dir/RelWithDebInfo/llimagegl.obj'
        lib = m.BUILD/'llrender/RelWithDebInfo/llrender.lib'
        m.require(max((render/name).stat().st_mtime_ns for name in ('llimagegl.cpp','llimagegl.h')) <=
                  obj.stat().st_mtime_ns <= lib.stat().st_mtime_ns <= m.EXE.stat().st_mtime_ns,
                  'stale llrender or viewer link')
        vertex = m.BUILD/'llrender/llrender.dir/RelWithDebInfo/llvertexbuffer.obj'
        m.require(max((render/name).stat().st_mtime_ns for name in
                  ('llvertexbuffer.cpp','llvertexbuffer.h','llriggedrevision.h','llmeshsupply.h')) <=
                  vertex.stat().st_mtime_ns <= lib.stat().st_mtime_ns,
                  'stale vertex upload or llrender link')
    for name,deps in files.items():
        src = viewer/'render_extract' if name.startswith('m5_') else viewer
        obj = cache/(name+'.obj')
        m.require(max(p.stat().st_mtime_ns for p in [src/(name+'.cpp'),*deps]) <=
                  obj.stat().st_mtime_ns <= m.EXE.stat().st_mtime_ns,
                  f'stale object or link, rebuild {obj}')


def admission():
    import observe
    smoke = json.loads((m.REPORTS/'smoke.json').read_bytes())
    binary = m.digest(m.EXE)
    m.require(smoke['passed'] and binary==smoke['binary_sha256'],'requires current smoke test')
    log = observe.login_log(m.TMP/smoke['scratch'])
    markers = [b'M5 GL admission accepted',b'Initializing OpenGL',b'M5 device ready',
               b'Initializing shader cache',b'M5 presented ']
    offsets = [log.find(key) for key in markers]
    m.require(offsets[0]>=0 and all(i<j for i,j in zip(offsets,offsets[1:])),
              f'early GL admission order changed {offsets}')
    scratch = Path(tempfile.mkdtemp(prefix='m5-cap-',dir=m.TMP))
    child,_ = observe.launch(m.EXE,scratch,reject_lower_gl=True)
    try:
        status = child.wait(timeout=60)
    finally:
        observe.finish_prelogin(child,scratch,None)
    log = observe.login_log(scratch)
    m.require(status==1 and b'M5 GL admission rejected before window creation.' in log and
              b'RenderMaxOpenGLVersion=4.5' in log and b'STATE_LOGIN_WAIT' not in log and
              not any(key in log for key in markers) and not observe.metrics(scratch)['cache_files'] and
              m.digest(m.EXE)==binary,'lower GL cap was not cleanly rejected before initialization')
    m.save(m.REPORTS/'admission.json',dict(binary_sha256=binary,observed_order=[s.decode().strip() for s in markers],
           rejected_cap=4.5,exit_status=status,started_gl=False,shader_cache_files=0))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--cluster',action='store_true',help='Use the isolated clustered-light build')
    group.add_argument('--records',action='store_true',help='Use the isolated live record build')
    group.add_argument('--validate',action='store_true',help='Use the shared-resource validation build')
    group.add_argument('--material',action='store_true',help='Use the isolated material handoff build')
    group.add_argument('--fresh',action='store_true',help='Use the isolated current-frame record build')
    group.add_argument('--media',action='store_true',help='Use the isolated face media build')
    group.add_argument('--sun',action='store_true',help='Use the isolated solid sun comparison')
    group.add_argument('--parity',action='store_true',help='Use the isolated M5SunParity comparison')
    group.add_argument('--appearance',action='store_true',help='Use M5Appearance with BoM-aware local casters')
    group.add_argument('--live',action='store_true',help='Use M5SunLive for eligible directional draws')
    group.add_argument('--fit',action='store_true',help='Use M5Fit for the oversized worn-face retry')
    group.add_argument('--texture',action='store_true',help='Use M5Texture for display-local alpha texture bindings')
    group.add_argument('--transparent',action='store_true',help='Use M5Transparent for ordered live indexed draws')
    group.add_argument('--owned',action='store_true',help='Use M5Owned for retained transparent inputs')
    group.add_argument('--opaque',action='store_true',help='Use M5Opaque for main G-buffer geometry')
    group.add_argument('--batches',action='store_true',help='Use M5Batches for paired volume pages and indirect draws')
    group.add_argument('--shared',action='store_true',help='Use M5Shared for single-publication transparent inputs')
    parser.add_argument('action',choices=['stage','contracts','build','shadow-modes','smoke','probe','record'])
    args = parser.parse_args()
    stage = 'M5Cluster' if args.cluster else 'M5Core'
    key = 'm5-cluster' if args.cluster else 'm5-core'
    control = m.BUILD/'newview/M5Core/RelWithDebInfo'/m.EXE.name if args.cluster else m.EXE
    receipt = m.PIN.parent/('m5-core-viewer.json' if args.cluster else 'm5-lod-viewer.json')
    if args.records:
        args.cluster = True
        stage,key = 'M5Records','m5-records'
        control = m.BUILD/'newview/M5Cluster/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-cluster-viewer.json'
    if args.validate:
        args.cluster = args.records = True
        stage,key = 'M5Validate','m5-validate'
        control = m.BUILD/'newview/M5Records/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-records-viewer.json'
    if args.material:
        args.cluster = args.records = True
        stage,key = 'M5Material','m5-material'
        control = m.BUILD/'newview/M5Validate/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-validate-viewer.json'
    if args.fresh:
        args.cluster = args.records = True
        stage,key = 'M5Fresh','m5-fresh'
        control = m.BUILD/'newview/M5Material/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-material-viewer.json'
    if args.media:
        args.cluster = args.records = args.fresh = True
        stage,key = 'M5Media','m5-media'
        control = m.BUILD/'newview/M5Fresh/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-fresh-viewer.json'
    if args.opaque:
        args.batches = True
    if args.batches:
        args.shared = True
    if args.shared:
        args.owned = True
    if args.owned:
        args.transparent = True
    if args.transparent:
        args.texture = True
    if args.texture:
        args.fit = True
    if args.fit:
        args.live = True
    if args.live:
        args.appearance = True
    if args.appearance:
        args.parity = True
    if args.sun or args.parity:
        args.sun = True
        args.cluster = args.records = args.fresh = args.media = True
        stage,key = 'M5Sun','m5-sun'
        control = m.BUILD/'newview/M5Media/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-media-viewer.json'
    if args.parity:
        stage,key = 'M5SunParity','m5-sun-parity'
        control = m.BUILD/'newview/M5Sun/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-sun-viewer.json'
    if args.appearance:
        stage,key = 'M5Appearance','m5-appearance'
        control = m.BUILD/'newview/M5SunParity/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-sun-parity-viewer.json'
    if args.live:
        stage,key = 'M5SunLive','m5-sun-live'
        control = m.BUILD/'newview/M5Appearance/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-appearance-viewer.json'
    if args.fit:
        stage,key = 'M5Fit','m5-fit'
        control = m.BUILD/'newview/M5SunLive/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-sun-live-viewer.json'
    if args.texture:
        stage,key = 'M5Texture','m5-texture'
        control = m.BUILD/'newview/M5Fit/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-fit-viewer.json'
    if args.transparent:
        stage,key = 'M5Transparent','m5-transparent'
        control = m.BUILD/'newview/M5Texture/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-texture-viewer.json'
    if args.owned:
        stage,key = 'M5Owned','m5-owned'
        control = m.BUILD/'newview/M5Transparent/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-transparent-viewer.json'
    if args.shared:
        stage,key = 'M5Shared','m5-shared'
        control = m.BUILD/'newview/M5Owned/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-owned-viewer.json'
    if args.batches:
        stage,key = 'M5Batches','m5-batches'
        control = m.BUILD/'newview/M5Shared/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-shared-viewer.json'
    if args.opaque:
        stage,key = 'M5Opaque','m5-opaque'
        control = m.BUILD/'newview/M5Batches/RelWithDebInfo'/m.EXE.name
        receipt = m.PIN.parent/'m5-batches-viewer.json'
    control_hash = json.loads(receipt.read_bytes())['binary_sha256']
    # M5's display owner checks the executable basename. Isolate by directory.
    m.STAGE = m.BUILD/'newview'/stage/'RelWithDebInfo'
    m.EXE = m.STAGE/control.name
    m.REPORTS = m.TMP/(key+'-reports')
    m.TARGETS = m.TMP/(key+'.targets')
    for folder in (m.SOURCE,m.STAGE.parent,m.STAGE,m.TMP,m.REPORTS,m.TARGETS):
        m.require(folder.resolve() == folder, f'redirected path: {folder}')
    m.REPORTS.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = os.environ['TMPDIR'] = str(m.TMP)
    if control.exists():
        m.require(m.digest(control) == control_hash,'M5 control changed')
    if args.action == 'build':
        template = (m.HERE/'m5.targets').read_text(encoding='utf-8')
        m.require(template.count('M5Lod') == 2 and template.count('$(MSBuildThisFileDirectory)') == 1,
                  'M5 stage rules changed')
        targets = template.replace('M5Lod',stage).replace(
            '$(MSBuildThisFileDirectory)resident.targets',str(m.HERE/'resident.targets'))
        m.TARGETS.write_text(targets,encoding='utf-8',newline='\n')
    if args.action in ('smoke','shadow-modes','probe','record'):
        check_objects(args.cluster,args.records)
    if args.action == 'contracts':
        contracts(args.cluster,args.records)
    elif args.action == 'probe':
        m.require(args.records,'probe requires --records')
        import live_records
        live_records.probe()
    elif args.action == 'record':
        def load(name):
            return json.loads((m.REPORTS/(name+'.json')).read_bytes())
        modes,measure,core,build,smoke = map(load,('modes','contracts','core','build','smoke'))
        m.require(modes['binary_sha256'] == m.digest(m.EXE) == build['binary_sha256'] ==
                  smoke['binary_sha256'] and smoke['passed'] and
                  build['targets_sha256'] == m.digest(m.TARGETS) and
                  measure['inputs_sha256'] == m.measure_inputs() and
                  core['inputs_sha256'] == inputs(args.cluster,args.records),'stale M5 core evidence')
        modes.update(runtime=m.check_stage(), shader_files=m.verify_resident()['staged_shader_files'],
                     lod_control_sha256=control_hash, offline_measure=measure, core=core,
                     resize_generations=smoke['surface_generations'], resize_counters=smoke['counters'],
                     scope='Windows RelWithDebInfo with Tracy. Signed-out only. No world or FPS result.')
        if args.cluster:
            gate = load('admission')
            m.require(gate['binary_sha256']==modes['binary_sha256'],'stale admission result')
            modes['admission'] = gate
            modes['core_control_sha256'] = modes.pop('lod_control_sha256')
            modes['cluster_fence_test'] = '3 slots, 3456 cells, direct routing checked after culling'
            modes['resize_pixel_evidence'] = smoke['pixel_evidence']
        if args.records:
            import observe
            import live_records
            probe = load('probe')
            m.require(probe['binary_sha256']==modes['binary_sha256'],'stale journal probe')
            if args.material or args.fresh:
                m.require(probe['material_handoff'],'missing material handoff proof')
            if args.fresh:
                m.require(probe['freshness'],'missing current-frame record proof')
                if args.media:
                    m.require(probe['media'],'missing face media proof')
                if args.sun:
                    m.require(probe['sun'] and probe['pose_classified'],'missing solid sun or pose proof')
                if args.parity:
                    m.require(probe['media'].get('bindings'),'missing shared glTF binding proof')
                if args.live:
                    m.require(probe['sun'].get('whole_draw_fixture'),'missing live sun admission fixture')
                    m.require(probe['sun'].get('texture_alpha_fixture'),'missing alpha publication control')
                baseline = ('batches' if args.opaque else 'shared' if args.batches else 'owned' if args.shared else 'transparent' if args.owned else 'texture' if args.transparent else 'fit' if args.texture else 'sun-live' if args.fit else 'appearance' if args.live else 'sun-parity' if args.appearance else 'sun' if args.parity else
                            'media' if args.sun else 'fresh' if args.media else 'material')
                previous = m.TMP/('m5-'+baseline+'-reports')/'smoke.json'
                if smoke['pixel_evidence']=='captured' and previous.is_file() and control.exists():
                    prior = json.loads(previous.read_bytes())
                    if prior['pixel_evidence']=='captured' and (m.TMP/prior['scratch']).is_dir():
                        modes[baseline+'_resize_comparison'] = m.compare_frames(smoke,prior,control)
            log = observe.login_log(m.TMP/smoke['scratch'])
            m.require(log.count(b'M5 records opened')==1 and b'M5 record fixture' not in log and
                      b'M5 records mismatch' not in log and
                      live_records.counters(log,'closed')['frames']==0,
                      'signed-out smoke should open and close one empty collector')
            m.require(b'GL upload worker ready textures=1 media=1' in log and
                      b'GL upload worker unavailable' not in log,
                      'shared upload worker did not activate with both default routes')
            control_name = 'validate' if args.material else 'records' if args.validate else 'cluster'
            if args.fresh:
                control_name = baseline
            modes[control_name+'_control_sha256'] = modes.pop('core_control_sha256')
            modes['records_probe'] = probe
            modes['upload_worker'] = dict(textures=True,media=True,native_wgl=15,
                                           scripted_sdl=15,rejected_post=True)
        m.save(m.PIN.parent/(key+'-viewer.json'),modes)
    elif args.action == 'build':
        m.build()
        check_objects(args.cluster,args.records)
    else:
        getattr(m,args.action.replace('-','_'))()
        if args.action=='smoke' and args.cluster:
            admission()
    if control.exists():
        m.require(m.digest(control) == control_hash,'M5 control changed')


if __name__ == '__main__':
    main()
