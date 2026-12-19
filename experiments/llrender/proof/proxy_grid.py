# SPDX-License-Identifier: GPL-3.0-or-later
"""Explore bind-space grid attachment proxies on the six complete creator receiver sets.

python -B proxy_grid.py <M1 room folder>
"""
import argparse
import os
from pathlib import Path
import tempfile
from unittest.mock import patch

import proxy_self as baseline
import numpy as np
from replay import require

crowd,gpu=baseline.crowd,baseline.gpu
GRIDS=(10,16,24,32)


def shell(p,t):
    # One 14-point / 24-triangle patch from llproxygeometry.h. No original
    # index triples leave this path, even for an unreducible tiny input.
    n=min(192,t.size)
    j=np.arange(n,dtype='i8')
    start=j*t.size//n
    width=(j+1)*t.size//n-start
    ids=t.ravel()[start+((j*2654435761)&0xffffffff)%width]
    samples=p[ids]
    lo,hi=samples.min(0),samples.max(0)
    q=(samples-(hi+lo)*.5)/np.maximum(.5*(hi-lo),1e-6)
    chosen=[]
    for k in range(8):
        chosen.append(np.argmax(q@np.array([1 if (k>>a)&1 else -1 for a in range(3)])))
    faces=[]
    for k in range(3):
        u,v=1<<((k+1)%3),1<<((k+2)%3)
        for side in range(2):
            chosen.append(np.argmax((2*side-1)*q[:,k]-.2*(q*q).sum(1)))
            a=side<<k
            ring=[a,a+(u if side else v),a+u+v,a+(v if side else u),a]
            faces.extend((8+2*k+side,ring[i],ring[i+1]) for i in range(4))
    return ids[chosen][np.asarray(faces)]


def grid(p,tri,n):
    # The longest axis spans n intervals, with the grid anchored at the
    # minimum corner. Resolve exact nearest-point ties in source order.
    p=p.astype(float)
    lo=p.min(0)
    size=(p.max(0)-lo).max()
    if size>0:
        x=(p-lo)*(n/size)
        q=np.floor(x+.5).astype('i8')
        cell=(q[:,0]*(n+1)+q[:,1])*(n+1)+q[:,2]
        error=((x-q)**2).sum(1)
        order=np.lexsort((error,cell))
        keep=order[np.r_[True,np.diff(cell[order])!=0]]
        chosen=np.empty((n+1)**3,dtype='u4')
        chosen[cell[keep]]=keep
        mapped=chosen[cell[tri]]
        a,b,c=np.sort(mapped.astype('u8'),axis=1).T
        valid=(a!=b)&(b!=c)
        base=np.uint64(len(p))
        _,ids=np.unique(((a*base+b)*base+c)[valid],return_index=True)
        if 0<len(ids)<len(tri):
            return mapped[valid][np.sort(ids)],False
    return shell(p,tri),True


def scene(folder,tick,key,bounds,classic,mixed=False):
    parts=[]
    xyz,t,nz,coverage,digest=crowd.tr.st.geometry(folder,tick,key,bounds,
        on_part=lambda p,i,k: parts.append((p,i,k)))
    require(coverage['complete_linked_geometry'],'incomplete skin')
    centre=.5*(np.asarray(bounds[:3])+bounds[3:])
    xyz=(xyz-centre).astype('f4')
    v_body,t_body,_=crowd.body.person(folder,tick,key,centre)
    full=crowd.compact(xyz,t[nz].astype('u4'))
    is_body=np.repeat([kind=='body' for p,start,kind in parts],[p.indices.size//3 for p,start,kind in parts])
    hidden=(full[0],full[1][~is_body[nz]])
    panels={}
    for n in GRIDS:
        faces=[]
        body_faces=[]
        fallback=0
        body_fallback=0
        for p,start,kind in parts:
            if (kind=='body' and not classic) or p.material.base[3]==0:
                continue
            raw=p.indices.reshape(-1,3)
            remap,used_shell=grid(p.vertices['position'],raw,32 if mixed and kind=='body' else n)
            require(used_shell or len(remap)<len(raw),'unreduced')
            destination=body_faces if kind=='body' else faces
            destination.append(remap.astype('u4')+np.uint32(start))
            if kind=='body':
                body_fallback+=used_shell
            else:
                fallback+=used_shell
        v,tris=crowd.compact(xyz,np.vstack(faces))
        if classic:
            v_body,t_body=crowd.compact(xyz,np.vstack(body_faces))
            print('tick',tick,'grid',n,'classic vertices',len(v_body),'triangles',len(t_body),
                  'shells',body_fallback,'of',len(body_faces),flush=True)
        combined=(np.vstack((v,v_body)),np.vstack((tris,t_body+np.uint32(len(v)))))
        panels[n]=dict(full=full,proxy=(v,tris),body=combined)
        print('tick',tick,'grid',n,'attachment vertices',len(v),'triangles',len(tris),
              'shells',fallback,'of',len(faces),flush=True)
    return centre,panels,hidden


def summary(data):
    result=baseline.summary(data)
    return [(variant,*(round(result[variant][stat],5) for stat in ['mean_absolute','p95','mean_signed']),
             result[variant]['brighter_over_050'],result[variant]['darker_over_050'])
            for variant in ['proxy','body']]


def measure(device,folder,classic,mixed):
    results={side:{n:[] for n in GRIDS} for side in (['front','back','front_hidden','back_hidden'] if mixed else ['front','back'])}
    for tick,key,bounds,views in crowd.tr.st.assignments(folder):
        centre,panels,hidden=scene(folder,tick,key,bounds,classic,mixed)
        path=folder/'packets'/f'{tick}.m1'
        root=crowd.body.anchor(crowd.body.body_record(path.with_suffix('.m1g'),tick,key,path.read_bytes()),key)
        front,left,up=root[:3,:3].T
        for side,sign in [('front',1),('back',-1)]:
            receivers=device.visible(panels[GRIDS[0]]['full'],[sign*left,up,-sign*front])
            if mixed:
                # Same fit, same opaque attachment coverage. Check whether
                # hiding all classic surfaces changes the frontmost position.
                a=np.empty((gpu.SIDE,gpu.SIDE,4),'f4')
                b=np.empty_like(a)
                device.ctx['fn']('glReadBuffer',None,gpu.U)(gpu.COLOR)
                device.read(0,0,gpu.SIDE,gpu.SIDE,0x1908,gpu.FLOAT,a.ctypes.data)
                bare=device.visible(hidden,[sign*left,up,-sign*front])
                device.ctx['fn']('glReadBuffer',None,gpu.U)(gpu.COLOR)
                device.read(0,0,gpu.SIDE,gpu.SIDE,0x1908,gpu.FLOAT,b.ctypes.data)
                changed=(a[:,:,3]>0)&(np.max(np.abs(a-b),axis=2)>.0001)
                print('classic foremost',tick,side,changed.sum(),'of',len(receivers[0]),flush=True)
            for n,panel in panels.items():
                _,facing,data,_=device.evaluate(panel,views,centre,receivers)
                results[side][n].append((data,facing))
                print('tick',tick,side,n,'facing',summary(data[:,facing]),flush=True)
                if mixed:
                    _,facing,data,_=device.evaluate(dict(panel,full=hidden),views,centre,bare)
                    results[side+'_hidden'][n].append((data,facing))
    print('proxy = grid only, body = grid plus', 'classic grid' if classic else 'procedural body',
          'Metrics: MAE, p95, signed bias, leaks >.50, dark >.50')
    for side,rows in results.items():
        for n,values in rows.items():
            data=np.hstack([v for v,_ in values])
            facing=np.concatenate([f for _,f in values])
            print('total',side,n,'all',len(facing),summary(data),'facing',facing.sum(),summary(data[:,facing]))


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--classic',action='store_true',help='Use grid-reduced recorded body instead of the procedural body')
    parser.add_argument('--mixed',action='store_true',help='32 classic grid plus 10 or 16 attachments, also against completely hidden classic geometry')
    args=parser.parse_args()
    if args.mixed:
        GRIDS=(10,16)
    gpu.TMP.mkdir(parents=True,exist_ok=True)
    with patch.dict(os.environ,TEMP=str(gpu.TMP),TMP=str(gpu.TMP)), tempfile.TemporaryDirectory(dir=gpu.TMP) as tmp:
        g=baseline.Device(gpu.stages(Path(tmp)))
        try:
            measure(g,args.folder,args.classic or args.mixed,args.mixed)
        finally:
            g.close()
