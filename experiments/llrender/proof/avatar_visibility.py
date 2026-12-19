# SPDX-License-Identifier: GPL-3.0-or-later
"""Measure the viewer cube filter on every covered receiver of six poses."""
import argparse
from collections import Counter, defaultdict
import ctypes as C
import json
from pathlib import Path
import tempfile

import avatar_proxy as ap
import numpy as np
import point_rays
import triangle_replay as tr
from avatar_test import fixture
from point_quality import (ATLAS, EMITTER, FACES, GUARD, H, NEAR, SHADERS, SIZES,
                           Study, W)
from replay import require, sha
from room_gpu import (COLOUR, COMMANDS, DEPTH_TEST, ELAPSED, FLOAT, FRAMEBUFFER,
                      I, INDICES, P, U, UINT, VERTICES)
from transmission_test import build

TARGET = ap.TARGET.with_name('avatar-visibility.json')
SIDE = ap.SIDE
WARM, RUNS = ap.WARM, ap.RUNS
BASIS = np.array([(-left,up,look) for look,left,up in FACES])


class AvatarStudy(Study):
    def _open(self, src):
        super()._open(src)
        fn = self.ctx['fn']
        vert, base = fixture()
        common = (SHADERS/'shadowUtil.glsl').read_text(encoding='utf-8')
        start = common.index('vec3 shadowReceiverGeometry(')
        helper = common[start:common.index('\n}',start)+2]
        start = base.index('vec3 shadowReceiverGeometry(')
        base = base[:start]+'#define SHADOW_COMMON_NO_DEPTH\n'+helper+base[base.index('\n}',start)+2:]
        frag = base[:base.index('uniform float range_m;')] + """
layout(binding=1) uniform sampler2D bodyPoint;
layout(binding=2) uniform sampler2D bodyNormal;
layout(location=0) out float result;
uniform vec3 lamp;
void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec4 r = texelFetch(bodyPoint,pixel,0);
    vec3 n = texelFetch(bodyNormal,pixel,0).xyz;
    result = r.w==0. ? -1. :
        sampleProjectorCubeShadowRGB(r.xyz-lamp,n,vec2(.5),1.,false).r;
}
"""
        self.filter_hash = sha(frag.encode())
        self.lookup = self.ctx['program']([(0x8B31,vert),(0x8B30,frag)])
        self.use(self.lookup)
        location = fn('glGetUniformLocation',I,U,C.c_char_p)
        def loc(name):
            i = location(self.lookup,name.encode())
            require(i>=0,'missing '+name)
            return i
        self.lamp = loc('lamp')
        self.grid = loc('proj_shadow_grid')
        self.cells = loc('proj_shadow_cells[0]')
        self.xyzw(loc('proj_shadow_tile'),0,0,0,1/ATLAS)
        self.xyz(loc('proj_shadow_origin'),0,0,0)
        fn('glUniform2f',None,I,C.c_float,C.c_float)(loc('proj_shadow_light_size'),EMITTER,EMITTER)
        m = np.eye(4,dtype='f4')
        fn('glUniformMatrix4fv',None,I,I,C.c_ubyte,P)(loc('proj_shadow_matrix'),1,0,m.ctypes.data)
        self.normals = U()
        fn('glCreateTextures',None,U,I,P)(0x0DE1,1,C.byref(self.normals))
        fn('glTextureStorage2D',None,U,I,U,I,I)(self.normals,1,0x8814,W,H)
        fn('glBindTextureUnit',None,U,U)(2,self.normals)
        self._check('avatar filter')

    def views(self, src, v, tri, extra):
        """Draw all six views once. Fetch the actual winning triangle ID."""
        self.enable(DEPTH_TEST)
        self.viewport(0,0,SIDE,SIDE)
        gl = tr.Replay(self,dict(src,solid=src['id']),extra,side=SIDE)
        fn = self.ctx['fn']
        tex = U()
        fn('glCreateTextures',None,U,I,P)(0x8C1A,1,C.byref(tex))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(tex,1,0x8236,SIDE,SIDE,len(extra))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(gl.fb,COLOUR,tex,0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(gl.fb,COLOUR)
        require(fn('glCheckNamedFramebufferStatus',U,U,U)(gl.fb,FRAMEBUFFER)==0x8CD5,'ID target')
        self._put(VERTICES,v)
        self._put(INDICES,tri)
        self._put(COMMANDS,np.array([[tri.size,len(extra),0,0,0]],'u4'))
        self.use(gl.cast)
        depths = gl.depth((0,1))
        ids = np.empty(depths.shape,'u4')
        self.texture_read(tex,0,0x8D94,UINT,ids.nbytes,ids.ctypes.data)
        self._check('receiver primitive')
        where,normal,rear = reconstruct(depths,ids,extra,v,tri)
        require(len(where)<=W*H,'receiver target too small')
        packed = np.zeros((H,W,4),'f4')
        for target,data in ((self.positions,where),(self.normals,normal)):
            arr = packed.reshape(-1,4)[:len(where)]
            arr[:,:3],arr[:,3] = data,1
            self.upload(target,0,0,0,W,H,0x1908,FLOAT,packed.ctypes.data)
        return where,normal,rear

    def draw_points(self, src, v, tri, faces, n):
        """One layered submission per pose for the full admitted point set."""
        widened = faces.copy()
        widened[:,1:3,:3] *= (n-2*GUARD)/n
        self.viewport(0,0,n,n)
        gl = tr.Replay(self,src,widened,side=n)
        cmd,_ = tr.prepare(v,tri,widened)
        self._put(COMMANDS,cmd)
        self.use(gl.cast)
        work = (0,len(cmd))
        z = gl.depth(work)
        require(z.any(),'empty avatar shadow')
        queries = (U*(WARM+RUNS))()
        gl.queries(len(queries),queries)
        for q in queries:
            self.begin(ELAPSED,q)
            gl.draw(work)
            self.end(ELAPSED)
        timing = []
        for q in queries[WARM:]:
            t = C.c_uint64()
            self.timer(q,0x8866,C.byref(t))
            require(t.value>0,'empty GPU time')
            timing.append(t.value)
        self._check('point draw timing')
        return 1-z,timing,int(cmd[:,0].sum())//3


def reconstruct(depths,ids,cameras,v,tri):
    """As in avatar_proxy.probes, with a flat normal facing each body camera."""
    points,normals,rear = [],[],[]
    for i,(layer,indices,cam) in enumerate(zip(depths,ids,cameras,strict=True)):
        y,x = np.nonzero(layer)
        require(len(y) and min(y.min(),x.min())>0 and max(y.max(),x.max())<SIDE-1,'clipped body')
        n,f = float(cam[0,3]),float(cam[3,3])
        d = n*f/(n+layer[y,x].astype(float)*(f-n))
        rays = np.column_stack(((2*x+1)/SIDE-1,(2*y+1)/SIDE-1,np.ones(len(x))))
        direction = rays@np.linalg.inv(cam[1:,:3].astype(float)).T
        p = cam[0,:3]+d[:,None]*direction
        a,b,c = v[tri[indices[y,x]]].astype(float).transpose(1,0,2)
        normal = np.cross(b-a,c-a)
        mag = np.linalg.norm(normal,axis=1)
        require(mag.min()>0,'degenerate receiver')
        normal /= mag[:,None]
        normal[(direction*normal).sum(1)>0] *= -1
        require(np.abs(((p-a)*normal).sum(1)).max()<.001,'primitive plane mismatch')
        points.append(p)
        normals.append(normal)
        rear.append(np.full(len(p),i==0))
    return np.concatenate(points),np.concatenate(normals),np.concatenate(rear)


def reference(v,tri,where,normal,faces):
    """Transform the mesh and receivers rigidly into each face's coordinates.
    The ray worker's +Z endpoint exclusion is then exactly 1 mm towards the lamp
    along this face axis, even at grazing incidence. This is a geometric test,
    independent of projected depths, filtering, and normal or slope offsets.
    """
    by_lamp = defaultdict(dict)
    for i,face in enumerate(faces):
        idx, = np.flatnonzero((BASIS==face[1:,:3]).all((1,2)))
        require(face[0,3]==np.float32(NEAR),'different point near distance')
        rows = by_lamp[tuple(face[0,:3]),float(face[3,3])]
        require(idx not in rows,'ambiguous point lamp')
        rows[idx] = i
    for (lamp,far),indices in by_lamp.items():
        relative = where-lamp
        active = np.zeros(len(where),bool)
        blocked = np.zeros(len(where),bool)
        for idx in indices:
            basis = BASIS[idx].copy()
            basis[2] *= -1
            local = relative@basis.T
            u,t,d = local.T
            mask = (-d>NEAR)&(-d<far)&(abs(u)<-d)&(abs(t)<-d)
            if not mask.any():
                continue
            require(not (active&mask).any(),'duplicate face')
            mesh = ((v.astype(float)-lamp)@basis.T)[tri]
            blocked[mask] = point_rays.blocked(mesh,[[0.,0.,0.]],local[mask])[0]
            active |= mask
        facing = ((relative*normal).sum(1)<0)&(np.linalg.norm(relative,axis=1)<far)
        yield lamp,far,indices,active,blocked,facing


def metrics(values,valid,hits):
    lit = values>=.5
    return Counter(pairs=int(valid.sum()),blocked=int((valid&hits).sum()),
                   false_lit=int((valid&lit&hits).sum()),
                   false_dark=int((valid&~lit&~hits).sum()),
                   strong_false_lit=int((valid&(values>.9)&hits).sum()),
                   strong_false_dark=int((valid&(values<.1)&~hits).sum()))


def filled_control(relative,normal,far,valid,values):
    """A fully blocked cube must be dark except for far-plane escapes.

    Check the latter independently. Normal offsets can push the dominant
    coordinate beyond far while the original point remains just inside.
    Keep those pairs in every comparison with the geometric reference.
    """
    escaped = np.flatnonzero(valid&(values>=1.e-5))
    require(np.all(values[escaped]==1),'partial visibility on filled cube')
    if not len(escaped):
        return 0
    def smooth(a,b,t):
        x = np.clip((t-a)/(b-a),0,1)
        return x*x*(3-2*x)
    p = relative[escaped]
    light = -p/np.linalg.norm(p,axis=1)[:,None]
    n = normal[escaped]
    dp = (n*light).sum(1)
    sine = np.sqrt(1-np.clip(dp,0,1)**2)
    lit = smooth(-.05,.25,dp)
    term = smooth(-.15,.05,dp)*(1-lit)
    pitch = 2*abs(p).max(1)/(128-2*GUARD)
    shifted = (p+n*(np.clip(pitch,.008,.025)*sine*lit)[:,None]
               +light*(np.clip(.75*pitch,.008,.020)*term)[:,None])
    require(np.all(abs(shifted).max(1)>=far-1.e-5),'filled cube leaked inside frustum')
    return len(escaped)


def measure(gpu,folder,src,witness,index):
    tick = witness['tick']
    v,tri,nz,faces,_,_,meta = tr.recover(folder,tick)
    require(meta['geometry_sha256']==witness['geometry_sha256'],'different geometry')
    extra,points = ap.body_views(folder,tick,v)
    faces = faces[points]
    tri = tri[nz]
    where,normal,rear = gpu.views(src,v,tri,extra)
    require(len(where)==witness['receiver_pixels'],'receiver pixels changed')
    print(tick,len(where),'receivers',len(faces),'faces',flush=True)
    order = SIZES[index:]+SIZES[:index]
    data = {n:gpu.draw_points(src,v,tri,faces,n) for n in order}
    counts = {str(n):defaultdict(Counter) for n in SIZES}
    escaped = 0
    for lamp,far,indices,valid,blocked,facing in reference(v,tri,where,normal,faces):
        if not valid.any():
            continue
        for constant in (0.,1.):
            control = np.full((6,128,128),constant,'f4')
            checked = gpu.visibility(lamp,far,control).ravel()
            require(np.all(checked[len(where):]==-1),'invalid receiver contributed')
            if constant:
                require(abs(checked[:len(where)][valid]-1).max()<1.e-5,'empty cube shadowed')
            else:
                escaped += filled_control(where-lamp,normal,far,valid,checked[:len(where)])
        for n in SIZES:
            cube = np.ones((6,n,n),'f4')
            for idx,i in indices.items():
                cube[idx] = data[n][0][i]
            values = gpu.visibility(lamp,far,cube).ravel()[:len(where)]
            require(values.min()>=0,'invalid lookup')
            for group,mask in [('body',valid),('rear',valid&rear),('facing',valid&facing),
                               ('rear_facing',valid&facing&rear)]:
                counts[str(n)][group].update(metrics(values,mask,blocked))
    for row in counts.values():
        for group in ('body','rear'):
            require(row[group]['pairs']==witness['rows']['nonzero'][group+'_pairs'],'pair drift')
    print(tick,{n:(r['facing']['false_lit'],r['facing']['false_dark']) for n,r in counts.items()},flush=True)
    return dict(tick=tick,geometry_sha256=meta['geometry_sha256'],receiver_pixels=len(where),
                filled_128_far_escapes=escaped,
                points=len(points),triangles=len(tri),results=counts,
                triangle_instances={str(n):data[n][2] for n in SIZES}),{str(n):data[n][1] for n in SIZES}


def run(folder):
    point_rays.checks()
    src = tr.shaders()
    with tempfile.TemporaryDirectory(dir=point_rays.TMP) as tmp:
        src['id'] = build(Path(tmp),'avatar_visibility.slang','primitive',[],'frag')
    samples = []
    summary = {str(n):defaultdict(Counter) for n in SIZES}
    times = defaultdict(list)
    witness = json.loads(ap.TARGET.read_bytes())['samples']
    require(len(witness)==6,'incomplete pose control')
    with AvatarStudy(max(SIZES),max(SIZES)) as gpu:
        for index,record in enumerate(witness):
            sample,timing = measure(gpu,folder,src,record,index%len(SIZES))
            samples.append(sample)
            for n,row in sample['results'].items():
                times[n].extend(timing[n])
                for group,counts in row.items():
                    summary[n][group].update(counts)
    result = dict(spdx='GPL-3.0-or-later',device=gpu.info['device'],gl=gpu.info['gl'],
                  stages={k:sha(s.encode()) for k,s in src.items()},
                  filter_sha256=sha((SHADERS/'shadowStochasticUtil.glsl').read_bytes()),
                  fixture_sha256=gpu.filter_hash,guard=GUARD,emitter_m=EMITTER,side=SIDE,
                  warmup=WARM,runs_per_pose=RUNS,summary=summary,samples=samples,
                  method=[
                      'Match every point-face pair in avatar-proxy.json using the six enclosing full-detail views at each of six captured poses. Local minus X supplies the rear view. Preserve nonzero base alpha geometry with both windings for receivers and casters.',
                      'Use the geometric normal of the winning triangle, oriented toward each body camera. Rotate mesh and receivers to each admitted face. Trace double-precision centre rays omitting the 5 cm near cube and last 1 mm axially before the receiver.',
                      'Draw native guarded widths with triangle_replay.slang and invoke the viewer cube filter with angular offsets, receiver gradients, depth bias and PCF. Check clear and filled controls at 128. Verify any lit escape from the filled cube against the offset far clip and retain it. Visibility below 0.5 counts as blocked. Strong errors exceed 0.9 absolute visibility error.',
                      'Body and rear are the complete point-face comparisons. Facing subsets additionally require positive normal dot light direction and distance within lamp reach.',
                      'Each GPU interval covers the admitted point layers for one pose. Include the D32F layer clears and one indirect submission with 128-triangle cluster culling. Rotate first width by pose. Exclude CPU culling, uploads, skinning, readbacks and receiver evaluation.'
                  ],limits=[
                      'This is an isolated opaque self-shadow test. It excludes other casters, transparency, masked textures, shading normals, screen-space contacts, light weighting, fade and colour. Back-facing pairs need not contribute to direct lighting.',
                      'The reference measures binary centre-ray placement. A finite emitter can cause partial visibility. False-dark counts include silhouettes and do not by themselves establish acne.',
                      'Replay uses the earlier admitted lamp subset, controlled uniform widths and synthetic full-body cameras. No specific video event, live atlas allocation, frame rate or viewer GPU cost follows from this benchmark.'
                  ])
    return result,{n:tr.stats(t).tolist() for n,t in times.items()}


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    flags = parser.add_mutually_exclusive_group()
    flags.add_argument('--record',action='store_true')
    flags.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    result,times = run(args.folder)
    print(result['summary'],times)
    if args.record:
        result['gpu_ms_median_p95'] = times
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        expected = json.loads(TARGET.read_bytes())
        del expected['gpu_ms_median_p95']
        require(result==expected,'avatar visibility replay drift')
