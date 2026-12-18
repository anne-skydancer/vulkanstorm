# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent room controls. Supply one open Renderer with both dimensions >=64."""
from dataclasses import replace
import math

import numpy as np

from room import Camera, Light, Part, Surface, VERTEX
from vectors import check


def quad(z, base, **material):
    v = np.zeros(4,VERTEX)
    v['position'] = [(-1,-1,0),(1,-1,0),(1,1,0),(-1,1,0)]
    v['normal'] = (0,0,1)
    v['weights'][:,0] = 1
    v['uv'] = (.25,.25)
    pose = np.eye(4,dtype=np.float32)[None,:,:]
    pose[0,2,3] = 3576+z
    matte = Surface(base,(0,0,0),0,.7,0,1,.45)
    return Part(v,np.array([0,1,2,0,2,3],np.uint32),pose,replace(matte,**material),
                pose[0,:3,3],(int(z)+1,1),0)


def verify(r):
    check(min(r.width,r.height)>=64,'room control dimensions')
    view = Camera(np.array([0.,0.,3580.]),np.array([0,0,-1]),np.array([-1,0,0]),
                  np.array([0,1,0]),1.,.05,64.)
    centre = (r.height//2,r.width//2)
    rear = quad(0,(1,0,0,1))
    # Bottom-left, bottom-right, top-left and top-right form distinct probes.
    image = np.empty((64,64,4),np.uint8)
    image[:32,:32],image[:32,32:] = [255,0,255,0],[0,255,0,255]
    image[32:,:32],image[32:,32:] = [0,0,255,255],[64,128,192,255]
    front = quad(1,(1,1,1,1),alpha=2,texture=7,pixels=image)
    samples = {}

    def sample(name,expected,**changes):
        p = replace(front,material=replace(front.material,**changes))
        rgba,depth,_ = r.render([p,rear],view,[])
        np.testing.assert_allclose(rgba[centre],expected,atol=1,rtol=0,err_msg=name)
        samples[name] = rgba[centre].tolist()
        return float(depth[centre])

    back = sample('cutout',[255,0,0,255])
    solid = sample('repeat',[0,255,0,255],uv=(1,1,1.5,0,0))
    check(solid>back>0,'masked depth')
    rotation = (1,1,0,0,math.pi/2)
    sample('legacy_rotation',[0,0,255,255],uv=rotation)
    sample('pbr_rotation',[0,255,0,255],uv=rotation,pbr=True)
    sample('srgb',[64,128,192,255],uv=(1,1,.5,.5,0))
    half = np.full_like(image,[0,255,0,128])
    blend = sample('blend',[187,188,0,255],pixels=half,alpha=1)
    check(blend==back,'transparent draw changed opaque depth')
    _,_,textures = r.render([front,front,replace(rear,material=replace(rear.material,texture=3))],view,[])
    check((textures['textures'],textures['textured_parts'],textures['missing_texture_parts'])==(1,2,1),
          'residency accounting')
    lit = quad(0,(.25,.25,.25,1),flags=0)
    lamp = Light(np.array([.7,.1,3576.5]),(4,.2,.1),1.2)
    outside = Light(np.array([300.,0,3576.]),(2,2,2),4.)
    plain,_,_ = r.render([lit],view,[])
    direct,depth,_ = r.replay(view,[lamp])
    last,_,stats = r.replay(view,[outside]*65+[lamp])
    check(stats['light_words']==3 and np.any(plain!=direct),'point illumination')
    np.testing.assert_array_equal(direct,last)
    # Submission/offset test only. Ten thousand quads lie outside the view.
    off = quad(0,(1,0,0,1))
    off.palette[0,0,3] = 10000
    image,z,scale = r.render([off]*10000+[lit],view,[lamp])
    check(scale['draw_calls']==1 and scale['opaque']==10001,'indirect batching')
    np.testing.assert_array_equal(direct,image)
    np.testing.assert_array_equal(depth,z)
    return dict(samples=samples,cutout_depth=back,solid_depth=solid,
                resident_layers=textures['textures'],mapped_parts=textures['textured_parts'],
                missing_parts=textures['missing_texture_parts'],light_words=stats['light_words'],
                last_lamp=stats['lights'],lit_pixels=int(np.count_nonzero(np.any(plain!=direct,axis=2))),
                submitted=scale['opaque'],outside_view=10000,draw_calls=scale['draw_calls'])
