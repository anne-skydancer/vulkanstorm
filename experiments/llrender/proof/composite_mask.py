# SPDX-License-Identifier: GPL-3.0-or-later
"""Layered 8x D32F caster draw with a material per triangle and a UV per physical sample."""
from dataclasses import replace
from functools import cache
from pathlib import Path
import tempfile
from types import SimpleNamespace

import coverage_gpu as cg
import numpy as np
from replay import require
from room import Surface
from room_gpu import B, FLOAT, I, U, S, UINT, INSTANCES, MATERIAL, SERIAL, SSBO, TEXELS, TEXTURE_LIMIT


@cache
def stages():
    with tempfile.TemporaryDirectory(dir=cg.tr.REPO/'.fixture-tmp/m01') as tmp:
        def build(name, slots, stage, extensions=()):
            return cg.tr.build(Path(tmp),'composite_mask.slang',name,slots,stage,extensions)
        vert = build('maskVertex',[0,2],'vert',[cg.tr.EXT])
        frag = build('maskPixel',[2,6],'frag')
    require('sample layout(location = 0)' in frag and 'textureLod(' in frag and
            'discard;' in frag and 'early_fragment_tests' not in frag,
            'per-sample cutout semantics lost')
    return dict(maskVertex=vert, maskPixel=frag)


def shaders():
    return {**cg.shaders(), **stages()}


def pack(materials):
    images, layers, rows = [], {}, []
    for s in materials:
        require(s.alpha in (0,2), 'only solid and cutout modes supported')
        require(0<=s.base[3]<=1 and 0<=s.cutoff<=1 and len(s.uv)==5 and
                np.isfinite(s.uv).all(), 'invalid alpha or UV transform')
        layer = 0
        if s.alpha==2:
            if s.texture:
                p = s.pixels
                require(s.texture>0 and p is not None and p.dtype==np.uint8 and
                        p.shape==(TEXELS,TEXELS,4),'missing or invalid mask swatch')
                if s.texture not in layers:
                    require(len(images)<TEXTURE_LIMIT, 'mask texture limit')
                    images.append(p)
                    layers[s.texture] = len(images)
                layer = layers[s.texture]
                require(images[layer-1] is p or np.array_equal(images[layer-1],p),
                        'conflicting mask swatches')
            else:
                require(s.pixels is None, 'mask swatch has no texture identity')
        rows.append((*s.uv,layer,s.pbr,s.alpha,s.base[3],s.cutoff,0,0))
    return np.array(rows,'f4'), images


def stage(g,v,tri,uv,material_ids,materials,*,resident=False,encoder=pack):
    """Stage the current mesh and swatches once, before the first lamp.

    The producer owns the position and index buffers in resident mode.
    Keep the draw stream private to this GL owner until the last face.
    """
    g._active()
    g.mask_generation = getattr(g,'mask_generation',0)+1
    require(v.shape==(len(v),3) and tri.shape==(len(tri),3) and len(tri)>0 and
            uv.shape==(len(v),2) and material_ids.shape==(len(v),) and
            v.dtype==uv.dtype==np.float32 and tri.dtype==material_ids.dtype==np.uint32 and
            tri.max()<len(v) and material_ids.max()<len(materials) and
            np.isfinite(v).all() and np.isfinite(uv).all(), 'invalid cutout stream')
    ids = material_ids[tri]
    require((ids[:,0:1]==ids[:,1:]).all(), 'triangle crosses materials')
    rows, images = encoder(materials)
    if not hasattr(g,'mask_program'):
        src = stages()
        g.mask_program = g.ctx['program']([(0x8B31,src['maskVertex']),(0x8B30,src['maskPixel'])])
    # Do not overwrite the query or damage buffer in slot 2. Bind a
    # separate store for this draw and restore the original binding below.
    g._put(SERIAL,rows)
    g._textures(images)
    attrs = np.empty((len(v),3),'f4')
    attrs[:,:2] = uv
    attrs.view('u4')[:,2] = material_ids
    g._put(INSTANCES,attrs)
    if resident:
        # A previous vertex pass on the same GL stream already prepared
        # these positions and indices for the complete set of lamps.
        g._put(cg.COMMANDS,np.array([[tri.size,6,0,0,0]],'u4'))
        work = (0,1)
    else:
        work = cg.upload(g,v,tri)
    g._check('staged material streams')
    return g,g.mask_generation,work


def issue(raster,batch,timer=None):
    g,generation,work = batch
    require(raster.g is g and g.mask_generation==generation,'replaced material stream')
    require(raster.n==6 and raster.samples==8, 'expected six 8x layers')
    fn = g.ctx['fn']
    vao = raster.vaos[0]
    fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(vao,2,g.buffers[INSTANCES],0,12)
    for loc in (2,3):
        fn('glVertexArrayAttribBinding',None,U,U,U)(vao,loc,2)
        g.enable_attribute(vao,loc)
    fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(vao,2,2,FLOAT,0,0)
    fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(vao,3,1,UINT,8)
    original = raster.cast
    try:
        raster.cast = g.mask_program
        raster.base(SSBO,MATERIAL,g.buffers[SERIAL])
        raster.texture(6,g.albedo)
        if timer is not None:
            timer(raster,work)
        else:
            raster.draw(work)
    finally:
        raster.cast = original
        raster.base(SSBO,MATERIAL,g.buffers[MATERIAL])
        raster.texture(6,0)
        g.disable_attribute(vao,2)
        g.disable_attribute(vao,3)
    g._check('cutout caster')


def draw(raster,v,tri,uv,material_ids,materials):
    issue(raster,stage(raster.g,v,tri,uv,material_ids,materials))


def checker():
    # One asymmetric repeating checker. Vary scale, offset, rotation and
    # UV convention independently. The solid behind it catches discarded
    # samples and exercises the opposite winding. Depths are exactly dyadic.
    side, mid = cg.SIDE, cg.SIDE//2
    y,x = np.mgrid[:TEXELS,:TEXELS]
    image = np.full((TEXELS,TEXELS,4),255,'u1')
    image[:,:,3] = 255*(((x+2)//5+(y+1)//7)%2)
    solid = Surface((1,1,1,0),(0,0,0),0,1,0,0,.5)
    legacy = replace(solid,base=(1,1,1,.5),alpha=2,cutoff=.25,texture=1,
                     uv=(2,1,1/64,.5/64,np.pi/2),pixels=image)
    pbr = replace(legacy,pbr=True,uv=(1,2,-3/64,1.5/64,np.pi/2))
    vertices, uv, tri, ids = [], [], [], []
    for index,(left,right,top,d) in enumerate(((0,side,128,4),(0,mid,side,2),(mid,side,side,2))):
        a = len(vertices)
        for u,w in [(left,0),(right,0),(right,top),(left,top)]:
            vertices.append(((2*u/side-1)*d,(2*w/side-1)*d,d))
            uv.append((u/TEXELS,w/TEXELS))
            ids.append(index)
        tri.extend([[a,a+1,a+2],[a,a+2,a+3]] if index==1 else [[a+2,a+1,a],[a+3,a+2,a]])
    return (np.array(vertices,'f4'),np.array(tri,'u4'),np.array(uv,'f4'),
            np.array(ids,'u4'),[solid,legacy,pbr])


def expected(locations, pixels):
    # For equal white and black bilinear weights the cutoff is exactly
    # one half. None of the physical samples falls on a checker boundary.
    x = np.arange(cg.SIDE)[None,:,None]+.5+locations[:,0]
    y = np.arange(cg.SIDE)[:,None,None]+.5+locations[:,1]
    legacy = x < cg.SIDE/2
    u = np.where(legacy, 2*y-TEXELS/2+1, 2*(TEXELS-y)-3)
    v = np.where(legacy, TEXELS-x+.5, TEXELS+x-1.5)
    require(np.min(abs(u-u.round()))>0 and np.min(abs(v-v.round()))>0, 'ambiguous mask edge')
    # Across a checker corner, the nearest texel controls the sign of
    # (alpha - 0.5) on both sides. REPEAT wraps negative UVs as well.
    mask = pixels[np.floor(v).astype(int)%TEXELS, np.floor(u).astype(int)%TEXELS, 3]>0
    return np.where(mask,7/16,np.where(y<128,5/32,0)).astype('f4')


def controls(g,src):
    from coverage_cache import RG, HALF, SHAPE
    face = np.eye(4,dtype='f4')[[3,0,1,2]]
    face[0,3],face[3,3] = 1,9
    light = SimpleNamespace(slopes=np.zeros((6,2),'f4'), z0=np.full(6,.125,'f4'))
    gpu = cg.Coverage(g,src)
    raster = cg.cr.Raster(g,src,np.tile(face,(6,1,1)),8)
    try:
        v,tri,uv,ids,mats = checker()
        for bad in (replace(mats[1],pixels=None),replace(mats[1],alpha=1),replace(mats[1],alpha=3)):
            try:
                pack([bad])
            except ValueError:
                continue
            raise AssertionError('unsupported mask accepted')
        gpu.describe(raster,light,1)
        # A previous receiver or pending region update owns this slot.
        sentinel = np.arange(24,dtype='f4')
        g._put(MATERIAL,sentinel)
        draw(raster,v,tri,uv,ids,mats)
        restored = np.empty_like(sentinel)
        g.read(g.buffers[MATERIAL],0,restored.nbytes,restored.ctypes.data)
        require(np.array_equal(sentinel,restored) and raster.draws==1,'receiver store or draw count')
        gpu.publish(raster)
        truth = expected(raster.locations,mats[1].pixels)
        for layer in range(6):
            mismatch = np.count_nonzero(raster.read(layer)!=truth)
            require(not mismatch,f'{mismatch} incorrect checker samples on layer {layer}')
        data = np.empty((*SHAPE,2),'f2')
        g.texture_read(gpu.tex,0,RG,HALF,data.nbytes,data.ctypes.data)
        fraction = (truth>.125).mean(axis=2)
        partial = int(np.count_nonzero((fraction>0)&(fraction<1)))
        require(partial and (data[...,0]==fraction).all() and (data[...,1]==1).all(),
                'sample resolve mismatch')
        # Exact visibility at constant neighbourhoods. On edge queries,
        # compare the paired taps with independent direct cubic summation.
        rng = np.random.default_rng(42)
        q = np.column_stack((rng.uniform(16,cg.SIDE-17,(8192,2)),np.full(8192,.125),
                             rng.integers(6,size=8192))).astype('f4')
        values = gpu.evaluate(q,4)
        ref = cg.cpu_filter(data,q,True)
        error = float(abs(ref-values).max())
        require(error<.009 and (values[ref==0]==0).all() and (values[ref==1]==1).all(),
                f'four-read error {error}')
        # Evaluate overwrote slot 2 and raster.read unbound texture 6.
        # Resubmit reversed triangle order and require exactly the same result.
        gpu.describe(raster,light,2)
        draw(raster,v,tri[::-1],uv,ids,mats)
        gpu.publish(raster)
        require(np.array_equal(values,gpu.evaluate(q,4)), 'mask replay changed')
        # Neutral white has no texture token. Equality passes, the next
        # smaller float fails. Discard must expose the underlying solid.
        equal = replace(mats[1],texture=0,pixels=None,cutoff=.5)
        below = replace(equal,base=(1,1,1,np.nextafter(np.float32(.5),np.float32(0))))
        gpu.describe(raster,light,3)
        draw(raster,v,tri,uv,ids,[mats[0],equal,below])
        gpu.publish(raster)
        plain = np.zeros_like(truth)
        plain[:128] = 5/32
        plain[:,:cg.SIDE//2] = 7/16
        require(np.array_equal(raster.read(0),plain),'cutoff or untextured fallback')
        gpu.describe(raster,light,4)
        raster.draw(cg.upload(g,v,tri))
        gpu.publish(raster)
        require(raster.draws==4 and (raster.read(0)==7/16).all(),'opaque path did not recover')
        return dict(samples=truth.size*6, partial_texels=partial*6,
                    queries=len(q),max_cubic_error=error, rejected_materials=3,
                    cutoff_boundary=True, opaque_restored=True)
    finally:
        raster.close()


if __name__=='__main__':
    src = shaders()
    with cg.Renderer(cg.SIDE,cg.SIDE) as gpu:
        print(controls(gpu,src))
