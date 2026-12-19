# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate phantom coverage with the viewer's static shadow vertex and lamp lookup."""
import argparse
import ctypes as C
from io import BytesIO
import json
from pathlib import Path
import subprocess
import tempfile

import numpy as np

from avatar_test import REPO, fixture
import local_shadow
import point_quality as pq
from room_gpu import B, DEPTH_TEST, FLOAT, FRAMEBUFFER, I, P, U, VERTICES
from replay import require, sha

TARGET = pq.TARGET.with_name('projector-orbit.json')
STEPS, W = 180, 1024


def cameras(cases):
    with tempfile.TemporaryDirectory(dir=REPO/'.fixture-tmp/m01') as scratch:
        exe = Path(scratch)/'projector_orbit.exe'
        subprocess.run(['g++', '-std=c++20', '-O2', '-ffp-contract=off',
                        '-I'+str(REPO/'build-vc180-m1/packages/include'), '-I'+str(pq.VIEW),
                        Path(__file__).with_suffix('.cpp'), '-o', exe], check=True)
        args = ''.join(' '.join(map(str, case))+'\n' for case in cases)
        rows = np.loadtxt(BytesIO(subprocess.check_output([exe], input=args.encode())), dtype='f4')
    data = rows.reshape(len(cases), STEPS, 103)
    require(np.isfinite(data).all() and (data[:, :, 0] == np.arange(STEPS)).all(), 'camera rows')
    return data


def lookup():
    vs, base = fixture()
    common = (pq.SHADERS/'shadowUtil.glsl').read_text(encoding='utf-8')
    at = common.index('vec3 shadowReceiverGeometry(')
    normal = common[at:common.index('\n}', at)+2]
    util = (pq.SHADERS/'shadowStochasticUtil.glsl').read_text(encoding='utf-8')
    start = util.index('vec2 stSpotGradient(')
    gradient = util[start:util.index('\n}', start)+2]
    source = (base[:base.index('vec3 shadowReceiverGeometry(')] + '#define SHADOW_COMMON_NO_DEPTH\n'
              + normal + '\nuniform float spot_shadow_reach;\n' + gradient + '\n'
              + util[util.index('// <G1-BEGIN>'):util.index('float sampleProjectorShadow(')])
    return [(0x8B31, vs), (0x8B30, source + """
vec4 getPosition(vec2 uv) { return vec4(0.,0.,-1000.,1.); }
uniform mat4 floor_to_eye;
uniform bool area;
layout(location=0) out float result;
void main() {
    vec2 p = area ? (gl_FragCoord.xy-256.)*.004 : vec2((gl_FragCoord.x-512.)*.002,0);
    vec3 pos = (floor_to_eye * vec4(p,0,1)).xyz;
    result = sampleProjectorShadowRGB(pos, floor_to_eye[2].xyz, vec2(.5)).r;
}""")]


class Test:
    def __init__(self, gpu):
        self.g = gpu
        fn = gpu.ctx['fn']
        self.location = fn('glGetUniformLocation', I, U, C.c_char_p)
        self.mat = fn('glUniformMatrix4fv', None, I, I, B, P)
        self.attr = fn('glGetAttribLocation', I, U, C.c_char_p)
        self.scissor = fn('glScissor', None, I, I, I, I)
        fn('glClipControl', None, U, U)(0x8CA1, 0x935E)
        fn('glDepthFunc', None, U)(0x0201)
        gpu.disable(0x0B44)
        for i in range(1, 6):
            gpu.disable_attribute(gpu.vao, i)
        self.receiver = gpu.ctx['program'](lookup())
        gpu.use(self.receiver)
        self.flag = fn('glUniform1i', None, I, I)
        self.area = self.loc(self.receiver, 'area')
        self.view, self.transform, self.origin, self.grid, self.tile, self.cells = (
            self.loc(self.receiver, name) for name in ('floor_to_eye', 'proj_shadow_matrix',
            'proj_shadow_origin', 'proj_shadow_grid', 'proj_shadow_tile', 'proj_shadow_cells[0]'))
        fn('glUniform1f', None, I, C.c_float)(self.loc(self.receiver, 'spot_shadow_reach'), 128.)
        fn('glUniform2f', None, I, C.c_float, C.c_float)(
            self.loc(self.receiver, 'proj_shadow_light_size'), pq.EMITTER, pq.EMITTER)
        fn('glUniform1i', None, I, I)(self.loc(self.receiver, 'proj_shadow_trans_atlas'), 1)
        # No dither, transparency, contact occluder, texture or colour term.
        vs, fs = ['#version 430\n'+(pq.SHADERS/('shadow'+stage+'.glsl')).read_text()
                  for stage in ('V', 'F')]
        self.cast = gpu.ctx['program']([(0x8B31, vs), (0x8B30, fs)])
        vertex = '#version 430\n' + local_shadow.ASSET.read_text()
        self.split = gpu.ctx['program']([(0x8B31, vertex), (0x8B30, fs)])
        require(all(self.attr(s, b'position') == 0 for s in (self.cast, self.split)), 'position input')
        self.mvp = self.loc(self.cast, 'modelview_projection_matrix')
        self.model = self.loc(self.split, 'modelview_matrix')
        self.proj = self.loc(self.split, 'projection_matrix')
        self.g._check('fixture setup')

    def loc(self, prog, name):
        n = self.location(prog, name.encode())
        require(n >= 0, 'missing '+name)
        return n

    def depth(self, case, rows, local, blocker=False):
        altitude, distance, near, far, tangent, cube, size = case
        gpu = self.g
        v = np.zeros((6,16), 'f4')
        v[:, :2] = np.array([[-1,-1],[1,-1],[1,1],[-1,-1],[1,1],[-1,1]])*16
        v[:, 2] = altitude
        if blocker:
            # A second quad covers the left half, ten centimetres above the floor.
            b = v.copy()
            b[:, 0] = np.minimum(b[:, 0], 0.)
            b[:, 2] += .1
            v = np.concatenate((v,b))
        v[:, :2] += [120,162]
        gpu._put(VERTICES, v)
        gpu.bind(FRAMEBUFFER, gpu.depth_fb)
        gpu.viewport(0,0,size,size)
        gpu.enable(DEPTH_TEST)
        gpu.enable(0x0C11)
        self.scissor(0,0,size,size)
        gpu.write(1)
        gpu.clear(0x1801,0,C.byref(C.c_float(1)))
        if local:
            gpu.use(self.split)
            self.mat(self.model,1,0,rows[0,81:].ctypes.data)
            self.mat(self.proj,1,0,rows[0,65:].ctypes.data)
        else:
            gpu.use(self.cast)
            self.mat(self.mvp,1,0,rows[0,49:].ctypes.data)
        gpu.triangle(4,0,len(v))
        gpu.disable(0x0C11)
        gpu.disable(DEPTH_TEST)
        gpu.bind(FRAMEBUFFER,gpu.result_fb)
        depth = np.empty((size,size),'f4')
        gpu.subread(gpu.atlas,0,0,0,0,size,size,1,0x1902,FLOAT,depth.nbytes,depth.ctypes.data)
        gpu._check('caster')
        require(0 < depth.min() and depth.max() < 1 and np.ptp(depth[:,size//2:])<1.e-6, 'uncovered plane')
        if blocker:
            require(depth[:,:size//2].max() < depth[:,size//2:].min(), 'missing solid blocker')
        return float(depth[size//2,size//2])

    def sample(self, case, rows, local, area=False):
        altitude, distance, near, far, tangent, cube, size = case
        g = self.g
        g.use(self.receiver)
        self.flag(self.area, area)
        g.xyzw(self.grid, *([-1,near,far,16] if cube else [1,1,0,0]))
        g.xyzw(self.tile,0,0,size,1/pq.ATLAS)
        cells = np.tile(np.array([0,0,size,size-32],'f4'),(6,1))
        g.cell_array(self.cells,6,cells.ctypes.data)
        width, height = (512,512) if area else (W,len(rows))
        require(not area or len(rows)==1, 'one view per image')
        for i, row in enumerate(rows):
            g.viewport(0,i,width,height if area else 1)
            self.mat(self.view,1,0,row[1:].ctypes.data)
            self.mat(self.transform,1,0,row[33 if local else 17:].ctypes.data)
            g.xyz(self.origin,*(row[100:] if local else row[97:100]))
            g.triangle(4,0,3)
        out = np.empty((height,width),'f4')
        g.subread(g.output,0,0,0,0,width,height,1,0x1903,FLOAT,out.nbytes,out.ctypes.data)
        g._check('lighting')
        require(np.isfinite(out).all() and out.min()>=0 and out.max()<1.001, 'invalid visibility')
        return out < .5


NEARS = (.02, .025, .03, .035, .04, .05, .06, .07, .08, .09, .1, .11, .125, .15, .2)
SIZES = (512, 1024, 2048)
MODES = ('original', 'lookup_only', 'caster_only', 'both')
DEMO = (3576., 4., .05, 12., .5, 0, 1024)


def cases():
    grid = [(3576., 4., z, 12., t, 0, n) for z in NEARS for t in (.5, 1.) for n in SIZES]
    controls = [(h, 4., .05, 12., .5 if not cube else 1., cube, n)
                for h in (0., 3576.237, 4095.) for cube in (0,1) for n in SIZES]
    return grid + controls + [(3576., 4., .05, 12., 1., 1, 512)]


def interval(mask):
    span = 2*mask.sum(1)
    return dict(blocked=int(mask.sum()), min_max_mm=[int(span.min()), int(span.max())],
                max_step_mm=int(np.abs(span-np.roll(span,1)).max()))


def illustrate(study, rows, line, path):
    # Three views exactly two degrees apart. Report true 2-D coverage as
    # well as the centre-line sweep so a stripe cannot pass as a disc.
    jump = int(np.abs(line.sum(1)-np.roll(line.sum(1),-1)).argmax())
    indices = [(jump+d)%STEPS for d in (0,1,2)]
    panels = []
    for split,blocker in ((False,False),(True,False),(True,True)):
        study.depth(DEMO,rows,split,blocker)
        panels.append([study.sample(DEMO,rows[i:i+1],split,area=True) for i in indices])
    masks = np.array(panels)
    counts = masks.sum((2,3))
    require(np.ptp(counts[0]) > 20000 and counts[1].sum()==0, 'disc did not pulse or persistently dark')
    require(np.all(masks[2] == (np.arange(512)<256)), 'solid edge moved in 2D')
    y,x = np.ogrid[-255.5:256.,-255.5:256.]
    errors = []
    for m in masks[0]:
        ideal = x*x+y*y <= m.sum()/np.pi
        errors.append(round(float(np.count_nonzero(m!=ideal)/m.sum()),5))
    require(max(errors)<.05, 'not a centred disc')
    if path:
        from PIL import Image, ImageDraw, ImageFont
        board = Image.new('RGB',(1014,914),'#f8f8f6')
        draw = ImageDraw.Draw(board)
        font = ImageFont.truetype('segoeui.ttf',19)
        bold = ImageFont.truetype('segoeuib.ttf',22)
        draw.text((30,18),'One floor under a fixed projector',fill='#13283c',font=bold)
        draw.text((30,54),'GPU visibility masks  /  2.048 m square  /  dark pixels are in shadow',
                  fill='#40556a',font=font)
        for col,i in enumerate(indices):
            draw.text((350+252*col,99),f'{i*2}°',fill='#13283c',font=bold,anchor='mm')
        for row,labels in enumerate([('Original','Bare floor'),('Corrected','Bare floor'),
                                     ('Corrected','Solid left half')]):
            top = 124+252*row
            draw.text((30,top+89),labels[0],fill='#13283c',font=bold)
            draw.text((30,top+122),labels[1],fill='#40556a',font=font)
            for col,m in enumerate(masks[row]):
                color = np.where(m[:,:,None],[27,52,71],[221,230,232]).astype('uint8')
                board.paste(Image.fromarray(color).resize((240,240)),(230+252*col,top))
        board.save(path)
    return dict(degrees=[i*2 for i in indices], pixels=counts.tolist(),
                centred_disc_symmetric_difference_ratio=errors, masks_sha256=sha(masks.tobytes()))


def measure(image=None):
    vertex = local_shadow.check()
    samples = cases()
    data = cameras(samples)
    groups = {}
    detail = {}
    with pq.Study(W,W) as gpu:
        study = Test(gpu)
        for case,rows in zip(samples,data):
            altitude, distance, near, far, tangent, cube, size = case
            group = 'point' if cube else 'projector' if altitude == 3576. else 'altitude_control'
            total = groups.setdefault(group, {k:dict(failing_cases=0, blocked=0) for k in MODES})
            total['cases'] = total.get('cases',0)+1
            masks, mm = [], []
            for split in (False,True):
                z = study.depth(case,rows,split)
                mm.append(round((distance-near*far/(far-z*(far-near)))*1000,4))
                masks.extend(study.sample(case,rows,b) for b in (False,True))
            for mode,m in zip(MODES,masks):
                total[mode]['failing_cases'] += int(m.any())
                total[mode]['blocked'] += int(m.sum())
            require(not masks[3].any(), f'false shadow on bare floor {case}')
            require(abs(mm[1])<.25, f'excess depth error {case}')
            if altitude==0:
                require(not masks[0].any(), f'low altitude control {case}')
            if case==DEMO or case==(3576.,4.,.025,12.,.5,0,2048):
                label = 'pulse' if case==DEMO else 'lookup_regression'
                detail[label] = dict(case=case, caster_error_mm=mm,
                                     **{k:interval(m) for k,m in zip(MODES,masks)})
            if case==DEMO:
                detail['area'] = illustrate(study,rows,masks[0],image)
            # Opaque coverage must survive the change on every trial. Allow
            # one receiver sample on either side for the filtered penumbra.
            study.depth(case,rows,True,True)
            occluded = study.sample(case,rows,True)
            wrong = np.nonzero(occluded!=(np.arange(W)<W//2))[1]
            require(np.all((wrong>=W//2-1)&(wrong<=W//2)), f'solid edge {case}')
            total['edge_disagreements'] = total.get('edge_disagreements',0)+int(wrong.size)
    require(groups['projector']['original']['failing_cases']>0, 'missing negative control')
    require(detail['lookup_regression']['original']['blocked']==0 and
            detail['lookup_regression']['lookup_only']['blocked']>0, 'missing partial-fix control')
    return dict(spdx='GPL-3.0-or-later', host=gpu.info['device'],gl=gpu.info['gl'],
                vertex_sha256=vertex, filter_sha256=sha((pq.SHADERS/'shadowStochasticUtil.glsl').read_bytes()),
                case_fields='floor_m, distance_m, near_m, far_m, tan_half_fov, cube, width',
                description='Fixed downward light. 180 camera views, 1024 samples per view, 2 mm pitch. Two triangles, then a 100 mm raised blocker on the left. Depth32F, visibility below 0.5 counted as blocked. One face for the cube control.',
                limits='Synthetic geometry and direct eye-space receivers. No screen occlusion, tint, G-buffer unprojection, live lamp selection or venue depth.',
                samples_per_case=STEPS*W, view_sha256=sha(data.tobytes()), groups=groups, examples=detail)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--record', action='store_true')
    action.add_argument('--verify', action='store_true', help='exact repeat on recorded host')
    parser.add_argument('--image',type=Path)
    args = parser.parse_args()
    evidence = json.dumps(measure(args.image), indent=2, allow_nan=False)+'\n'
    if args.record:
        TARGET.write_text(evidence, encoding='utf-8', newline='\n')
    if args.verify:
        require(json.loads(evidence)==json.loads(TARGET.read_bytes()),'orbit evidence drift')
    print(evidence)
