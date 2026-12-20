# SPDX-License-Identifier: GPL-3.0-or-later
"""Chapter 36 part 2. Compare stored local geometry with both precise face writers."""
import argparse
from collections import Counter
import ctypes
from hashlib import sha256
import json
import subprocess

import numpy as np

import cases
from driver import require, FIELDS
import fixtures
import oracle
from probe import compare, changes
import programs
import real_faces
import store
import stored_cases as scene
from stored_driver import HERE, WORK, Pages, shader, ring_library

RESULT = HERE.parents[1]/'evidence/mesh-store.json'


def compare_store(gl, db, inputs, dlls, firestorm):
    start_bytes, start_writes = gl.upload_bytes,gl.writes
    groups,stats = scene.populate(gl,db,inputs,dlls[0])
    remaining = Counter(item.location.id for items in groups.values() for item in items)
    resident = db.stats()
    require(len(remaining)==resident['live']==resident['uploads'] and
            resident['uploads']+resident['hits']==2*remaining.total() and
            resident['used_bytes']==gl.upload_bytes-start_bytes,'resident byte accounting')
    writes = gl.writes
    digest = sha256()
    points = batches = different_positions = bump_vertices = 0
    controls = {}
    routes = {'instance':0,'pull':0}
    reference = programs.reference(strict=True,firestorm=firestorm)
    for (page,route),items in groups.items():
        routes[route] += len(items)
        for part in scene.chunks(items):
            batch = scene.Batch(page,part,*dlls)
            expected = gl.draw(reference,batch.vertices,batch.indices,batch.reference_commands,
                               batch.rows,candidate=False)
            if firestorm:
                expected[:,[0,13]] = expected[:,[13,0]]
            # The fixed split position and historical combined position are
            # compared in separate columns, never substituted for each other.
            different_positions += int(changes(expected[:,0],expected[:,13]).any(axis=1).sum())
            digest.update(expected)
            def submit(kind,shadow):
                serial = gl.completed+1
                for item in part:
                    db.touch(item.location,serial)
                return gl.submit(batch,kind,shadow,serial)
            for path in (route,'instance' if route=='pull' else 'pull'):
                for shadow in (False,True):
                    actual = submit(path,shadow)
                    compare(batch,expected,actual,f'{path} shadow={shadow}')
                    del actual
                if path not in controls:
                    # Redirect the first instance to its paired placement.
                    # The other placement must carry its own packed tint.
                    old = batch.order[1]
                    batch.order[1] = batch.order[2]
                    got = submit(path,False)
                    batch.order[1] = old
                    mismatch = changes(expected,got)
                    require(mismatch[:,FIELDS.index('tint')].any() and not mismatch[batch.draw_ids!=0].any()
                            and not changes(got[batch.draw_ids==0],expected[batch.draw_ids==1]).any(),
                            'misdirected placement was undetected or affected another draw')
                    controls[path] = int(mismatch.sum())
                    del got, mismatch
            require(gl.writes==writes,'draw reuploaded static geometry')
            retire = 0
            for item in part:
                remaining[item.location.id] -= 1
                if not remaining[item.location.id]:
                    db.remove(item.location)
                    retire += 1
            db.collect(gl.completed-1)
            require(db.stats()['retired']==retire,'premature mesh retirement')
            db.collect(gl.completed)
            require(db.stats()['retired']==0,'retained completed mesh')
            batches += 1
            points += len(expected)
            bump_vertices += len(batch.bump)-1
            del expected
    end = db.stats()
    require(not any(end[k] for k in ('used_bytes','pages','live','retired')),'mesh leak')
    require(all(routes.values()) and not any(remaining.values()),'incomplete route coverage')
    return dict(**stats,placements=2*sum(routes.values()),primary_mesh_routes=routes,
                page_writes=gl.writes-start_writes,initial=resident,after_last_reader=end,
                batches=batches,indexed_points=points,private_bump_vertices=bump_vertices,
                floats_per_comparison=points*4*len(FIELDS),different_float_lanes_per_path=0,
                different_cpu_vertices=0,different_cpu_indices=0,
                split_vs_combined_different_positions=different_positions,
                misdirected_placement_different_lanes=controls,feedback_sha256=digest.hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--refresh',action='store_true',help='resample the private November corpus')
    parser.add_argument('--record',action='store_true',help='write checked-in results after both runs pass')
    args = parser.parse_args()
    ring = ring_library()
    library = store.build(WORK/'native')
    shaders = {(path,shadow):shader(path,shadow) for path in ('instance','pull') for shadow in (False,True)}
    baseline,faces,summary = real_faces.load(refresh=args.refresh)
    fixtures_list = fixtures.load(WORK)
    dlls = [ctypes.CDLL(str(oracle.build(firestorm=fs))) for fs in (False,True)]
    with store.Store(library) as db:
        raw,rejected = scene.diagnose(baseline,dlls,db)
    del baseline
    results = []
    for coherent in (True,False):
        gl = Pages(ring,coherent,shaders)
        try:
            result = dict(driver=gl.device,limits=gl.limits)
            for name,inputs in [('generated',scene.generated(fixtures_list)),('november',scene.sampled(faces))]:
                with store.Store(library,pages=8) as db:
                    result[name] = compare_store(gl,db,inputs,dlls,firestorm=not coherent)
                print('Compared',name, 'coherent', coherent, result[name])
            result['fenced_submissions'] = gl.submissions
            require(result['november']['initial']['uploads']==summary['sample_faces'] and
                    result['november']['primary_mesh_routes']['pull']==summary['sample_below_256'] and
                    result['generated']['initial']['uploads']==len(fixtures_list)*(1+2*len(cases.LOOKS))+6 and
                    result['generated']['wide_meshes']==6,'sample or policy coverage')
            results.append(result)
        finally:
            gl.close()
    require(results[0]==results[1],'contexts disagree')
    report = dict(spdx='GPL-3.0-or-later',chapter='36 part 2, offline mesh store',
                  contexts=['coherent, split reference','explicit flush, 7.2.5 reference'],
                  arithmetic='precise, private legacy bump UV1, synthetic transforms and palette',
                  compiler=subprocess.check_output(['slangc','-version'],stderr=subprocess.STDOUT,text=True).strip(),
                  shaders={f'{path}_{"shadow" if shadow else "main"}':sha256(code.encode()).hexdigest()
                           for (path,shadow),code in shaders.items()},
                  feedback_vec4s=FIELDS,face_writer_sha256_by_revision=oracle.METHOD_DIGEST,
                  fixture_sha256=sha256((WORK/'fixtures.bin').read_bytes()).hexdigest(),
                  generated_faces=len(fixtures_list),looks=list(cases.LOOKS),placements=list(cases.PLACEMENTS),
                  corpus=summary,raw_invalid_tangents_per_writer=raw,
                  raw_rejected_faces=rejected,inputs='Unmodified production LLVolume decoder output',
                  **results[0])
    text = json.dumps(report,indent=2,allow_nan=False)+'\n'
    (WORK/'result.json').write_text(text,encoding='utf-8',newline='\n')
    if args.record:
        RESULT.write_text(text,encoding='utf-8',newline='\n')
    print('PASS two storage paths, two position routes, two contexts. Report',WORK/'result.json')


if __name__ == '__main__':
    main()
