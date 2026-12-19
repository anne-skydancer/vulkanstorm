# SPDX-License-Identifier: GPL-3.0-or-later
"""Rebuild one 8x D32F scratch target per pose. Persist only fixed occlusion bits."""
import argparse
import ctypes as C
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace

import coverage_gpu as cg
from coverage_fixture import figure
from coverage_raster import Raster, SIDE
import numpy as np
from replay import require, sha
from room_gpu import Renderer, COLOUR, DEPTH_TEST, FRAMEBUFFER, FLOAT, U, I, P

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'coverage-cache.json'
R8UI, RED_INTEGER, UBYTE, RG, HALF = 0x8232, 0x8D94, 0x1401, 0x8227, 0x140B
SHAPE = (6, SIDE, SIDE)


def shaders():
    src = cg.shaders()
    with tempfile.TemporaryDirectory(dir=cg.tr.REPO/'.fixture-tmp/m01') as tmp:
        src['fillRects'] = cg.tr.build(Path(tmp),'coverage_cache.slang','fillRects',[2],'vert',
                                       [cg.tr.EXT],first_zero=True)
        for name, slots in [('storeFixed', [3,4,8]), ('combinePose', [3,4,8,10])]:
            src[name] = cg.tr.build(Path(tmp), 'coverage_cache.slang', name, slots, 'frag')
    return src


class Cache:
    """Own only the fixed mask. Borrow the layered triangle, scratch and publication target."""
    def __init__(self, gpu):
        self.gpu = gpu
        g = gpu.g
        fn = g.ctx['fn']
        self.program = {name:g.ctx['program']([(0x8B31,gpu.src['fill']),(0x8B30,gpu.src[name])])
                        for name in ('storeFixed','combinePose')}
        self.patch = g.ctx['program']([(0x8B31,gpu.src['fillRects']),(0x8B30,gpu.src['combinePose'])])
        self.tex, self.fb = U(), U()
        fn('glCreateTextures',None,U,I,P)(cg.TARGET,1,C.byref(self.tex))
        fn('glTextureStorage3D',None,U,I,U,I,I,I)(self.tex,1,R8UI,SIDE,SIDE,6)
        for key in (0x2800,0x2801):
            fn('glTextureParameteri',None,U,U,I)(self.tex,key,0x2600)  # integer nearest
        fn('glCreateFramebuffers',None,I,P)(1,C.byref(self.fb))
        fn('glNamedFramebufferTexture',None,U,U,U,I)(self.fb,COLOUR,self.tex,0)
        fn('glNamedFramebufferDrawBuffer',None,U,U)(self.fb,COLOUR)
        require(fn('glCheckNamedFramebufferStatus',U,U,U)(self.fb,FRAMEBUFFER)==0x8CD5,'mask FBO')
        self.clear = fn('glClearTexImage',None,U,I,U,U,P)
        self.fixed = None
        g._check('fixed sample mask setup')

    def key(self, raster, light):
        # Pose changes only the dynamic pass. Keep exact descriptors along
        # with allocation, owner, projection, static and plane revisions.
        t = self.gpu.table
        return tuple(v.tobytes() for v in (t[:,0], t[:,3,2], light.faces,
                                           light.slopes, light.z0, raster.locations))

    def apply(self, raster, light, *, build=False, patches=False):
        gpu = self.gpu
        g = gpu.g
        require(raster.samples==8 and raster.n==6, '8 samples and 6 layers required')
        key = self.key(raster, light)
        if build:
            require(self.fixed is None and not patches, 'duplicate or partial static build')
        else:
            require(self.fixed==key, 'stale fixed mask')
            gpu.texture(10, self.tex)
        gpu.bind(FRAMEBUFFER, self.fb if build else gpu.fb)
        gpu.select(gpu.vao)
        gpu.texture(8, raster.tex)
        g.disable(DEPTH_TEST)
        if patches:
            g.use(self.patch)
            gpu.arrays(5,0,4,6)  # GL_TRIANGLE_STRIP
        else:
            g.use(self.program['storeFixed' if build else 'combinePose'])
            gpu.arrays(4,0,3,6)
        gpu.texture(8,0)
        gpu.texture(10,0)
        gpu.bind(FRAMEBUFFER,0)
        g._check('fixed mask pass' if build else 'pose union')
        if build:
            self.fixed = key
        else:
            gpu.commit(raster)

    def bits(self):
        out = np.empty(SHAPE,'u1')
        self.gpu.g.texture_read(self.tex,0,RED_INTEGER,UBYTE,out.nbytes,out.ctypes.data)
        self.gpu.g._check('read fixed mask')
        return out

    def resolve(self, draw):
        # Poison both channels independently of any previous resolve.
        self.clear(self.gpu.tex,0,RG,FLOAT,(C.c_float*2)(-1,-1))
        draw()
        out = np.empty((*SHAPE,2),'f2')
        self.gpu.g.texture_read(self.gpu.tex,0,RG,HALF,out.nbytes,out.ctypes.data)
        self.gpu.g._check('read coverage')
        require(out.min()>=0 and out.max()<=1, 'incomplete coverage')
        return out


def planes():
    # Six test layers with identical projection and distinct receiver
    # equations. Dyadic slopes keep sample-plane cutoffs exactly reproducible.
    face = np.eye(4,dtype='f4')[[3,0,1,2]]
    face[0,3],face[3,3] = 1,9
    slopes = np.array([(2,1),(-1,2),(16,-4),(-4,-16),(1,5),(-8,8)],'f4')/8192
    z0 = np.array([.25,.5,-.015625,1.125,.3125,.5],'f4')
    return SimpleNamespace(faces=np.tile(face,(6,1,1)),slopes=slopes,z0=z0)


def quad(left, right, depth):
    p = []
    for x,y in [(left,0),(right,0),(right,SIDE),(left,SIDE)]:
        d = 9/(1+8*depth(x-.5,y-.5))
        p.append(((2*x/SIDE-1)*d,(2*y/SIDE-1)*d,d))
    return np.array(p,'f4'), np.array([[0,1,2],[0,2,3]],'u4')


def join(a, b):
    return np.vstack((a[0],b[0])), np.vstack((a[1],b[1]+len(a[0])))


def poses(left, right):
    yield 'clear', None
    yield 'coincident', left
    yield 'opposite', right
    v, indices, _ = figure()
    x,y,z = v.astype(float).T
    for i,shift in enumerate(np.linspace(-.10,1.18,16)):
        # Swing the opaque figure through the cut. The lamp sees different
        # silhouettes and depths, including fingers smaller than one texel.
        a = i*np.pi/13
        points = np.column_stack((x*np.cos(a)-y*np.sin(a)+shift, z-.9,
                                  x*np.sin(a)+y*np.cos(a)+2.1))
        yield f'figure_{i}', (points.astype('f4'), indices)
    yield 'gone', None


def verify_bits(raster, light, mask):
    # Independent reference, one layer at a time. This also checks which
    # physical sample was assigned each bit before any union or filtering.
    x = np.arange(SIDE)[None,:,None]
    y = np.arange(SIDE)[:,None,None]
    wrong_centre = 0
    for i, (sx,sy) in enumerate(light.slopes):
        z = light.z0[i]+x*sx+y*sy
        d = raster.read(i)
        depth = z + raster.locations[:,0]*sx + raster.locations[:,1]*sy
        occluded = (depth>0)&(depth<=1)&(d>depth)
        exact = np.packbits(occluded,axis=2,bitorder='little')[...,0]
        require(np.array_equal(mask[i],exact), f'fixed bits differ on layer {i}')
        if i==0:
            wrong_centre = int(np.count_nonzero((d>z)!=occluded))
            require(wrong_centre>0, 'slope control did not distinguish sample positions')
    return wrong_centre


def compare(g, gpu, raster, light):
    cache = Cache(gpu)
    column = SIDE//2
    lo, hi = np.sort(raster.locations[:,0])[3:5]
    require(hi>lo, 'no vertical four-sample split on this driver')
    cut = column+.5+float(lo+hi)/2
    left = quad(0,cut,lambda x,y:.75)
    right = quad(cut,SIDE,lambda x,y:.75)
    # A biased-away receiver under the half-plane makes centre-only
    # comparisons fail even far away from any silhouette.
    background = quad(0,SIDE,lambda x,y:.25+x/4096+y/8192-1/65536)
    fixed = join(background,left)
    gpu.describe(raster,light,0)
    raster.draw(cg.upload(g,*fixed))
    cache.apply(raster,light,build=True)
    bits = cache.bits()
    wrong = verify_bits(raster,light,bits)
    require(all(int(v).bit_count()==4 for v in bits[0,:,column]), 'fixed half-coverage')
    baseline = None
    changes = []
    for pose,(name,dynamic) in enumerate(poses(left,right),1):
        gpu.describe(raster,light,pose)
        # Even the empty pose clears every layer of the same scratch depth.
        raster.draw(cg.upload(g,*dynamic) if dynamic else (0,0))
        if name in ('coincident','opposite'):
            samples = raster.read(0)[:,column,:] > .5
            expected = bits[0,:,column] ^ (255 if name=='opposite' else 0)
            require(np.array_equal(np.packbits(samples,axis=1,bitorder='little')[:,0],expected),
                    'unexpected dynamic half-coverage')
        actual = cache.resolve(lambda:cache.apply(raster,light))
        # Independent control only. Overwrite scratch with the union of
        # all triangles and invoke the existing multisample depth resolver.
        combined = join(fixed,dynamic) if dynamic else fixed
        raster.draw(cg.upload(g,*combined))
        oracle = cache.resolve(lambda:gpu.publish(raster))
        require(np.array_equal(actual.view('u2'),oracle.view('u2')), f'coverage mismatch for {name}')
        if baseline is None:
            baseline = actual
            valid = baseline[...,1]
            partial = int(np.count_nonzero((valid>0)&(valid<1)))
            require(partial and valid.min()==0 and valid.max()==1, 'no partial validity control')
        if name in ('coincident','opposite'):
            expected = .5 if name=='coincident' else 1.
            require((actual[0,:,column,0]==expected).all(), 'fraction combined before bit union')
        changes.append(int(np.count_nonzero(actual[...,0]!=baseline[...,0])))
    require(changes[:2]==[0,0] and changes[2]>0 and min(changes[3:-1])>0 and changes[-1]==0,
            f'pose shadow missing or stale, changed texels {changes}')
    require(np.array_equal(bits,cache.bits()), 'fixed sample bits changed')
    n = bits.size
    return dict(fixed_builds=1, current_updates=len(changes), figure_variations=len(changes)-4,
                oracle_rerasterizations=len(changes), checked_rg16f_texels=n*len(changes),
                mismatched_texels=0, fixed_sample_bits_checked=n*8,
                wrong_centre_comparisons_first_layer=wrong, partial_validity_texels=partial,
                half_coverage=dict(column=column,rows=SIDE,coincident=.5,opposite=1.),
                changed_texels=dict(initial=changes[0],coincident=changes[1],opposite=changes[2],
                                    figures=changes[3:-1],gone=changes[-1]),
                fixed_mask_sha256=sha(bits.tobytes()),
                texture_bytes=dict(fixed_r8ui=n, published_rg16f=4*n, persistent_total=5*n,
                                   shared_scratch_d32f_8x=32*n, alternative_fixed_d32f_8x=32*n))


def run():
    src = shaders()
    light = planes()
    with Renderer(SIDE,SIDE) as g:
        gpu = cg.Coverage(g,src)
        raster = Raster(g,src,light.faces,8)
        try:
            result = compare(g,gpu,raster,light)
            return dict(spdx='GPL-3.0-or-later', device=g.info['device'],gl=g.info['gl'],
                        glsl_sha256={k:sha(src[k].encode()) for k in
                                     ('cast','solid','fill','fillRects','storeFixed','combinePose','resolveEight')},
                        layers=6,side=SIDE,samples=8,offsets=raster.locations.tolist(),**result,
                        scope=['Synthetic opaque casters, six independent sloped receiver planes.',
                               'Exact RG16F equality before filtering, compared over all layers and guards.',
                               'Reuse requires unchanged allocation, fixed casters, projection, receiver plane, bias and ordered sample positions.',
                               'Texture payloads exclude metadata, driver overhead and diagnostic readbacks. No timing claims.'])
        finally:
            raster.close()


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    result = run()
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result)
