# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the complete private lighting utility against the unchanged Stochastic one."""
import argparse
import ctypes as C
import json
from pathlib import Path
import re
import tempfile
import numpy as np

import viewer_receiver_test as base
from viewer_receiver_test import U,I,P,W,H,SIDE,RGBA,FLOAT,require

HEADER = base.HERE/'generated/proxy_caster.inl'
REPORT = base.REPORT.with_name('proxy-receiver.json')


def splice():
    edits = dict(re.findall(r'char (\w+)\[\]=R"PROXY\((.*?)\)PROXY";',HEADER.read_text(),re.S))
    text = base.LIVE.read_text(encoding='utf-8')
    for key in ('declarations','cube','narrow'):
        at = edits[key+'At']
        require(text.count(at)==1, 'ambiguous private transform')
        text = text.replace(at,edits[key]+at)
    return text


def suite(ctx, source):
    r = base.Renderer(ctx)
    prog = base.link(ctx,source)
    fn = ctx['fn']
    tex = U()
    fn('glCreateTextures',None,U,I,P)(base.ARRAY,1,C.byref(tex))
    fn('glTextureStorage3D',None,U,I,U,I,I,I)(tex,1,0x8236,SIDE,SIDE,6)
    for param in (0x2800,0x2801):
        fn('glTextureParameteri',None,U,U,I)(tex,param,0x2600)
    r.base(23,tex)
    for name,i in [(b'proj_shadow_atlas',0),(b'proj_shadow_trans_atlas',1),(b'proxyMap_0',23)]:
        r.uniform(prog,r.loc(prog,name),i)
    r.params(prog,'screen_res',W,H)
    r.params(prog,'proj_shadow_light_size',.02,.02)
    for face in range(6):
        r.params(prog,'proj_shadow_cells[%d]'%face,0,0,SIDE,512)
    projection=np.eye(4,dtype='f4')
    projection[3,:]=(0,0,-1,0)
    projection[0,0],projection[1,1]=.25,.5
    r.matrix(prog,r.loc(prog,b'projection_matrix'),1,1,projection.ctypes.data)
    r.base(0,r.direct[0])
    r.base(1,r.direct[1])
    bounds=fn('glProgramUniform4iv',None,U,I,I,P)
    counts=np.arange(1,7,dtype='u4')
    words=np.empty((6,SIDE,SIDE),'u4')
    rgb=np.empty((H,W,4),'f4')
    def populate(depth,tint,distance):
        z=np.full((SIDE,SIDE),depth,'f4')
        rgba=np.broadcast_to(np.array(tint,'f4'),(SIDE,SIDE,4)).copy()
        r.upload(r.direct[0],0,0,0,SIDE,SIDE,0x1902,FLOAT,z.ctypes.data)
        r.upload(r.direct[1],0,0,0,SIDE,SIDE,RGBA,FLOAT,rgba.ctypes.data)
        words[:]=((counts<<24)|int(round(4095*distance/12)))[:,None,None]
        r.upload3d(tex,0,0,0,0,SIDE,SIDE,6,0x8D94,0x1405,words.ctypes.data)
    def draw(program,face,*,enable=True,expired=False,contact=False):
        # Rotate both view normals and receiver into the lamp frame. The
        # physical ray remains perpendicular to the plate on all six sides.
        matrix=np.eye(4,dtype='f4')
        if face==6:
            # Off-axis points of an anisotropic narrow projector.
            k=12/(12-.05)
            matrix[:]=[[.9,0,-.5,0],[0,1.3,-.5,0],[0,0,-k,-k*.05],[0,0,-1,0]]
            r.params(program,'proj_shadow_grid',1,1,0,1)
        else:
            if face in (1,2,3,4):
                axis=(face-1)//2
                matrix[axis,axis]=matrix[2,2]=0
                matrix[2,axis]=1 if face%2 else -1
                matrix[axis,2]=-matrix[2,axis]
            if face==5:
                matrix[0,0]=matrix[2,2]=-1
            r.params(program,'proj_shadow_grid',-2,.05,12,16)
        r.params(program,'proj_shadow_tile',0,0,SIDE,1/SIDE)
        r.params(program,'proj_shadow_origin',0,0,0)
        r.matrix(program,r.loc(program,b'proj_shadow_matrix'),1,1,matrix.ctypes.data)
        r.uniform(program,r.loc(program,b'contact'),int(contact))
        if program==prog:
            r.params(program,'proxyFar',12 if enable else 0)
            box=np.tile(np.array([0,0,SIDE,SIDE],'i4'),(6,1))
            if expired: box.fill(0)
            bounds(prog,r.loc(prog,b'proxyBounds[0]'),6,box.ctypes.data)
        ctx['use'](program)
        r.clear(0x1800,0,(C.c_float*4)())
        r.draw(4,0,3)
        r.read(r.out,0,RGBA,FLOAT,rgb.nbytes,rgb.ctypes.data)
        r.check('full utility')
        require(np.isfinite(rgb).all() and (rgb[:,:,3]==1-(base.CENTRE & contact)).all(),'missing pixel')
        return rgb[:,:,:3].copy()

    rows=[]
    for label,depth,tint,distance,contact in [
        ('plain',1,(1,1,1,1),2,False),('tinted',1,(.25,.375,.75,.5),2,False),
        ('behind',1,(.25,.375,.75,.5),6,False),('fixed_solid',.2,(1,1,1,1),2,False),
        ('contact',1,(1,1,1,1),2,True)]:
        populate(depth,tint,distance)
        errors=[]
        for face in range(7):
            original=draw(r.live,face,contact=contact)
            for variant in [dict(enable=False),dict(expired=True)]:
                check=draw(prog,face,contact=contact,**variant)
                require(np.array_equal(original.view('u4'),check.view('u4')),label+' changed inactive lighting')
            actual=draw(prog,face,contact=contact)
            expected=original*(1-(int(counts[face%6])/8 if distance<4 else 0))
            err=float(np.abs(expected-actual).max())
            require(err<2e-6,f'{label} face {face} error {err}')
            if label=='plain': require(np.all(original==1),'expected lit static')
            if label=='tinted': require(np.allclose(original,tint[:3],atol=2e-5),'lost tint')
            if label=='fixed_solid': require(np.all(actual==0),'lost solid')
            errors.append(err)
        rows.append(dict(name=label,max_abs=max(errors)))
    return dict(spdx='GPL-3.0-or-later',gl=ctx['get_string'](0x1F02).decode(),
                device=ctx['get_string'](0x1F01).decode(),
                sha256={s.name:base.sha(s.read_bytes()) for s in (base.LIVE,base.COMMON,HEADER)},
                grid=[W,H],faces=6,narrow=1,cases=rows,inactive_bit_exact=True,
                scope='Complete Stochastic helpers. Synthetic geometry, packed depths, static depth and transmission.')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    with tempfile.TemporaryDirectory() as work,base.context() as ctx:
        source=Path(work)/'proxy.frag'
        source.write_text(splice(),encoding='utf-8')
        result=suite(ctx,source)
    text=json.dumps(result,indent=2,allow_nan=False)+'\n'
    if args.record: REPORT.write_text(text,encoding='utf-8')
    print(text)
