# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the GL modernization viewer without replacing the accepted M5 LOD stage."""
import argparse
import contextlib
import io
import json
import os
import subprocess
import sys

import m5_viewer as m


def inputs():
    files = [m.HERE/name for name in ('m5_contracts.cmd','texture_units_test.cpp',
                                       'skin_palette_wait.cpp','skin_palette_wait.py')]
    files += [m.REPO/'indra/newview'/name for name in
              ('llskinpalettessbo.cpp','llskinpalettessbo.h','lldrawpool.cpp','qtoolalign.cpp')]
    return {path.name:m.digest(path) for path in files}


def contracts():
    pinned = inputs()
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
    m.require(pinned == inputs(),'inputs changed during checks')
    m.save(m.REPORTS/'core.json',dict(inputs_sha256=pinned,texture_masks=256,
                                       owned_ranges=9,scripted_palette_waits=True,
                                       palette_vertices_per_route=16384))


def check_objects():
    # After an interrupted /Zi build, MSBuild can lose header dependencies
    # and report success using object files older than the changed headers.
    cache = m.BUILD/'newview/vulkanstorm-virtual.dir/RelWithDebInfo'
    viewer = m.REPO/'indra/newview'
    palette = viewer/'llskinpalettessbo.h'
    files = {name:[palette] for name in ('llskinpalettessbo','pipeline','llviewerdisplay','lldrawpool')}
    files['qtoolalign'] = []
    files['m5_display'] = [m.HERE.parent/'gl46'/f for f in ('alpha_measure.h','api.h','device.h')]
    for name,deps in files.items():
        src = viewer/'render_extract' if name == 'm5_display' else viewer
        obj = cache/(name+'.obj')
        m.require(max(p.stat().st_mtime_ns for p in [src/(name+'.cpp'),*deps]) <=
                  obj.stat().st_mtime_ns <= m.EXE.stat().st_mtime_ns,
                  f'stale object or link, rebuild {obj}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=['stage','contracts','build','shadow-modes','smoke','record'])
    args = parser.parse_args()
    control = m.EXE
    receipt = m.PIN.parent/'m5-lod-viewer.json'
    control_hash = json.loads(receipt.read_bytes())['binary_sha256']
    # M5's display owner checks the executable basename. Isolate by directory.
    m.STAGE = m.BUILD/'newview/M5Core/RelWithDebInfo'
    m.EXE = m.STAGE/control.name
    m.REPORTS = m.TMP/'m5-core-reports'
    m.TARGETS = m.TMP/'m5-core.targets'
    for folder in (m.SOURCE,m.STAGE.parent,m.STAGE,m.TMP,m.REPORTS,m.TARGETS):
        m.require(folder.resolve() == folder, f'redirected path: {folder}')
    m.REPORTS.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = os.environ['TMPDIR'] = str(m.TMP)
    if control.exists():
        m.require(m.digest(control) == control_hash,'M5 LOD control changed')
    if args.action == 'build':
        template = (m.HERE/'m5.targets').read_text(encoding='utf-8')
        m.require(template.count('M5Lod') == 2 and template.count('$(MSBuildThisFileDirectory)') == 1,
                  'M5 stage rules changed')
        targets = template.replace('M5Lod','M5Core').replace(
            '$(MSBuildThisFileDirectory)resident.targets',str(m.HERE/'resident.targets'))
        m.TARGETS.write_text(targets,encoding='utf-8',newline='\n')
    if args.action in ('smoke','shadow-modes','record'):
        check_objects()
    if args.action == 'contracts':
        contracts()
    elif args.action == 'record':
        def load(name):
            return json.loads((m.REPORTS/(name+'.json')).read_bytes())
        modes,measure,core,build,smoke = map(load,('modes','contracts','core','build','smoke'))
        m.require(modes['binary_sha256'] == m.digest(m.EXE) == build['binary_sha256'] ==
                  smoke['binary_sha256'] and smoke['passed'] and
                  build['targets_sha256'] == m.digest(m.TARGETS) and
                  measure['inputs_sha256'] == m.measure_inputs() and
                  core['inputs_sha256'] == inputs(),'stale M5 core evidence')
        modes.update(runtime=m.check_stage(), shader_files=m.verify_resident()['staged_shader_files'],
                     lod_control_sha256=control_hash, offline_measure=measure, core=core,
                     resize_generations=smoke['surface_generations'], resize_counters=smoke['counters'],
                     scope='Windows RelWithDebInfo with Tracy. Signed-out only. No world or FPS result.')
        m.save(m.PIN.parent/'m5-core-viewer.json',modes)
    else:
        getattr(m,args.action.replace('-','_'))()
        if args.action == 'build':
            check_objects()
    if control.exists():
        m.require(m.digest(control) == control_hash,'M5 LOD control changed')


if __name__ == '__main__':
    main()
