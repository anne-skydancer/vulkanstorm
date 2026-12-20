# SPDX-License-Identifier: GPL-3.0-or-later
"""Chapter 36 part 1. Run via probe.cmd with a configured M1 build."""
import argparse
import ctypes
from hashlib import sha256
import json
from pathlib import Path
import subprocess

import numpy as np

from cases import Batch, LOOKS, PLACEMENTS
from driver import Driver, FIELDS, require
import fixtures
import oracle
import programs

HERE = Path(__file__).resolve().parent
WORK = HERE.parents[3]/'.fixture-tmp/m01/vertex-parity'
RESULT = HERE.parents[1]/'evidence/mesh-vertex.json'
CLIP, UV, SHADOW, EYE, COMBINED = map(FIELDS.index, ('clip','uv01','shadow','eye','combined'))


def digest(a):
    return sha256(a).hexdigest()


def changes(left, right):
    return left.view('u4') != right.view('u4')


def compare(batch, expected, actual, label):
    diff = changes(expected,actual)
    if diff.any():
        i,j,k = np.argwhere(diff)[0]
        raise AssertionError(f'{label}: {diff.sum()} mismatches, first at '
                             f'{batch.names[batch.draw_ids[i]]} point {i} {FIELDS[j]}[{k}] '
                             f'{expected[i,j,k]!r} vs {actual[i,j,k]!r}')
    return 0


def routed(batch, gl, code, field, *, candidate=False, rows=None):
    out = batch.draw(gl,code,candidate=candidate,rows=rows)
    out[:,[CLIP,field]] = out[:,[field,CLIP]]
    return out


def negative_controls(batch, gl, expected, source, rows):
    # The deliberately damaged programs are never packaged or used as references.
    damaged = source.replace('precise gl_Position;', '').replace('precise ', '')
    try:
        programs.precision_contract(damaged)
    except AssertionError:
        pass
    else:
        raise AssertionError('missing precise accepted by source gate')
    wrong_rotation, wrong_normal = rows.copy(), rows.copy()
    wrong_rotation[1:,38,0] *= -1
    wrong_normal[1:,28:32] = rows[1:,24:28]
    controls = {}
    for label, code, state, fields in [
            ('remove_precise', damaged, rows, FIELDS),
            ('compose_on_gpu', programs.candidate(WORK,combine=True), rows, ('combined',)),
            ('flip_rotation_sine',source,wrong_rotation,('uv01',)),
            ('position_as_normal_matrix',source,wrong_normal,('normal','tangent'))]:
        changed = changes(expected,batch.draw(gl,code,rows=state))
        by_field = {name:int(changed[:,i].sum()) for i,name in enumerate(FIELDS) if changed[:,i].any()}
        require(any(f in by_field for f in fields), f'{label} control failed')
        controls[label] = by_field
    require(batch.fast.get('position',0) and batch.fast.get('uv',0), '/fp:fast control failed')
    controls['msvc_fp_fast_unindexed'] = {k:int(v) for k,v in batch.fast.items()}
    return controls


def run(gl, batch):
    source = programs.candidate(WORK)
    shadow = programs.candidate(WORK,shadow=True)
    strict = batch.draw(gl,programs.reference(strict=True),candidate=False)
    original = batch.draw(gl,programs.reference(),candidate=False)
    # Check that gl_VertexID and baseVertex actually delivered the intended
    # CPU data, independently of comparisons between the shader paths.
    for field,cols in [('world',slice(0,3)),('normal',slice(4,7)),('tangent',slice(8,12)),
                       ('weights',slice(12,16)),('uv01',slice(16,20)),('uv2',slice(20,22))]:
        lane = batch.vertices[batch.indices,cols]
        require(not changes(lane,original[:,FIELDS.index(field),:lane.shape[1]]).any(),
                f'bad reference vertex fetch for {field}')
    rows = batch.rows.copy()
    rows[1:,43,3] = rows[1:,38,3] != 0  # private UV1 on legacy bump only
    direct = batch.draw(gl,source)
    mismatch = changes(strict,direct)
    affected = rows[batch.draw_ids+1,43,3] != 0
    bump_diff = mismatch[affected,UV,3]
    require(mismatch.sum() == bump_diff.sum(), 'unexpected difference outside bump V')
    report = {
        'strict_glsl_sha256': digest(source.encode()),
        'shadow_glsl_sha256': digest(shadow.encode()),
        'strict_feedback_sha256': digest(strict),
        'original_feedback_sha256': digest(original),
        'driver': gl.device,
        'direct_bump': {'indexed_v':int(affected.sum()), 'different_v':int(bump_diff.sum()),
                        'max_absolute':float(np.max(np.abs(strict[:,UV,3]-direct[:,UV,3])))},
        'mismatched_float_lanes_after_private_bump': {},
    }
    del mismatch, direct
    gates = report['mismatched_float_lanes_after_private_bump']
    for constrained,expected in [(False,original),(True,strict)]:
        policy = 'precise' if constrained else 'original'
        def check(name, actual):
            key = policy+'_'+name
            gates[key] = compare(batch,expected,actual,key)
        # 7.2.5 uses combined main clip for static geometry. Its rigged
        # palette source is different. Compare both in the same column order.
        check('firestorm',routed(batch,gl,programs.reference(firestorm=True,strict=constrained),COMBINED))
        check('reference_shadow',routed(batch,gl,programs.reference(shadow=True,strict=constrained),SHADOW))
        main_code, shadow_code = ((source,shadow) if constrained else
                                  tuple(map(programs.original_arithmetic,(source,shadow))))
        check('candidate',batch.draw(gl,main_code,rows=rows))
        check('candidate_shadow',routed(batch,gl,shadow_code,SHADOW,candidate=True,rows=rows))
    report['negative_controls'] = negative_controls(batch,gl,strict,source,rows)

    # Report the cross-policy difference separately. A same-policy pass does
    # not authorize replacing one of two passes using equality depth tests.
    report['mixed_precision'] = {}
    different = changes(original,strict)
    for name in PLACEMENTS:
        ids = np.array([s.startswith(name+'/') for s in batch.names])[batch.draw_ids]
        report['mixed_precision'][name] = {
            'points':int(ids.sum()),
            'different_main_positions':int(different[ids,CLIP].any(axis=1).sum()),
            'different_shadow_positions':int(different[ids,SHADOW].any(axis=1).sum()),
            'max_absolute_eye_axis':float(np.max(np.abs(strict[ids,EYE,:3]-original[ids,EYE,:3]))),
        }
    static = ~batch.rigged
    report['split_vs_725_static_main'] = {
        'points':int(static.sum()),
        'different_positions':int(changes(original[static,CLIP],original[static,COMBINED]).any(axis=1).sum()),
    }
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true',help='write checked-in evidence after successful runs')
    args = parser.parse_args()
    WORK.mkdir(exist_ok=True,parents=True)
    faces = fixtures.load(WORK)
    dlls = [ctypes.CDLL(str(oracle.build(**options)))
            for options in ({},{'firestorm':True},{'fast':True})]
    batch = Batch(faces,*dlls)
    results = []
    for trial in range(2):
        gl = Driver()
        try:
            results.append(run(gl,batch))
        finally:
            gl.close()
        print(f'Completed GL context {trial+1}',flush=True)
    require(results[0] == results[1], 'non-repeatable GL comparison')
    report = {
        'spdx': 'GPL-3.0-or-later',
        'chapter': '36 part 1, offline generated LLVolume faces',
        'contexts': len(results),
        'compiler': subprocess.check_output(['slangc','-version'],stderr=subprocess.STDOUT,text=True).strip(),
        'face_writer_sha256_by_revision': oracle.METHOD_DIGEST,
        'fixture_sha256': digest((WORK/'fixtures.bin').read_bytes()),
        'faces':len(faces), 'looks':list(LOOKS), 'draws':len(batch.commands),
        'vertices':len(batch.vertices), 'indexed_points':len(batch.indices),
        'rigged_points':int(batch.rigged.sum()), 'feedback_vec4s':FIELDS,
        'feedback_floats_per_comparison':len(batch.indices)*len(FIELDS)*4,
        'cpu_different_logical_vertices':0, 'cpu_different_indices':0,
        **results[0]
    }
    text = json.dumps(report,indent=2,allow_nan=False)+'\n'
    (WORK/'result.json').write_text(text,encoding='utf-8',newline='\n')
    if args.record:
        RESULT.write_text(text,encoding='utf-8',newline='\n')
    print(text)
    print('PASS same arithmetic and private bump UV1. Cross-policy differences reported separately.')


if __name__ == '__main__':
    main()
