# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay point shadows on the recovered floor against direct triangle rays."""
import argparse
from collections import Counter
import ctypes as C
from dataclasses import replace
import json
import math
from pathlib import Path
import tempfile

import numpy as np

from avatar_test import fixture, VIEW
from replay import require, sha
from room import Camera, skin, unpack
from room_gpu import Renderer, U, I, P, UINT, FLOAT, DEPTH_TEST, FRAMEBUFFER, SAMPLES
from room_overflow import prepare, TICKS, TMP
from schedule_demand import census
from transmission_test import build
from venue_layouts import GUARD
import point_rays

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'point-quality.json'
W, H = 1024, 640
SIZES = (64, 128, 256, 512, 1024)
ATLAS = 4096
NEAR = .05
EMITTER = .00805  # kEmitterM * SOFTNESS_CENTRE
SHADERS = VIEW/'app_settings/shaders/class1/deferred'
X, Y, Z = np.eye(3)
# look, left, up in the world-aligned basis of stCubeFacePick
FACES = ((-Z,-X,Y), (X,-Z,Y), (-X,Z,Y), (Y,-X,Z), (-Y,-X,-Z), (Z,X,Y))


def stretched(coarse,n):
    """Two nearest blits as in blitTile, first the whole tile then its interior."""
    g = GUARD
    require(coarse.shape == (6,64,64) and g == 16 and n in (128,256),'unexpected growth ratio')
    outer,inner = n//64,(n-2*g)//(64-2*g)
    dst = coarse.repeat(outer,1).repeat(outer,2)
    dst[:,g:-g,g:-g] = coarse[:,g:-g,g:-g].repeat(inner,1).repeat(inner,2)
    return dst


def plane_depth(height,far,n):
    """Unobstructed infinite floor at a given distance below the lamp."""
    coord = (2*np.arange(n)+1-n)/(n-2*GUARD)
    cube = np.ones((6,n,n),np.float32)
    for i,(look,left,up) in enumerate(FACES):
        vertical = look[2]-left[2]*coord[None,:]+up[2]*coord[:,None]
        # Conventional depth at axial distance -height/vertical.
        z = (far/(far-NEAR))*(1+NEAR*vertical/height)
        cube[i] = np.where((z>=0)&(z<1),z,1)
    return cube


class Study(Renderer):
    """Private GL context. Render the maps with the existing Slang room rasterizer."""
    def _open(self, src):
        super()._open(src)
        fn = self.ctx['fn']
        fb = I()
        fn('glGetIntegerv',None,U,P)(0x8CA6,C.byref(fb))
        self.scene_fb = fb.value
        self.bind = fn('glBindFramebuffer',None,U,U)
        self.viewport = fn('glViewport',None,I,I,I,I)
        self.subread = fn('glGetTextureSubImage',None,U,I,I,I,I,I,I,I,U,U,I,P)
        self.upload = fn('glTextureSubImage2D',None,U,I,I,I,I,I,U,U,P)
        vert, base = fixture()
        # Use the viewer's angle calculation on a known flat geometric normal.
        # The fixture has no screen-depth occluder.
        common = (SHADERS/'shadowUtil.glsl').read_text(encoding='utf-8')
        start = common.index('vec3 shadowReceiverGeometry(')
        helper = common[start:common.index('\n}',start)+2]
        start = base.index('vec3 shadowReceiverGeometry(')
        base = base[:start]+'#define SHADOW_COMMON_NO_DEPTH\n'+helper+base[base.index('\n}',start)+2:]
        frag = base[:base.index('uniform float range_m;')] + """
layout(binding=1) uniform sampler2D floorPoint;
layout(location=0) out float result;
uniform vec3 lamp;
void main() {
    vec4 r = texelFetch(floorPoint,ivec2(gl_FragCoord.xy),0);
    result = r.w==0. ? -1. :
        sampleProjectorCubeShadowRGB(r.xyz-lamp,vec3(0,0,1),vec2(.5),1.,false).r;
}
"""
        self.lookup = self.ctx['program']([(0x8B31,vert),(0x8B30,frag)])
        with tempfile.TemporaryDirectory(dir=TMP) as scratch:
            plane = build(Path(scratch),'point_plane.slang','planeVisibility',[0,1,5],'frag')
        self.info['glsl_sha256']['planeVisibility'] = sha(plane.encode())
        self.plane = self.ctx['program']([(0x8B31,vert),(0x8B30,plane)])
        self.use(self.lookup)
        location = fn('glGetUniformLocation',I,U,C.c_char_p)
        def loc(name):
            i = location(self.lookup,name.encode())
            require(i>=0,'missing '+name)
            return i
        self.lamp = loc('lamp')
        self.grid = loc('proj_shadow_grid')
        self.cells = loc('proj_shadow_cells[0]')
        self.xyz = fn('glUniform3f',None,I,C.c_float,C.c_float,C.c_float)
        self.xyzw = fn('glUniform4f',None,I,*([C.c_float]*4))
        self.cell_array = fn('glUniform4fv',None,I,I,P)
        self.triangle = fn('glDrawArrays',None,U,I,I)
        self.xyzw(loc('proj_shadow_tile'),0,0,0,1/ATLAS)
        fn('glUniform2f',None,I,C.c_float,C.c_float)(loc('proj_shadow_light_size'),EMITTER,EMITTER)
        identity = np.eye(4,dtype=np.float32)
        fn('glUniformMatrix4fv',None,I,I,C.c_ubyte,P)(loc('proj_shadow_matrix'),1,0,identity.ctypes.data)
        ids = (U*3)()
        fn('glCreateTextures',None,U,I,P)(0x0DE1,3,ids)
        self.atlas,self.positions,self.output = ids
        storage = fn('glTextureStorage2D',None,U,I,U,I,I)
        storage(self.atlas,1,0x8CAC,ATLAS,ATLAS)
        storage(self.positions,1,0x8814,W,H)
        storage(self.output,1,0x822E,W,H)
        for unit,tex in enumerate((self.atlas,self.positions)):
            fn('glBindTextureUnit',None,U,U)(unit,tex)
        result_fb = U()
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(result_fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(result_fb,0x8CE0,self.output,0)
        require(fn('glCheckNamedFramebufferStatus',U,U,U)(result_fb,FRAMEBUFFER)==0x8CD5,'visibility target')
        self.result_fb = result_fb.value
        depth_fb = U()
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(depth_fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(depth_fb,0x8D00,self.atlas,0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(depth_fb,0)
        fn('glNamedFramebufferReadBuffer',None,U,U)(depth_fb,0)
        require(fn('glCheckNamedFramebufferStatus',U,U,U)(depth_fb,FRAMEBUFFER)==0x8CD5,'blit target')
        self.depth_fb = depth_fb.value
        self.blit = fn('glBlitNamedFramebuffer',None,U,U,*([I]*8),U,U)
        self._check('point lookup setup')

    def depth(self,camera,w,h):
        # Variable viewport within one square allocation. No blended draws.
        require(min(w,h)>0 and max(w,h)<=max(SIZES),'invalid viewport')
        self.width,self.height = w,h
        self.bind(FRAMEBUFFER,self.scene_fb)
        self.enable(DEPTH_TEST)
        self.viewport(0,0,w,h)
        stats = self._view(camera,[])
        require(stats['opaque'] and not stats['blended'],'solid control only')
        self.clear(0x1801,0,C.byref(C.c_float(0)))
        self.use(self.draw)
        self.elements(4,UINT,0,stats['opaque'],0)
        z = np.empty((h,w),np.float32)
        self.subread(self.targets[1],0,0,0,0,w,h,1,0x1902,FLOAT,z.nbytes,z.ctypes.data)
        self._check('point depth')
        return z  # bottom left, reversed Z

    def floor(self,camera,height):
        z = self.depth(camera,W,H)
        d = camera.near*camera.far/(camera.near+z.astype(float)*(camera.far-camera.near))
        x,y = np.meshgrid(np.arange(W)+.5-W/2,np.arange(H)+.5-H/2)
        ray = camera.at+(y[:,:,None]*camera.up-x[:,:,None]*camera.left)*(2*math.tan(.5*camera.fov)/H)
        plane = height-camera.eye[2]
        mask = (z>0)&(abs(d*ray[:,:,2]-plane)<.00025)
        require(mask.sum()>1000,'no visible floor')
        relative = ray[mask]*(plane/ray[mask,2,None])
        packed = np.zeros((H,W,4),np.float32)
        packed[mask,:3],packed[mask,3] = relative,1
        self.upload(self.positions,0,0,0,W,H,0x1908,FLOAT,packed.ctypes.data)
        return mask,relative+camera.eye

    def cube(self,light,far,n):
        fov = 2*math.atan(n/(n-2*GUARD))
        return np.stack([1-self.depth(Camera(light,*axes,fov,NEAR,far),n,n) for axes in FACES])

    def resize(self,maps,n):
        # Same atlas, disjoint rectangles as in resizeInPlace. Validate all
        # faces including the stretched strips outside the interior.
        expected = stretched(maps,n)
        dst = np.empty_like(expected)
        for src,face in zip(maps,dst,strict=True):
            self.upload(self.atlas,0,0,0,64,64,0x1902,FLOAT,src.ctypes.data)
            for g in (0,GUARD):
                self.blit(self.depth_fb,self.depth_fb,g,g,64-g,64-g,
                          256+g,g,256+n-g,n-g,0x0100,0x2600)
            self.subread(self.atlas,0,256,0,0,n,n,1,0x1902,FLOAT,face.nbytes,face.ctypes.data)
        self._check('nearest depth expansion')
        require(np.array_equal(dst,expected),'unexpected driver copy')
        return dst

    def visibility(self,relative,far,maps,stride=None,*,plane=False):
        n = maps.shape[-1]
        self.bind(FRAMEBUFFER,self.result_fb)
        self.disable(DEPTH_TEST)
        self.viewport(0,0,W,H)
        self.use(self.lookup)
        self.xyz(self.lamp,*relative)
        self.xyzw(self.grid,-1,NEAR,far,GUARD)
        cells = np.empty((6,4),np.float32)
        pitch = stride or n
        for i,z in enumerate(maps):
            x,y = i%3*pitch,i//3*pitch
            cells[i] = x,y,n,n-2*GUARD
            self.upload(self.atlas,0,x,y,n,n,0x1902,FLOAT,z.ctypes.data)
        self.cell_array(self.cells,6,cells.ctypes.data)
        if plane:
            self.use(self.plane)
            axes = [[*axis,0] for look,left,up in FACES for axis in (look,-left,up)]
            self._put(SAMPLES,np.array([[*relative,far],[NEAR,n,n-2*GUARD,pitch],[*Z,0],*axes],np.float32))
        self.triangle(4,0,3)
        out = np.empty((H,W),np.float32)
        self.texture_read(self.output,0,0x1903,FLOAT,out.nbytes,out.ctypes.data)
        self._check('point visibility')
        require(np.isfinite(out).all() and out.max()<1.001,'invalid visibility')
        return out


def geometry(frame):
    candidates,stats = prepare(frame,frame.scene)
    parts,mesh,planes = [],[],[]
    for slot,part,moving,_ in candidates:
        if moving or part.material.alpha!=0 or frame.scene.items[slot].lights:
            continue
        # Match the two-sided ray reference on all recovered solid triangles.
        parts.append(replace(part,material=replace(part.material,flags=part.material.flags|2)))
        xyz = skin(part)
        mesh.append(xyz[part.indices.reshape(-1,3)])
        dx,dy,dz = np.ptp(xyz,axis=0)
        if min(dx,dy)>9 and dz<.25 and 0<frame.camera.eye[2]-xyz[:,2].max()<3:
            planes.append(float(xyz[:,2].max()))
    require(len(planes)==1,'ambiguous floor slab')
    return parts,np.concatenate(mesh),planes[0],stats['empty_or_absent_objects']


def boundary(valid,blocked):
    # Only count true light/shade edges. Exclude the camera silhouette,
    # receiver holes and the radius limit. Grow by three four-neighbour steps.
    edge = np.zeros_like(valid)
    for a,b in [(np.s_[1:,:],np.s_[:-1,:]),(np.s_[:,1:],np.s_[:,:-1])]:
        cross = valid[a]&valid[b]&(blocked[a]!=blocked[b])
        edge[a] |= cross
        edge[b] |= cross
    for _ in range(3):
        x = edge.copy()
        x[1:] |= edge[:-1]
        x[:-1] |= edge[1:]
        x[:,1:] |= edge[:,:-1]
        x[:,:-1] |= edge[:,1:]
        edge = x&valid
    return edge


def compare(values,valid,edge,blocked):
    predicted = values<.5
    wrong = valid&(predicted!=blocked)
    return Counter(incorrect=int(wrong.sum()),near_edge=int((wrong&edge).sum()),
                   false_lit=int((wrong&blocked).sum()),false_dark=int((wrong&~blocked).sum()),
                   above_quarter_error=int((valid&(abs(values-(~blocked).astype(float))>.25)).sum()))


def describe(counts,total,band):
    require(total>band>0,'empty comparison')
    rows = []
    for mode,c in counts.items():
        require(c['incorrect']==c['false_lit']+c['false_dark'],'visibility accounting')
        rows.append(dict(mode=mode, **c, mismatch_percent=round(100*c['incorrect']/total,4),
                         edge_mismatch_percent=round(100*c['near_edge']/band,4)))
    return rows


def tick_study(gpu,folder,ref,private):
    tick = ref['tick']
    path = folder/'packets'/f'{tick}.m1'
    raw,payload = path.read_bytes(),path.with_suffix('.m1g').read_bytes()
    require(sha(raw)==ref['census_sha256'] and sha(payload)==ref['geometry_sha256'],'wrong recording')
    frame = unpack(raw,payload)
    parts,triangles,height,absent = geometry(frame)
    gpu.prepare(parts,share=True)
    mask,receivers = gpu.floor(frame.camera,height)
    _,lights,digest = census(folder,tick,frame.camera.eye)
    require(digest==ref['census_sha256'],'census changed')
    lamps = [(np.array(pose[:3]),1.5*params[6]) for _,spot,pose,params in lights
             if not spot and pose[2]>height]
    tests = []
    for light,far in lamps:
        valid = np.zeros_like(mask)
        valid[mask] = np.linalg.norm(receivers-light,axis=1)<far
        if valid.any():
            tests.append((light,far,valid))
    require(tests,'no in-range point lights')
    print(tick,len(triangles),'triangles',len(receivers),'floor pixels',len(tests),'lamps',flush=True)
    truth = point_rays.blocked(triangles,[l for l,_,_ in tests],receivers)
    counts,plane = {},Counter()
    total = dark = band = crossing = 0
    for index,((light,far,valid),hits) in enumerate(zip(tests,truth,strict=True)):
        blocked = np.zeros_like(mask)
        blocked[mask] = hits
        edge = boundary(valid,blocked)
        band += int(edge.sum())
        total += int(valid.sum())
        dark += int((valid&blocked).sum())
        crossing += int(edge.any())
        where = light-frame.camera.eye
        for value in (0.,1.):
            maps = np.full((6,128,128),value,np.float32)
            for use_plane in (False,True):
                out = gpu.visibility(where,far,maps,plane=use_plane)
                require(np.max(abs(out[valid]-value))<1e-5,'empty or filled point control')
        crops = {}
        def evaluate(name,maps,use_plane=False):
            v = gpu.visibility(where,far,maps,plane=use_plane)
            require(v[valid].min()>=-1e-5,'invalid receiver')
            counts.setdefault(name,Counter()).update(compare(v,valid,edge,blocked))
            if private:
                crops[name] = np.uint8(np.clip(v,0,1)*255+.5)
            return v
        for n in SIZES:
            maps = gpu.cube(light,far,n)
            mode = 'draw_'+str(n)
            native = evaluate(mode,maps)
            flat = plane_depth(light[2]-height,far,n)
            control = gpu.visibility(where,far,flat)
            plane[mode] += int((control[valid]<.5).sum())
            mode = 'plane_'+str(n)
            candidate = evaluate(mode,maps,True)
            clear = gpu.visibility(where,far,flat,plane=True)
            plane[mode] += int((clear[valid]<.5).sum())
            require(np.min(clear[valid])>.99999,'plane self-shadow')
            if n==64:
                for stride in (128,256):
                    copy = 'copy_64_to_'+str(stride)
                    evaluate(copy,gpu.resize(maps,stride))
                    v = gpu.visibility(where,far,gpu.resize(flat,stride))
                    plane[copy] += int((v[valid]<.5).sum())
                    # Preserve the source grid in a larger slot until a
                    # complete replacement is ready for publication.
                    moved = gpu.visibility(where,far,maps,stride=stride)
                    require(np.array_equal(native[valid],moved[valid]),'relocation changed visibility')
                    moved = gpu.visibility(where,far,maps,stride=stride,plane=True)
                    require(np.array_equal(candidate[valid],moved[valid]),'plane relocation changed visibility')
                    if private:
                        crops['flat_'+copy] = np.uint8(np.clip(v,0,1)*255+.5)
            if private:
                crops['flat_draw_'+str(n)] = np.uint8(np.clip(control,0,1)*255+.5)
        if private:
            private.mkdir(exist_ok=True,parents=True)
            np.savez_compressed(private/f'{tick}-{index}.npz',valid=valid,blocked=blocked,edge=edge,**crops)
    rows = describe(counts,total,band)
    print(tick,[(r['mode'],r['mismatch_percent'],r['edge_mismatch_percent']) for r in rows],flush=True)
    return dict(tick=tick,geometry_sha256=ref['geometry_sha256'],census_sha256=digest,
                missing_or_empty_objects=absent,solid_parts=len(parts),triangles=len(triangles),
                above_floor=len(lamps),in_range=len(tests),with_edges=crossing,floor_pixels=len(receivers),
                pairs=total,blocked=dark,edge_band=band,results=rows,unobstructed_false_dark=dict(plane))


def study(folder,private=None):
    point_rays.checks()
    reference = json.loads(TARGET.with_name('room-overflow.json').read_bytes())['samples']
    require(tuple(row['tick'] for row in reference)==TICKS,'incomplete sample series')
    with Study(max(SIZES),max(SIZES)) as gpu:
        rows = [tick_study(gpu,folder,row,private) for row in reference]
    total,band = (sum(r[key] for r in rows) for key in ('pairs','edge_band'))
    counts = {}
    for row in rows:
        for r in row['results']:
            counts.setdefault(r['mode'],Counter()).update({k:n for k,n in r.items() if isinstance(n,int)})
    util = SHADERS/'shadowStochasticUtil.glsl'
    plane = {mode:sum(r['unobstructed_false_dark'][mode] for r in rows) for mode in counts}
    return dict(spdx='GPL-3.0-or-later',**gpu.info,filter_sha256=sha(util.read_bytes()),
                normal_sha256=sha((SHADERS/'shadowUtil.glsl').read_bytes()),
                width=W,height=H,emitter_m=EMITTER,guard=GUARD,pairs=total,edge_band=band,
                relocated_64_exact_pairs_per_stride=total,relocation_strides=[128,256],unobstructed_false_dark=plane,
                blocked=sum(r['blocked'] for r in rows),results=describe(counts,total,band),samples=rows,
                method=[
                    'Three pinned room snapshots. Use the census selection of up to 16 point lights, retain above-floor lamps with at least one in-range receiver. Sphere radius is 1.5 times the light radius.',
                    'Render two-sided world opaque geometry from the recorded camera with room.slang. Use all depth hits within 0.25 mm of the unique broad thin slab top within 3 m below the camera. Reconstruct ray-plane intersections in double precision.',
                    'Compare each lamp and floor pixel to independent two-sided CPU triangle hits, excluding the 5 cm axial near cube and last 1 mm vertically above the floor.',
                    'Each size draws six new guarded faces. Convert reversed depth to conventional D32F. Invoke the viewer cube filter with the analytic floor normal and viewer angle offset. No contact occluder, transmission, fade or cone. Controls include empty and filled maps and an analytic infinite floor without blockers.',
                    'Separate Slang hard-source control on identical new depth. Bilinearly weight four depth comparisons at the plane distances of the actual texel rays. Use a 1 mm normal bias. Skip invalid plane intersections and renormalize. Reject a receiver with no valid taps. No blocker search or emitter softness.',
                    'Execute both GL_NEAREST depth blits as in blitTile. Compare every texel with integer replication, 2x then 3x inside for 128, 4x then 7x for 256. Filter at the destination size. Separately retain the 64 grid and guard at both larger spacings and require identical float visibility. No face is missing or mixed.',
                    'Visibility below 0.5 is classified as blocked. Count directed disagreements and absolute departure over 0.25. Edge band starts on both sides of four-neighbour reference crossings then grows three adjacent steps inside the valid mask.'
                ],limits=[
                    'Incomplete captured geometry. Excludes emitters, avatar and rigged groups, masks and blends. Floor selection is by height without object identity. Replay keeps the recorded vertical field of view at a fixed 16:10 aspect. Poses and lights are fixed within each comparison.',
                    'Binary centre rays test shadow placement. They do not predict the correct penumbra for an area emitter. Counts are unweighted visibility observations before light power, distance falloff, material response or tone mapping.',
                    'Uniform widths and temporary growth are controlled inputs, not inferred per-light settings from the walk. No video-frame correspondence, complete venue, viewer performance or image parity claim.'
                ])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path,help='optional local diagnostic masks')
    output = parser.add_mutually_exclusive_group()
    output.add_argument('--record',action='store_true')
    output.add_argument('--verify',action='store_true',help='exact replay on the recorded host')
    args = parser.parse_args()
    result = study(args.folder,args.private)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        require(result==json.loads(TARGET.read_bytes()),'point quality evidence differs')
    print(result['results'])
