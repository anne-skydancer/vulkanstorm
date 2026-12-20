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


def inputs(cluster=False):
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
    return {path.name:m.digest(path) for path in files}


def contracts(cluster=False):
    pinned = inputs(cluster)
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
    subprocess.run([sys.executable,'-B',m.HERE/'skin_palette_wait.py','--gpu'],check=True,cwd=m.REPO)
    if cluster:
        subprocess.run([sys.executable,'-B',m.HERE/'cluster_fence.py'],check=True,cwd=m.REPO)
        subprocess.run([sys.executable,'-B',m.HERE/'window_admission.py'],check=True,cwd=m.REPO)
    m.require(pinned == inputs(cluster),'inputs changed during checks')
    m.save(m.REPORTS/'core.json',dict(inputs_sha256=pinned,texture_masks=256,
                                       owned_ranges=9,scripted_palette_waits=True,
                                       palette_vertices_per_route=16384))


def check_objects(cluster=False):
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
    for name,deps in files.items():
        src = viewer/'render_extract' if name == 'm5_display' else viewer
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
    parser.add_argument('--cluster',action='store_true',help='Use the isolated clustered-light build')
    parser.add_argument('action',choices=['stage','contracts','build','shadow-modes','smoke','record'])
    args = parser.parse_args()
    stage = 'M5Cluster' if args.cluster else 'M5Core'
    key = 'm5-cluster' if args.cluster else 'm5-core'
    control = m.BUILD/'newview/M5Core/RelWithDebInfo'/m.EXE.name if args.cluster else m.EXE
    receipt = m.PIN.parent/('m5-core-viewer.json' if args.cluster else 'm5-lod-viewer.json')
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
    if args.action in ('smoke','shadow-modes','record'):
        check_objects(args.cluster)
    if args.action == 'contracts':
        contracts(args.cluster)
    elif args.action == 'record':
        def load(name):
            return json.loads((m.REPORTS/(name+'.json')).read_bytes())
        modes,measure,core,build,smoke = map(load,('modes','contracts','core','build','smoke'))
        m.require(modes['binary_sha256'] == m.digest(m.EXE) == build['binary_sha256'] ==
                  smoke['binary_sha256'] and smoke['passed'] and
                  build['targets_sha256'] == m.digest(m.TARGETS) and
                  measure['inputs_sha256'] == m.measure_inputs() and
                  core['inputs_sha256'] == inputs(args.cluster),'stale M5 core evidence')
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
        m.save(m.PIN.parent/(key+'-viewer.json'),modes)
    elif args.action == 'build':
        m.build()
        check_objects(args.cluster)
    else:
        getattr(m,args.action.replace('-','_'))()
        if args.action=='smoke' and args.cluster:
            admission()
    if control.exists():
        m.require(m.digest(control) == control_hash,'M5 control changed')


if __name__ == '__main__':
    main()
