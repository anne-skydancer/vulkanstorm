# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare proxy and creator shadows on all visible full-detail front and rear receivers."""
import argparse
import ctypes as C
import json
import os
from pathlib import Path
import tempfile
from unittest.mock import patch

import crowd_raster as crowd
import numpy as np
import proxy_gpu_test as gpu
from replay import require,sha

U,I,P=gpu.U,gpu.I,gpu.P
SIDE=gpu.SIDE
TARGET=gpu.TARGET.with_name('proxy-self.json')


class Device(gpu.Device):
    """Keep the original cast, resolve and filtered receiver. Change only the face uniforms."""
    def open(self,src):
        super().open(src)
        fn=self.ctx['fn']
        self.camera=self.ctx['program']([(0x8B31,"""#version 460
layout(location=0) in vec3 position;
layout(location=0) uniform mat3 view;
layout(location=3) uniform vec4 fit;
out vec3 local;
void main() {
    local=position;
    vec3 p=view*position;
    gl_Position=vec4((p-fit.xyz)*fit.w,1.);
}
"""),(0x8B30,"""#version 460
in vec3 local;
layout(location=0) out vec4 position;
layout(location=1) out vec4 normal;
void main() {
    position=vec4(local,1.);
    normal=vec4(normalize(cross(dFdx(local),dFdy(local))),1.);
}
""")])
        self.view_fb=U()
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(self.view_fb))
        textures=(U*3)()
        fn('glCreateTextures',None,U,I,P)(0x0DE1,3,textures)
        for i,k in enumerate(textures):
            fn('glTextureStorage2D',None,U,I,U,I,I)(k,1,0x8CAC if i==2 else 0x8814,SIDE,SIDE)
            fn('glNamedFramebufferTexture',None,U,U,U,I)(
                self.view_fb,gpu.DEPTH if i==2 else gpu.COLOR+i,k,0)
        fn('glNamedFramebufferDrawBuffers',None,U,I,P)(self.view_fb,2,(U*2)(gpu.COLOR,gpu.COLOR+1))
        require(self.status(self.view_fb,gpu.FB)==0x8CD5,'invalid receiver framebuffer')
        self.check('receiver setup')

    def visible(self,full,axes):
        v,t=full
        axes=np.ascontiguousarray(axes,'f4')
        transformed=v@axes.T
        lo,hi=transformed.min(0),transformed.max(0)
        fit=np.array([*((lo+hi)*.5),1.94/max(hi-lo)],'f4')
        self.put(0,v)
        self.put(1,t)
        self.bind(gpu.FB,self.view_fb)
        self.use(self.camera)
        fn=self.ctx['fn']
        fn('glUniformMatrix3fv',None,I,I,C.c_ubyte,P)(0,1,1,axes.ctypes.data)
        fn('glUniform4fv',None,I,I,P)(3,1,fit.ctypes.data)
        self.enable(0x0B71)
        self.clear(0x1801,0,C.byref(C.c_float(1)))
        for k in range(2):
            self.clear(0x1800,k,(C.c_float*4)())
        self.elements(4,t.size,gpu.UINT,None)
        buffers=np.empty((2,SIDE,SIDE,4),'f4')
        for k,a in enumerate(buffers):
            fn('glReadBuffer',None,U)(gpu.COLOR+k)
            self.read(0,0,SIDE,SIDE,0x1908,gpu.FLOAT,a.ctypes.data)
        self.check('full geometry receiver')
        mask=buffers[0,:,:,3]>0
        xyz,normals=buffers[:,mask,:3]
        require(len(xyz)>10000 and np.isfinite(xyz).all() and np.isfinite(normals).all() and
                not (mask[0].any() or mask[-1].any() or mask[:,0].any() or mask[:,-1].any()),
                'invalid or clipped silhouette')
        return xyz,normals

    def put(self,slot,array):
        if slot==2:
            array[:,:3]=self.current
            array[0,3]=self.near_depth
            array[3,3]=self.far_depth
        super().put(slot,array)

    def evaluate(self,scene,views,centre,receivers):
        # A visible surface participates in at most one face of each cube.
        # Keep the actual reach test separate from the face depth test.
        xyz,normals=receivers
        rows=[]
        for view in views:
            if view.family!='point':
                continue
            origin=view.origin-centre
            direction=xyz-origin
            vx,vy,d=(direction@view.axes.T).T
            major=(d>view.near)&(d<view.far)&(abs(vx)<=d)&(abs(vy)<=d)
            select=major&(np.sum(direction**2,axis=1)<view.far**2)
            ids=np.flatnonzero(select)
            if not len(ids):
                continue
            facing=np.sum(direction[ids]*normals[ids],axis=1)<0
            self.current=np.vstack([origin,view.axes])
            self.near_depth,self.far_depth=view.near,view.far
            points=np.column_stack([271.5+256*vx[ids]/d[ids],271.5+256*vy[ids]/d[ids],
                                    np.zeros(len(ids)),d[ids]]).astype('f4')
            results=[]
            for name in ('full','proxy','body'):
                self.raster(*scene[name])
                result=self.query(points,far=view.far)
                require(np.isfinite(result).all() and result.min()>=-1.e-6 and result.max()<=1.000001,
                        'invalid shadow visibility')
                results.append(result)
            rows.append((ids,facing,np.stack(results)))
        require(rows,'no contributing point lights')
        return (np.concatenate([r[0] for r in rows]),np.concatenate([r[1] for r in rows]),
                np.hstack([r[2] for r in rows]),len(rows))


def summary(data):
    result=dict(receiver_light_pairs=int(data.shape[1]),reference_mean_visibility=float(data[0].mean()))
    for mode,candidate in zip(('proxy','body'),data[1:]):
        delta=candidate-data[0]
        error=np.abs(delta)
        result[mode]=dict(mean_absolute=float(error.mean()),p95=float(np.percentile(error,95)),
                          brighter_over_010=int((delta>.1).sum()),darker_over_010=int((delta<-.1).sum()),
                          brighter_over_050=int((delta>.5).sum()),darker_over_050=int((delta<-.5).sum()),
                          mean_signed=float(delta.mean()))
    return result


def measure(device,folder,poses):
    rows=[]
    all_pairs={'front':[],'back':[]}
    for scene,(tick,key,box,views) in zip(poses,crowd.tr.st.assignments(folder),strict=True):
        path=folder/'packets'/f'{tick}.m1'
        root=crowd.body.anchor(crowd.body.body_record(path.with_suffix('.m1g'),tick,key,path.read_bytes()),key)
        front,left,up=root[:3,:3].T
        centre=(np.array(box[:3])+box[3:])*.5
        for side,sign in [('front',1),('back',-1)]:
            receivers=device.visible(scene['full'],[sign*left,up,-sign*front])
            ids,facing,data,faces=device.evaluate(scene,views,centre,receivers)
            require(len(ids)>0 and facing.any(),'no illuminated receivers')
            count=len(receivers[0])
            row=dict(tick=tick,side=side,visible=count,point_faces_used=faces,
                     full_triangles=len(scene['full'][1]),proxy_triangles=len(scene['proxy'][1]),
                     in_range_pixels=len(np.unique(ids)),facing_pixels=len(np.unique(ids[facing])),
                     all_in_range=summary(data),facing=summary(data[:,facing]))
            rows.append(row)
            all_pairs[side].append((data,facing))
            print(tick,side,'visible',count,'pairs',data.shape[1],'facing',row['facing'],flush=True)
    by_view={}
    for side,values in all_pairs.items():
        require(len(values)==6,'incomplete pose series')
        data=np.hstack([v for v,_ in values])
        facing=np.concatenate([f for _,f in values])
        by_view[side]=dict(visible=sum(row['visible'] for row in rows if row['side']==side),
                           all_in_range=summary(data),facing=summary(data[:,facing]))
    return rows,by_view


def run(folder):
    gpu.TMP.mkdir(parents=True,exist_ok=True)
    with patch.dict(os.environ,TEMP=str(gpu.TMP),TMP=str(gpu.TMP)), tempfile.TemporaryDirectory(dir=gpu.TMP) as tmp:
        poses,*_=crowd.inputs(folder)
        src=gpu.stages(Path(tmp))
        g=Device(src)
        try:
            rows,aggregate=measure(g,folder,poses)
            return dict(device=g.ctx['get_string'](0x1F01).decode(),gl=g.ctx['get_string'](0x1F02).decode(),
                        glsl_sha256={k:sha(v.encode()) for k,v in src.items()},
                        source_sha256={p.name:sha(p.read_bytes()) for p in (Path(__file__),Path(gpu.__file__),
                                       Path(crowd.__file__),crowd.HEADER,crowd.ADAPTER)},
                        aggregate=aggregate,poses=rows,scope=[
                        'Six recorded poses of one wearer. All front and rear orthographic full-geometry pixels at 544 square.',
                        'Recorded admitted point lamps only. All samples inside reach and a matching cube face, plus geometric N.L positive subset.',
                        'Visibility is weighted equally per pixel and lamp. No BRDF, light intensity, other scene occluders, contact shadow or receiver normal offsets.',
                        'Only caster geometry changes. Reference and proxies use the embedded eight-sample, two-depth, four-gather receiver.',
                        'Every nonzero-base-alpha creator triangle is opaque and two sided. No alpha texture or wearer visibility masks.',
                        'Proxy includes 48 attachment patches in packet order, warm-cache model. Body excludes attachments.',
                        'An offline caster comparison. Neither in-world visual acceptance nor an estimate of final image luminance.'])
        finally:
            g.close()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8')
    print(json.dumps(result['aggregate'],indent=2))
