# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure camera-dependent shadow width on a fixed plane, using the viewer cube filter."""
import argparse
import ctypes as C
from io import BytesIO
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np

from avatar_test import fixture, REPO
import point_gap as pg
import point_quality as pq
from replay import require, sha

TARGET = pg.TARGET.with_name('point-orbit.json')
SIZE, WIDTH, STEPS = 512, 1024, 360
# Matrix and light origin are independently switchable.
MODES = {'viewer': (False, False), 'relative': (True, True),
         'matrix_only': (True, False), 'origin_only': (False, True)}


def cameras():
    with tempfile.TemporaryDirectory(dir=REPO/'.fixture-tmp/m01') as scratch:
        exe = Path(scratch)/'point_orbit.exe'
        subprocess.run(['g++', '-std=c++20', '-O2', '-ffp-contract=off',
                        '-I'+str(REPO/'build-vc180-m1/packages/include'),
                        Path(__file__).with_suffix('.cpp'), '-o', exe], check=True)
        data = np.loadtxt(BytesIO(subprocess.check_output([exe])), dtype='f4').reshape(2, STEPS, 56)
    require(np.isfinite(data).all() and (data[:, :, 1] == np.arange(STEPS)).all(), 'camera rows')
    require(np.all(data[:, :, 0] == np.array([[0], [3576]])), 'altitudes')
    return data


def program(gpu):
    vs, fs = fixture()
    # Same normal-offset code as point_quality. Supply the actual eye-space normal.
    common = (pq.SHADERS/'shadowUtil.glsl').read_text(encoding='utf-8')
    at = common.index('vec3 shadowReceiverGeometry(')
    normal = common[at:common.index('\n}', at)+2]
    base = (fs[:fs.index('vec3 shadowReceiverGeometry(')] + '#define SHADOW_COMMON_NO_DEPTH\n'
            + normal + fs[fs.index('// <G1-BEGIN>'):fs.index('uniform float range_m;')])
    prog = gpu.ctx['program']([(0x8B31, vs), (0x8B30, base + """
uniform mat4 floor_to_eye;
layout(location=0) out float result;
void main() {
    vec3 pos = (floor_to_eye * vec4((gl_FragCoord.x-512.)*.002,0,0,1)).xyz;
    vec3 norm = floor_to_eye[2].xyz;
    result = sampleProjectorCubeShadowRGB(pos,norm,vec2(.5),1.,false).r;
}""")])
    fn = gpu.ctx['fn']
    gpu.use(prog)

    def loc(name):
        p = fn('glGetUniformLocation', pq.I, pq.U, C.c_char_p)(prog, name.encode())
        require(p >= 0, 'missing '+name)
        return p

    gpu.xyzw(loc('proj_shadow_grid'), -1, pg.NEAR, pg.FAR, pq.GUARD)
    gpu.xyzw(loc('proj_shadow_tile'), 0, 0, 0, 1/pq.ATLAS)
    fn('glUniform2f', None, pq.I, C.c_float, C.c_float)(loc('proj_shadow_light_size'), pq.EMITTER, pq.EMITTER)
    cells = np.array([[i%3*SIZE, i//3*SIZE, SIZE, SIZE-2*pq.GUARD] for i in range(6)], 'f4')
    gpu.cell_array(loc('proj_shadow_cells[0]'), 6, cells.ctypes.data)
    mat = fn('glUniformMatrix4fv', None, pq.I, pq.I, C.c_ubyte, pq.P)
    return prog, mat, loc('floor_to_eye'), loc('proj_shadow_matrix'), loc('proj_shadow_origin')


def run(gpu, setup, rows, gap, mode, *, cyclic=True):
    prog, mat, view, lookup, origin = setup
    local_matrix, local_origin = MODES[mode]
    cube = pq.plane_depth(pg.HEIGHT-gap*.001, pg.FAR, SIZE)
    gpu.bind(pq.FRAMEBUFFER, gpu.result_fb)
    gpu.disable(pq.DEPTH_TEST)
    gpu.use(prog)
    for i, face in enumerate(cube):
        gpu.upload(gpu.atlas, 0, i%3*SIZE, i//3*SIZE, SIZE, SIZE, 0x1902, pq.FLOAT, face.ctypes.data)
    # Rows are independent orbit angles. Every column tests the same world receiver at every angle.
    for i, row in enumerate(rows):
        gpu.viewport(0, i, WIDTH, 1)
        mat(view, 1, 0, row[2:18].ctypes.data)
        mat(lookup, 1, 0, (row[34:50] if local_matrix else row[18:34]).ctypes.data)
        gpu.xyz(origin, *(row[53:56] if local_origin else row[50:53]))
        gpu.triangle(4, 0, 3)
    out = np.empty((pq.H, WIDTH), 'f4')
    gpu.texture_read(gpu.output, 0, 0x1903, pq.FLOAT, out.nbytes, out.ctypes.data)
    gpu._check('orbit')
    raw = out[:STEPS]
    require(np.isfinite(raw).all() and np.all(np.minimum(abs(raw), abs(raw-1)) < .00001), 'binary')
    dark = raw < .5
    width = dark.sum(1)*2
    require(not dark[:, [0, -1]].any(), 'line too short')
    if gap == 0:
        require(not dark.any(), 'floor self-shadow')
    elif local_matrix and local_origin:
        require(dark[:, WIDTH//2].all() and np.ptp(width) < 30, 'unstable reference')
    steps = abs(np.roll(width, -1)-width) if cyclic else abs(np.diff(width))
    i = int(steps.argmax())
    j = (i+1) % STEPS
    return dict(altitude_m=int(rows[0, 0]), approach=mode, gap_mm=round(gap, 6),
                min_median_max_mm=[float(v) for v in (width.min(), np.median(width), width.max())],
                largest_step_mm=int(steps[i]), degrees=[i, j], pair_mm=[int(width[i]), int(width[j])],
                dark_centre_count=int(dark[:, WIDTH//2].sum()), mask_sha256=sha(dark.tobytes()))


def measure():
    pg.controls()
    require(pg.HEIGHT == 4 and WIDTH == pq.W and STEPS <= pq.H, 'fixture dimensions')
    data = cameras()
    with pq.Study(WIDTH, WIDTH) as gpu:
        setup = program(gpu)
        results = [run(gpu, setup, m, gap, mode) for m in data
                   for gap in (0., pg.cutoff(SIZE)+1., pg.cutoff(SIZE)+.5)
                   for mode in MODES if gap or mode in ('viewer', 'relative')]
    return dict(spdx='GPL-3.0-or-later', host=gpu.info['device'], gl=gpu.info['gl'],
                filter_sha256=sha(pg.UTILITY.read_bytes()), matrix_input_sha256=sha(data.tobytes()),
                method='Synthetic 4 m overhead point light. 512 width, 16 guard per side, 360 one-degree steps. Identical 1024 point horizontal line at 2 mm spacing for each angle. Width equals total blocked length. Reference computes the light transform from camera-relative translation and transposed rigid rotation. Both use a camera-relative receiver and the same viewer filter.',
                limits='No venue depth, live emitter or object IDs. Synthetic GLM lookAt and direct receiver positions. Constant depths in each trial. Uniform plane near the cutoff required for this example. No material response, transmission, screen occlusion or unprojection.',
                results=results)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--record', action='store_true')
    action.add_argument('--verify', action='store_true', help='exact repeat on recorded host')
    args = parser.parse_args()
    evidence = measure()
    if args.record:
        TARGET.write_text(json.dumps(evidence, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    if args.verify:
        require(evidence == json.loads(TARGET.read_bytes()), 'orbit evidence drift')
    for r in evidence['results']:
        print(r['altitude_m'], r['approach'], r['gap_mm'], r['min_median_max_mm'], r['largest_step_mm'])
