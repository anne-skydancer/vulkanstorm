# SPDX-License-Identifier: GPL-3.0-or-later
"""Dense CPU reference, GL 4.6 run and GPU timer for virtual shadow transmission."""
import ctypes as C
import hashlib
import json
import math
import os
from pathlib import Path
import re
import runpy
import subprocess
import tempfile
from unittest.mock import patch

import numpy as np

import shade
from vectors import LAYERS, REV, SIDE, check, plane, world

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
N = SIDE*2
TINT = (.125, .25, .75)
FAR = 16.
# Layer order here is arbitrary. No reliance on sorting or the first depth.
STACKS = {
    'clear': [], 'opaque': [], 'sheet': [(3., TINT)], 'front': [(1., TINT)],
    'behind': [(3., TINT)], 'folds': [(3., TINT)], 'beyond': [(6., TINT)],
    'wall': [(5., (.2,)*3), (2., (.6,)*3)], 'between': [(5., (.2,)*3), (2., (.6,)*3)],
    'pair': [(3., TINT), (1., (.6,)*3)]
}


def build(tmp, name, entry, slots, stage='comp', extensions=(), *, fullscreen=False, first_zero=False,
          spirv_capability=None):
    def run(*cmd):
        return subprocess.check_output(cmd, cwd=tmp, text=True)
    glsl = 'test.'+stage
    for target, profile, file in [('glsl','glsl_460',glsl), ('spirv','spirv_1_5','test.spv')]:
        flags = ['-emit-spirv-directly'] if target == 'spirv' else []
        if target == 'spirv' and spirv_capability:
            flags.extend(['-capability',spirv_capability])
        run('slangc', HERE/name, '-entry', entry, '-target', target, '-profile', profile,
            '-line-directive-mode', 'none', *flags, '-o', file)
    src = (tmp/glsl).read_text()
    if fullscreen or first_zero:
        # Slang emits the Vulkan spelling even for text GLSL. Only for a
        # non-indexed draw with first=0, both IDs have exactly this value.
        check(stage == 'vert' and (not fullscreen or not slots), 'expected procedural draw')
        src = src.replace('gl_VertexIndex - gl_BaseVertex', 'gl_VertexID')
        check('gl_BaseVertex' not in src and 'gl_VertexIndex' not in src, 'unexpected draw parameters')
        src = src.replace('#extension GL_ARB_shader_draw_parameters : require\n', '')
        (tmp/glsl).write_text(src)
    required = re.findall(r'^#extension.*$',src,re.MULTILINE)
    check(src.startswith('#version 460\n') and required == [
        '#extension '+ext+' : require' for ext in extensions], 'GL requirements',entry,required)
    check(sorted(map(int,re.findall(r'\bbinding\s*=\s*(\d+)',src))) == slots, 'GL bindings')
    run('glslangValidator','-S',stage,glsl)
    run('spirv-val','--target-env','vulkan1.2','test.spv')
    ir = run('spirv-dis','test.spv')
    check(sorted(map(int,re.findall(r'\bBinding (\d+)',ir))) == slots, 'Vulkan bindings')
    check(re.findall(r'\bDescriptorSet (\d+)',ir) == ['0']*len(slots), 'Vulkan sets')
    return src


def pack(scene, fault=''):
    # Fill the physical pages directly. Shadow caster rasterisation is outside
    # this test. Never populate a transmitting layer hidden by opaque depth.
    depth = np.zeros((30,SIDE,SIDE),np.float32)
    sheets = np.zeros((60,SIDE,SIDE,4),np.uint16)  # unused storage poisons erroneous reads
    table = np.array([[layer, *REV] for layer in LAYERS],np.uint32)
    cursor = 0
    y,x = np.mgrid[:SIDE,:SIDE]
    for slot, layer in enumerate(LAYERS):
        res = N if slot < 24 else SIDE
        s = x + ((slot & 1)*SIDE if slot < 24 else 0)
        t = y + (((slot>>1) & 1)*SIDE if slot < 24 else 0)
        # Half plane at 2 m or receiving wall at 4 m.
        z = np.where(s < res//2, 2., FAR)
        if scene in ('clear','sheet','folds','between'):
            z.fill(FAR)
        elif scene == 'wall':
            z.fill(4.)
        depth[layer] = (.05*(FAR-z))/((FAR-.05)*z)
        first = cursor
        for distance,tint in STACKS[scene]:
            visible = z >= distance
            if scene == 'folds':
                r = np.hypot(s+.5-res/2,t+.5-res/2)/res
                visible &= (r < .10) | ((r > .20) & (r < .30))
            if np.any(visible):
                sheets[cursor].fill(65535)
                sheets[cursor,visible] = np.rint(np.array([*tint,distance/FAR])*65535)
                cursor += 1
        if cursor > first:
            table[slot,0] |= ((cursor-first)<<8) | (first<<10)
    if fault == 'overflow':
        table[:24,0] |= 3<<8
    elif fault == 'bad_address':
        table[:24,0] |= 63<<10
    elif fault:
        table[:24,{'owner':1, 'light':2, 'caster':3, 'missing':3}[fault]] += 1
        if fault == 'missing':
            table[24:,0] = 255
    return table,depth,sheets


def queries():
    # Phases on both sides of page boundaries, every face edge and corner.
    return ([world(face, x/1024, 0, 4.) for face in range(6) for x in range(-64,65)] +
            [world(face, x, y, 4.) for face in range(6)
             for x in (-1,-.9921875,0,.9921875,1) for y in (-1,-.9921875,0,.9921875,1)] +
            [world(4, x/128, 0, 4.) for x in range(-96,97)])


def dense(point, scene, root=False):
    # Independent double-precision face basis, area weights and ray events.
    # No reads from the packed textures, shader, or virtual page table.
    face,u,v,_ = plane(point)
    cx,cy = (u+1)*SIDE-.5,(v+1)*SIDE-.5
    total = np.zeros(3)
    res = SIDE if root else N
    for j in range(math.floor(cy)-1,math.floor(cy)+3):
        for i in range(math.floor(cx)-1,math.floor(cx)+3):
            wx = min(cx+2,i+1) - max(cx-1,i)
            wy = min(cy+2,j+1) - max(cy-1,j)
            ray = world(face,(i+.5)/SIDE-1,(j+.5)/SIDE-1)
            _,a,b,d = plane(ray)
            distance = math.hypot(*point) * d/math.hypot(*ray) - .001
            x,y = (min(res-1,int((q+1)*res/2)) for q in (a,b))
            blocked = scene in ('opaque','front','behind','beyond','pair') and x < res/2
            if (blocked and distance > 2) or (scene == 'wall' and distance > 4):
                continue
            rgb = np.ones(3)
            for depth,tint in STACKS[scene]:
                if scene == 'folds':
                    r = math.hypot((x+.5)/res-.5,(y+.5)/res-.5)
                    if .10 <= r <= .20 or r >= .30:
                        continue
                if distance > depth:
                    rgb *= tint
            total += rgb * wx * wy
    return total/9


def stream(points):
    q = np.zeros((len(points),8),np.uint32)
    q.view(np.float32)[:,:3] = points
    q[:,4:7] = REV
    return q

class Device:
    def __init__(self, *sources):
        # The standalone WGL helper parses argv at module scope.
        with patch('sys.argv', ['gl_test_context.py']):
            ctx = runpy.run_path(str(REPO/'scripts/perf/gl_test_context.py'))
        fn, u, i, p, s = ctx['fn'],C.c_uint,C.c_int,C.c_void_p,C.c_ssize_t
        self.ctx = ctx
        self.programs = [ctx['program']([(0x91B9,code)]) for code in sources]
        bind = fn('glBindBufferBase', None,u,u,u)
        self.use = ctx['use']
        self.dispatch = fn('glDispatchCompute', None,u,u,u)
        self.barrier = fn('glMemoryBarrier', None,u)
        self.read = fn('glGetNamedBufferSubData', None,u,s,s,p)
        self.allocate = fn('glNamedBufferData', None,u,s,p,u)
        self.upload = fn('glTextureSubImage3D', None,u,i,i,i,i,i,i,i,u,u,p)
        self.buffers = (u*3)()
        self.maps = (u*2)()
        fn('glCreateBuffers',None,i,p)(3,self.buffers)
        fn('glCreateTextures',None,u,i,p)(0x8C1A,2,self.maps)
        for name,slot,fmt,layers in zip(self.maps,[3,6],[0x8CAC,0x805B],[30,60]):
            fn('glTextureStorage3D',None,u,i,u,i,i,i)(name,1,fmt,SIDE,SIDE,layers)
            fn('glBindTextureUnit',None,u,u)(slot,name)
        for buf,slot in zip(self.buffers,[2,4,5]):
            bind(0x90D2,slot,buf)

    def inputs(self, points, lights=None, ranges=(FAR,FAR), *, plane_xy=None):
        q = stream(points)
        if plane_xy is not None:
            check(lights is None,'conflicting query formats')
            q.view(np.float32)[:,[3,7]] = plane_xy
        self.count = len(points)
        if lights is not None:
            check(self.count%2 == 0,'light pairs')
            self.count //= 2
            q.view(np.float32)[:,3] = np.tile(lights,self.count)
            q.view(np.float32)[:,7] = np.tile(ranges,self.count)
            q[1::2,4] += 1
        self.allocate(self.buffers[1],q.nbytes,q.ctypes.data,0x88E4)
        self.allocate(self.buffers[2],self.count*16,None,0x88E8)

    def scene(self, name, fault=''):
        return self.upload_pages(*pack(name,fault))

    def upload_pages(self, table, opaque, sheets):
        self.allocate(self.buffers[0],table.nbytes,table.ctypes.data,0x88E4)
        self.upload(self.maps[0],0,0,0,0,SIDE,SIDE,30,0x1902,0x1406,opaque.ctypes.data)
        self.upload(self.maps[1],0,0,0,0,SIDE,SIDE,60,0x1908,0x1403,sheets.ctypes.data)
        return int(np.sum((table[:,0]>>8)&3))

    def resolve(self, mode=0):
        self.use(self.programs[mode])
        self.dispatch((self.count+31)//32,1,1)
        self.barrier(0x0200)
        data = np.empty((self.count,4),np.uint32)
        self.read(self.buffers[2],0,data.nbytes,data.ctypes.data)
        check(self.ctx['gl'].glGetError()==0,'GL resolve')
        rgb = data.view(np.float32)
        return (rgb[:,1:2] if mode == 1 else rgb[:,:3]), data[:,3]

    def times(self, mode=0):
        # GPU duration only. Query retrieval and readback after all submissions.
        fn,u,p = self.ctx['fn'],C.c_uint,C.c_void_p
        ids = (u*31)()
        elapsed = 0x88BF
        fn('glGenQueries',None,C.c_int,p)(len(ids),ids)
        begin = fn('glBeginQuery',None,u,u)
        end = fn('glEndQuery',None,u)
        result = fn('glGetQueryObjectui64v',None,u,u,p)
        self.use(self.programs[mode])
        for timer in [None]*5+list(ids):
            if timer:
                begin(elapsed,timer)
            self.dispatch((self.count+31)//32,1,1)
            self.barrier(0x2000)
            if timer:
                end(elapsed)
        ns = C.c_uint64()
        times = []
        for timer in ids:
            result(timer,0x8866,C.byref(ns))
            times.append(ns.value*1e-6)
        fn('glDeleteQueries',None,C.c_int,p)(len(ids),ids)
        check(min(times)>0 and self.ctx['gl'].glGetError()==0,'GPU timer')
        return np.round(np.percentile(times,[50,95]),5).tolist()


def verify(dev):
    pts = queries()
    dev.inputs(pts)
    worst = 0.
    results = {}
    for scene in STACKS:
        dev.scene(scene)
        got,status = dev.resolve()
        check(not np.any(status), scene, 'quality')
        expected = np.array([dense(q,scene) for q in pts])
        np.testing.assert_allclose(got,expected,rtol=0,atol=1.6e-5,err_msg=scene)
        worst = max(worst,float(np.max(abs(got-expected))))
        results[scene] = got
    # Matched filter control. Applying a constant sheet before vs after the
    # opaque half plane has no effect on any ray that reaches the wall.
    dev.scene('opaque')
    old,invalid = dev.resolve(1)
    check(not np.any(invalid), 'opaque control')
    np.testing.assert_allclose(old[:,0],results['opaque'][:,0],rtol=0,atol=2e-6)
    np.testing.assert_allclose(results['behind'],results['front'],rtol=0,atol=2e-6)
    np.testing.assert_allclose(results['beyond'],results['opaque'],rtol=0,atol=2e-6)
    check(np.max(results['behind']-results['sheet']) <= 2e-6,'positive halo')
    check(np.ptp(results['folds'][:,0]) > .87,'lost sheet pattern')
    root = np.array([dense(q,'pair',True) for q in pts])
    faults = ['owner','light','caster','missing']
    for fault in faults:
        dev.scene('pair',fault)
        got,status = dev.resolve()
        missing = fault == 'missing'
        check(np.all(status == (2 if missing else 1)), fault, 'fallback')
        np.testing.assert_allclose(got,1 if missing else root,rtol=0,atol=1.6e-5,err_msg=fault)
    # Manually packed controls have no counter plane. The fine opaque
    # shadow survives unavailable tint, including a bad layer address.
    degraded = {}
    for fault in ('overflow','bad_address'):
        dev.scene('pair',fault)
        got,status = dev.resolve()
        np.testing.assert_array_equal(got,results['opaque'])
        np.testing.assert_array_equal(status,32*(got[:,0]>0))
        degraded[fault] = dict(blocked=int((status==0).sum()),tint_lost=int((status==32).sum()))
        check(all(degraded[fault].values()),'degenerate degraded test')
    dev.inputs([(0,0,0), (0,0,FAR), (1,0,FAR)])
    got,status = dev.resolve()
    check(np.all(status == 4) and np.all(got == 1),'range')
    return dict(queries_per_case=len(pts),cases=list(STACKS),fallback_cases=faults,degraded=degraded,
                max_dense_error=round(worst,9), peak_rgb=np.max(results['behind'],axis=0).astype(float).round(7).tolist())


def receiver_depth_control(dev):
    # One projection, a 60% pane at 2 m and a 20% pane at 5 m. Move the
    # receiver along the same ray. A wall at 4 m can receive and cast.
    dev.inputs([(0,0,d) for d in (1.,4.,6.)])
    results = {}
    for case,expected in [('between',[1.,.6,.12]),('wall',[1.,.6,0.])]:
        dev.scene(case)
        rgb,status = dev.resolve()
        check(not np.any(status),'receiver depth',case)
        target = np.broadcast_to(np.array(expected)[:,None],rgb.shape)
        np.testing.assert_allclose(rgb,target,atol=1.6e-5,rtol=0)
        results[case] = rgb[:,0].astype(float).round(7).tolist()
    return results


def pair_control(dev):
    # One wall and a nearer receiver. All samples fit the +Z face.
    # Each projection has independent page ownership in the same physical pool.
    table = np.zeros((60,4),np.uint32)
    depth = np.zeros((30,SIDE,SIDE),np.float32)
    sheets = np.zeros((60,SIDE,SIDE,4),np.uint16)
    for light,name in enumerate(('behind','folds')):
        src,z,rgba = pack(name)
        for offset,slot in enumerate((16,17,18,19,28)):
            address = int(src[slot,0])
            physical = LAYERS[5*light+offset]
            depth[physical] = z[address&255]
            flags = physical
            if (address>>8)&3:
                sheets[physical] = rgba[address>>10]
                flags |= (1<<8) | (physical<<10)
            table[30*light+slot] = [flags,REV[0]+light,*REV[1:]]
    occupied = dev.upload_pages(table,depth,sheets)
    xs = np.linspace(-3,3,769)
    points = [(p,0,d) for x in xs for p,d in [(x,8.), (x+.125,4.)]]
    expected = np.array([dense(q,'behind' if i%2==0 else 'folds')
                         for i,q in enumerate(points)]).reshape(-1,2,3)
    values = []
    for lights in [(1.,0.), (0.,.375), (1.,.375)]:
        dev.inputs(points,lights)
        rgb,status = dev.resolve(2)
        check(not np.any(status),'pair residency')
        target = lights[0]*expected[:,0] + lights[1]*expected[:,1]
        np.testing.assert_allclose(rgb,target,atol=1.6e-5,rtol=0)
        values.append(rgb)
    err = float(np.max(abs(values[0]+values[1]-values[2])))
    check(err < 2e-6,'per-light additivity',err)
    # The second projector crosses several folds over the whole wall, but
    # the central fold is constant over the entire first light's transition.
    region = abs(xs) <= .375
    area,shade,both = (v[region] for v in values)
    def excess(profile):
        return float(np.max(profile - np.maximum(profile[0],profile[-1])))
    check(np.ptp(values[1][:,0]) > .3 and np.ptp(shade,axis=0).max() < 2e-6,'shade control')
    check(np.all(np.diff(area,axis=0) >= -2e-6),'nonmonotone leaf edge')
    check(excess(area) < 2e-6 and excess(both) < 2e-6,'bright edge')
    np.testing.assert_allclose(both-both[0],area-area[0],atol=2e-6,rtol=0)
    # Room constraint. Distances are synthetic. At the wall only the area
    # projector reaches. Sweep the other light's intensity and invalidate
    # its pages. Neither operation may affect a single wall receiver.
    ranges = (12.,3.875)
    for strength in [0.,.375,8.]:
        dev.inputs(points,(1.,strength),ranges)
        wall,status = dev.resolve(2)
        check(np.all(status == 128),'incorrect light eligibility')
        np.testing.assert_array_equal(wall,values[0])
    # Inside the smaller light's range the folded pattern must survive.
    floor = [(p,0,d) for x in xs*.625 for p,d in [(x-.125,7.125),(x,3.125)]]
    dev.inputs(floor,(1.,.375),ranges)
    floor_rgb,status = dev.resolve(2)
    check(not np.any(status),'near receiver eligibility')
    dev.inputs(floor,(1.,0.),ranges)
    floor_area,_ = dev.resolve(2)
    pattern = .375*np.array([dense(q,'folds') for q in floor[1::2]])
    np.testing.assert_allclose(floor_rgb-floor_area,pattern,atol=1.6e-5,rtol=0)
    check(np.ptp(pattern[:,0]) > .3,'near receiver lost folds')
    # A missing shade must leave the area term intact and mark only the shade.
    table[30:,1] += 1
    dev.upload_pages(table,depth,sheets)
    dev.inputs(points,(1.,.375),ranges)
    wall,status = dev.resolve(2)
    check(np.all(status == 128),'out-of-range light accessed stale pages')
    np.testing.assert_array_equal(wall,values[0])
    dev.inputs(points,(1.,.375))
    fallback,status = dev.resolve(2)
    check(np.all(status == 32),'wrong per-light diagnostic')
    np.testing.assert_allclose(fallback,values[0]+.375,atol=2e-6,rtol=0)
    table[30:,1] -= 1
    dev.upload_pages(np.roll(table,30,axis=0).copy(),depth,sheets)
    # Neither light should accept a table belonging to the other.
    _,status = dev.resolve(2)
    check(np.all(status == 34),'cross-light ownership')
    # Both rays are open at this coordinate. The extra status must not
    # overlap the other light's missing-page or ineligibility codes.
    dev.inputs([(.5,0,8.),(.625,0,4.)],(1.,.375))
    flags = []
    for mask in [1,2,3]:
        damage = table.copy()
        if mask&1:
            damage[:30,0] |= 3<<8
        if mask&2:
            damage[30:,0] |= 3<<8
        dev.upload_pages(damage,depth,sheets)
        rgb,status = dev.resolve(2)
        check(status[0]==mask<<8,'tint status collision',mask,status)
        flags.append(int(status[0]))
        target = (1 if mask&1 else dense((.5,0,8.),'behind')) + .375*(
            1 if mask&2 else dense((.625,0,4.),'folds'))
        np.testing.assert_allclose(rgb[0],target,atol=1.6e-5,rtol=0)
    dev.upload_pages(table,depth,sheets)
    axis = (np.arange(512)+.5)/256-1
    x,y = np.meshgrid(axis*3,axis*3)
    grid = np.empty((x.size*2,3),np.float32)
    grid[::2] = np.column_stack((x.ravel(),y.ravel(),np.full(x.size,8.)))
    grid[1::2] = grid[::2] + [.125,0,-4]
    dev.inputs(grid,(1.,.375),ranges)
    _,status = dev.resolve(2)
    check(np.all(status == 128),'ineligible light in benchmark')
    area_only_ms = dev.times(2)
    dev.inputs(grid,(1.,.375))
    _,status = dev.resolve(2)
    check(not np.any(status),'pair benchmark footprint')
    return dict(receivers=len(xs),max_sum_error=err,missing_shade_status=32,degraded_flags=flags,
                wall_different=0,wall_status=128,synthetic_ranges_m=ranges,
                floor_max_error=float(np.max(abs(floor_rgb-floor_area-pattern))),
                area_only_ms_median_p95=area_only_ms,
                edge_samples=int(region.sum()),area_excess=excess(area),combined_excess=excess(both),
                shade_variation=float(np.max(np.ptp(shade,axis=0))),
                gpu_queries=x.size,occupied_sheet_pages=occupied,ms_median_p95=dev.times(2))


def bench(dev):
    axis = (np.arange(512)+.5)/256-1
    x,y = np.meshgrid(axis,axis)
    dev.inputs(np.column_stack([4*x.ravel(),-4*y.ravel(),np.full(x.size,4.)]))
    rows,layers = {},{}
    for scene in ('opaque','behind','pair','sheet','between'):
        layers[scene] = dev.scene(scene)
        if scene == 'opaque':
            rows['weighted_opaque'] = dev.times(1)
        rows[scene] = dev.times()
    return dict(queries=dev.count,warmups=5,trials=31,occupied_sheet_pages=layers,ms_median_p95=rows)


def main():
    scratch = REPO/'.fixture-tmp/m01'
    scratch.mkdir(parents=True,exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(scratch)
    with tempfile.TemporaryDirectory(dir=scratch) as work:
        src = build(Path(work),'transmission.slang','visibility',[2,3,4,5,6])
        baseline = build(Path(work),'weighted.slang','weighted',[2,3,4,5])
        pair = build(Path(work),'transmission.slang','litPair',[2,3,4,5,6])
        vs = build(Path(work),'shade.slang','shadeVertex',[],'vert')
        fs = build(Path(work),'shade.slang','shadeExit',[],'frag')
        dev = Device(src,baseline,pair)
        bulb = shade.verify(dev,vs,fs)
        bulb['glsl_sha256'] = [hashlib.sha256(code.encode()).hexdigest() for code in (vs,fs)]
        print(json.dumps(dict(glsl_sha256=hashlib.sha256(src.encode()).hexdigest(),
                              pair_glsl_sha256=hashlib.sha256(pair.encode()).hexdigest(),
                              internal_bulb=bulb,correctness=verify(dev),receiver_depth=receiver_depth_control(dev),
                              pair=pair_control(dev),gpu=bench(dev)),indent=2))


if __name__ == '__main__':
    main()
