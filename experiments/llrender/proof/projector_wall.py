# SPDX-License-Identifier: GPL-3.0-or-later
"""Fixed wide-projector depth on a bare wall. Run the viewer and proxy receivers on the GPU."""
import argparse
import ctypes as C
import json
from pathlib import Path
import tempfile
from unittest.mock import patch

import numpy as np

import viewer_receiver_test as base
from viewer_receiver_test import U, I, P, FLOAT, RGBA, SIDE, require
import proxy_receiver_test as proxy
import grid_build

W, H = 256, 128
ATLAS, G = 1024, 16
NEAR, FAR = .05, 12.
OUT = base.REPORT.with_name('projector-wall.json')


def scene(angle, roll):
    # The eye sees a 4 x 2 m rectangle of z=-4. The light looks at its
    # centre from a distance of 4 m. Rotate the shadow grid about that axis.
    a,b = np.radians([angle, roll])
    v = np.array([np.sin(a),0,np.cos(a)])
    right = np.array([np.cos(a),0,-np.sin(a)])
    up = np.array([0,1,0])
    lamp = np.array([0,0,-4])+4*v
    m = np.eye(4,dtype='f4')
    m[:3,:3] = [np.cos(b)*right+np.sin(b)*up,-np.sin(b)*right+np.cos(b)*up,v]
    m[:3,3] = -m[:3,:3] @ lamp
    # All four corners stay strictly within face zero.
    for x in (-2,2):
        for y in (-1,1):
            p = m @ [x,y,-4,1]
            require(NEAR < -p[2] < FAR and max(abs(p[:2])) < -p[2],'out of face')
    return lamp,m


def plane(n, m, guard=G, gap=0):
    # For each source texel intersect its ray with the same infinite wall.
    q = (2*np.arange(n)+1-n)/(n-2*guard)
    dz = q[None,:]*m[0,2]+q[:,None]*m[1,2]-m[2,2]
    depth = (FAR/(FAR-NEAR))*(1+NEAR*dz/(4*m[2,2]-gap))
    return np.where((depth>=0)&(depth<1),depth,1).astype('f4')


def suite(ctx, src, fixed):
    fn = ctx['fn']
    r = base.Renderer(ctx)
    prog = base.link(ctx,src)
    candidate = base.link(ctx,fixed)
    depth,frame,empty = U(),U(),U()
    fn('glCreateTextures',None,U,I,P)(base.TEX2D,1,C.byref(depth))
    fn('glTextureStorage2D',None,U,I,U,I,I)(depth,1,0x8CAC,ATLAS,ATLAS)
    fn('glCreateFramebuffers',None,I,P)(1,C.byref(frame))
    fn('glNamedFramebufferTexture',None,U,U,U,I)(frame,0x8D00,depth,0)
    for name in ('Read','Draw'):
        fn('glNamedFramebuffer'+name+'Buffer',None,U,U)(frame,0)
    require(fn('glCheckNamedFramebufferStatus',U,U,U)(frame,base.FRAMEBUFFER)==0x8cd5,'depth FBO')
    blit = fn('glBlitNamedFramebuffer',None,U,U,*([I]*8),U,U)
    fn('glCreateTextures',None,U,I,P)(base.ARRAY,1,C.byref(empty))
    fn('glTextureStorage3D',None,U,I,U,I,I,I)(empty,1,0x8236,SIDE,SIDE,6)
    fn('glClearTexImage',None,U,I,U,U,P)(empty,0,0x8D94,0x1405,None)
    for tex in (depth,empty):
        for attr in (0x2800,0x2801):
            fn('glTextureParameteri',None,U,U,I)(tex,attr,0x2600)
    r.base(0,depth)
    r.base(1,r.direct[1])
    r.base(23,empty)
    box = np.tile(np.array([0,0,SIDE,SIDE],'i4'),(6,1))
    for light in (prog,candidate):
        fn('glProgramUniform4iv',None,U,I,I,P)(light,r.loc(light,b'proxyBounds[0]'),6,box.ctypes.data)
        r.params(light,'proxyFar',FAR)
        r.uniform(light,r.loc(light,b'proxyMap_0'),23)
    projection = np.eye(4,dtype='f4')
    projection[3,:] = (0,0,-1,0)
    projection[0,0],projection[1,1] = 512/W,512/H
    programs = (r.live,prog,candidate)
    for program in programs:
        r.matrix(program,r.loc(program,b'projection_matrix'),1,1,projection.ctypes.data)
        r.uniform(program,r.loc(program,b'proj_shadow_atlas'),0)
        r.uniform(program,r.loc(program,b'proj_shadow_trans_atlas'),1)
        r.params(program,'screen_res',W,H)
        r.params(program,'proj_shadow_grid',-1,NEAR,FAR,G)
        r.params(program,'proj_shadow_tile',0,0,0,1/ATLAS)
        r.params(program,'proj_shadow_light_size',.00805,.00805)
    result = np.empty((H,W,4),'f4')

    def upload(z):
        n = len(z)
        r.upload(depth,0,0,0,n,n,0x1902,FLOAT,z.ctypes.data)

    def draw(n, x=0, face=0):
        images = []
        for program in programs:
            if face==6:
                r.params(program,'proj_shadow_tile',x,0,n,1/ATLAS)
            else:
                r.params(program,f'proj_shadow_cells[{face}]',x,0,n,n-2*G)
            ctx['use'](program)
            r.clear(0x1800,0,(C.c_float*4)())
            r.draw(4,0,3)
            r.read(r.out,0,RGBA,FLOAT,result.nbytes,result.ctypes.data)
            r.check('wall')
            require(np.isfinite(result).all() and (result[:,:,3]==1).all(),'incomplete wall')
            images.append(result[:,:,0].copy())
        require(np.array_equal(images[0].view('u4'),images[1].view('u4')),'empty proxy changed wall')
        return np.stack(images[1:])

    rows, blockers = [], []
    for angle,roll in [(0,0),(45,0),(45,30),(65,0),(65,30),(75,30),(85,30)]:
        lamp,m = scene(angle,roll)
        for program in programs:
            r.params(program,'proj_shadow_origin',*lamp)
            r.matrix(program,r.loc(program,b'proj_shadow_matrix'),1,1,m.ctypes.data)
        for z in [0,1]:
            upload(np.full((256,256),z,'f4'))
            require(np.all(draw(256)==z),'constant shadow control')
        for n in (64,128,256,544):
            upload(plane(n,m))
            native = draw(n)
            def row(dest,images):
                pixels,fixed_pixels = images
                rows.append(dict(angle=angle,roll=roll,producer=n,lookup=dest,
                                 below_half=int(np.count_nonzero(pixels<.5)),
                                 mean_loss=round(float(np.mean(1-pixels,dtype='f8')),7),
                                 new_below_half=int(np.count_nonzero(fixed_pixels<.5)),
                                 new_mean_loss=round(float(np.mean(1-fixed_pixels,dtype='f8')),7)))
            row(n,native)
            require(np.all(native[1]>.99999),'native wall self-shadow')
            # Place a real opaque sheet at 1.25 m lamp depth, filling
            # the left half of the cone.
            if n in (256,544):
                wall = plane(n,m)
                half = wall.copy()
                half[:,:n//2] = np.minimum(half[:,:n//2],FAR/(FAR-NEAR)*(1-NEAR/1.25))
                upload(half)
                before,after = draw(n)
                y,x = np.mgrid[:H,:W]
                dx = (x+.5-W/2)/64.
                dy = (y+.5-H/2)/64.
                pos = m[0,0]*dx+m[0,1]*dy
                # Exclude the filtered edge and the receiver's normal offset.
                inside = pos < -.25
                outside = pos > .25
                if inside.any():
                    require(np.max(after[inside])<.00001,'lost solid occluder')
                    require(np.min(after[outside])>.99999,'false shadow beside occluder')
                    blockers.append(dict(angle=angle,roll=roll,size=n,umbra=int(inside.sum()),
                                         clear=int(outside.sum())))
            if n>128:
                continue
            # Move the original rays without resampling. Use a power-of-two
            # atlas and the actual guarded two-blit enlargement for comparison.
            blit(frame,frame,0,0,n,n,512,0,512+n,n,0x0100,0x2600)
            require(np.array_equal(native,draw(n,512)),'producer-preserving relocation changed visibility')
            for dest in (128,256):
                if dest<=n:
                    continue
                for g in (0,G):
                    blit(frame,frame,g,g,n-g,n-g,512+g,g,512+dest-g,dest-g,0x0100,0x2600)
                row(dest,draw(dest,512))
    require(any(x['producer']!=x['lookup'] and x['new_below_half']>5000 for x in rows),
            'stretched negative control did not reproduce')
    # Rotate the same lamp ray into every cube basis, then compare the
    # perspective projector with identical FOV and no border. A parallel
    # sheet 10 cm closer along the wall normal checks near occluders.
    orientations = []
    for angle in (0,65,75,85):
        lamp,m = scene(angle,30)
        for face in range(7):
            rotate = np.eye(4,dtype='f4')
            if face in (1,2,3,4):
                axis = (face-1)//2
                rotate[axis,axis] = rotate[2,2] = 0
                rotate[2,axis] = 1 if face%2 else -1
                rotate[axis,2] = -rotate[2,axis]
            elif face==5:
                rotate[0,0] = rotate[2,2] = -1
            elif face==6:
                k = FAR/(FAR-NEAR)
                rotate[:] = [[.5,0,-.5,0],[0,.5,-.5,0],[0,0,-k,-k*NEAR],[0,0,-1,0]]
            grid = (1,1,0,0) if face==6 else (-1,NEAR,FAR,G)
            size = 512 if face==6 else 544
            matrix = rotate @ m
            for program in programs:
                r.params(program,'proj_shadow_origin',*lamp)
                r.params(program,'proj_shadow_grid',*grid)
                r.matrix(program,r.loc(program,b'proj_shadow_matrix'),1,1,matrix.ctypes.data)
            def sample(gap):
                upload(plane(size,m,0 if face==6 else G,gap))
                return draw(size,face=face)
            _,lit = sample(0)
            _,dark = sample(.10)
            require(np.min(lit)>.99999,f'bare wall {angle}/{face} {lit.min()}')
            require(np.max(dark)<.00001,f'near blocker {angle}/{face} {dark.max()}')
            orientations.append(dict(angle=angle,face=face,minimum_bare=float(lit.min()),
                                     maximum_blocked=float(dark.max())))
    return dict(spdx='GPL-3.0-or-later',gl=ctx['get_string'](0x1F02).decode(),
                device=ctx['get_string'](0x1F01).decode(),pixels=W*H,
                sha256={s.name:base.sha(s.read_bytes()) for s in (base.LIVE,base.COMMON,proxy.HEADER,grid_build.HEADER)},
                control_proxy_empty_bit_exact=True,relocation_exact=True,rows=rows,blockers=blockers,
                orientations=orientations,
                scope='Neutral cube and perspective projector. Analytic planar depth, empty proxy, no transmission. Angles in degrees.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as work,base.context() as ctx:
        src = Path(work)/'proxy.frag'
        src.write_text(proxy.splice(),encoding='utf-8')
        fixed = Path(work)/'grid.frag'
        fixed.write_text(grid_build.splice(),encoding='utf-8')
        with patch.object(base,'W',W),patch.object(base,'H',H):
            result = suite(ctx,src,fixed)
        result['integration'] = proxy.suite(ctx,fixed)['cases']
    if args.record:
        OUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    for row in result['rows']:
        print(*(row[k] for k in ('angle','roll','producer','lookup','below_half','mean_loss','new_below_half','new_mean_loss')))


if __name__=='__main__':
    main()
