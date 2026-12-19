# SPDX-License-Identifier: GPL-3.0-or-later
"""M3 moving scene. Indexed CPU lists, real GL device, matched Firestorm point and cutout controls."""
import argparse
import csv
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zlib

import numpy as np

import deferred_test as dt
import shadow_mask_test
from vectors import check


W, H, S = 320, 192, 512
SOURCE = dt.SHADERS/'scene_replay.slang'
OUT = dt.HERE.parent/'evidence'/'scene-replay.json'
CHANNELS = ('base', 'surface', 'normal', 'pick', 'z', 'sun', 'referenceZ', 'local',
            'referenceLight', 'hdr', 'before', 'wet', 'after', 'tone', 'hud', 'screen', 'hit',
            'referencePick', 'referenceDepth', 'referenceHud')
SLOTS = {'eyeVertex':[7], 'sunVertex':[7], 'shadow':[0,7], 'geometry':[0,7], 'glass':[0,7],
         'illumination':[0,1,2,3,4,7], 'waterPass':[0,1,2,7], 'exposed':[0,1,7],
         'label':[0,7], 'present':[0,1,2,7], 'inspectFaces':[0,1,2,7]}
PANES = [(0.23, -2.05, 4.65, 1.86, -6.13, (.12,.85,1.08,.24)),
         (0.65, -1.32, 2.12, 1.47, -3.88, (1.20,.43,.09,.19))]
PIVOT = np.array([.38,.29,0])
ATTACHMENT = np.array([1.54,.29,.12])
WHITE = (.001,.001)


def reference_passes(work, reference, masked):
    """Keep the original arithmetic. Adapt input slots and add a diagnostic pick output."""
    header = '#version 460 core\n'
    def original(stem):
        path = 'indra/newview/app_settings/shaders/class1/'+stem+'.glsl'
        raw = subprocess.check_output(['git','show',reference['oracle']+':'+path],cwd=dt.REPO)
        reference['source_sha256'][path] = dt.digest(raw)
        return raw.decode()

    ui = original('interface/uiV')
    for slot,decl in [(0,'in vec3 position;'),(2,'in vec2 texcoord0;'),(3,'in vec4 diffuse_color;')]:
        check(ui.count(decl)==1,'UI vertex inputs')
        ui = ui.replace(decl,f'layout(location={slot}) '+decl)
    skin = original('avatar/objectSkinV')
    highlight = original('interface/highlightV').replace(
        'in vec3 position;','layout(location=0) in vec3 position;').replace(
        'in vec2 texcoord0;','layout(location=2) in vec4 surface;\n#define texcoord0 surface.xy')
    # Use identity texture/modelview and one extra joint for static geometry.
    vert = header+'#define MAX_JOINTS_PER_MESH_OBJECT 3\nlayout(location=1) '+skin+"""
#define HAS_SKIN 1
#define main referenceHighlight
""" + highlight + """
#undef main
layout(location=3) in vec4 diffuse_color;
out vec4 vertex_color;
flat out float part;
void main() {
    referenceHighlight();
    vertex_color = diffuse_color;
    part = surface.z;
}
"""
    frag = masked.replace(header,header+'#define main referenceCutout\n')+"""
#undef main
flat in float part;
void main() {
    referenceCutout();
    frag_color = vec4(part,vary_texcoord0,gl_FragCoord.z);
}
"""
    for name,v,f in [('ui',header+ui,header+original('interface/uiF')),('pick',vert,frag)]:
        vs, fs = f'oracle-{name}.vert', f'oracle-{name}.frag'
        (work/vs).write_bytes(v.encode())
        (work/fs).write_bytes(f.encode())
        subprocess.run(['glslangValidator','-l',vs,fs],check=True,cwd=work)
        reference['subjects'][name] = dict(vertex=dt.digest(v.encode()),fragment=dt.digest(f.encode()))


def shaders(work):
    reference = dt.prepare(work)
    _, path, digest, body = next(sub for sub in shadow_mask_test.subjects() if sub[0]=='pbr')
    (work/'oracle-shadow.frag').write_bytes(body.encode())
    reference['source_sha256'][path] = digest
    reference['subjects'] = {'point':reference['subjects']['point'], 'shadow':dict(path=path)}
    reference_passes(work,reference,body)
    result = dict(oracle=reference, point=dt.compile_pass(work), scene={})
    for name, slots in SLOTS.items():
        stage = 'vert' if name.endswith('Vertex') else 'frag'
        text = dt.build(work,SOURCE,name,slots,stage)
        (work/(name+'.'+stage)).write_bytes(text.encode())
        result['scene'][name] = dict(slots=slots, glsl=dt.digest(text.encode()),
                                     spirv=dt.digest((work/'test.spv').read_bytes()))
    # Match the original cutout fragment's implicit varying names. Keep
    # every operation and both fragment subjects intact.
    vertex = (work/'sunVertex.vert').read_text()
    vertex, n = re.subn(r'layout\(location = [01]\)\n(?=out )','',vertex)
    check(n==2,'shadow output layout')
    for src, dst in [('colour','vertex_color'),('uv','vary_texcoord0')]:
        key = 'entryPointParam_sunVertex_'+src+'_0'
        check(vertex.count(key)==2, 'missing shadow varying')
        vertex = vertex.replace(key,dst)
    (work/'adapter.vert').write_bytes(vertex.encode())
    subprocess.run(['glslangValidator','-l','adapter.vert','oracle-shadow.frag'],
                   check=True,cwd=work,stdout=subprocess.DEVNULL)
    result['scene']['adapter'] = dt.digest(vertex.encode())
    return result


def unit(v):
    return v/np.linalg.norm(v)


def textures():
    """Nearest texels. Reserve the lower-left patch as opaque white."""
    y,x = np.mgrid[:128,:256]
    atlas = np.ones((256,256,4),np.float32)
    u = x+16*(y//16%2)
    variation = .85+.14*np.cos(2.4*(u//32) + 1.3*(y//16)) + .065*np.sin(u**2+y**2)
    variation[(u%32==0)|(y%16==0)] = .35
    variation[(u%32==1)|(y%16==1)] = 1.25
    atlas[128:,:,:3] = variation[:,:,None]*[.18,.37,.45]
    atlas[:128,128:,3] = ((x[:,:128]%32-16)**2+(y[:,:128]%32-16)**2 > 137)
    # Original 3x5 bitmap, premultiplied in display space. A visible
    # border outside the scissor catches both missing clips and Y flips.
    glyphs = np.tile(np.array([.022,.088,.135,.91],np.float32),(30,128,1))
    glyphs[[1,28],:] = glyphs[:,[2,125]] = (.91,.16,.03,1)
    glyphs[6:24,10:14] = (1,.71,.12,1)
    for k,bits in enumerate(('65756','72227','55552','74647','00000','75557','71617')):
        for j,row in enumerate(reversed(bits)):
            for i in range(3):
                if int(row) & (4>>i):
                    x0,y0 = 22+k*13+i*3,8+j*3
                    glyphs[y0:y0+3,x0:x0+3] = (.94,.98,1,1)
    return atlas, glyphs


class Lists:
    """Immutable bind geometry. The diver, plates and tool share one pose."""
    def __init__(self):
        self.vertices, self.indices, self.draws = [], [], []

    def vertex(self, p, normal, part, colour, weight, kind, uv=WHITE):
        self.vertices.append([*p,weight or 0,*normal,int(weight is not None),*uv,part,kind,*colour])

    def end(self):
        first = sum(n for _,n in self.draws)
        self.draws.append((first,len(self.indices)-first))

    def quad(self, p, dx, dy, part, colour, weight=None, tex=(*WHITE,*WHITE)):
        q = len(self.vertices)
        n = unit(np.cross(dx,dy))
        for i,j in [(0,0),(1,0),(1,1),(0,1)]:
            self.vertex(np.array(p)+np.array(dx)*i+np.array(dy)*j,n,part,colour,weight,0,
                        (tex[2*i],tex[2*j+1]))
        self.indices.extend(q+i for i in [0,1,2,0,2,3])

    def ellipsoid(self, centre, radius, colour, part=10, kind=0, weight=0.):
        rows,cols = 12,20
        start = len(self.vertices)
        for k,phi in enumerate(np.linspace(-np.pi/2,np.pi/2,rows+1)):
            for j in range(cols):
                theta = 2*np.pi*j/cols
                n = np.array([np.cos(phi)*np.cos(theta),np.sin(phi),np.cos(phi)*np.sin(theta)])
                pos = centre+n*radius
                blend = float(np.clip((pos[0]-.27)/.27,0,1)) if weight=='joint' else weight
                self.vertex(pos,unit(n/radius),part,(*colour,1),blend,kind)
                a = start+k*cols+j
                b = start+k*cols+(j+1)%cols
                if k>0:
                    if k>1: self.indices.extend((a-cols,a,b-cols))
                    if k<rows: self.indices.extend((a,b,b-cols))


def geometry():
    g = Lists()
    white = (1,1,1,1)
    g.quad((-9,-5.5,-9.6),(18,0,0),(0,11,0),1,white,tex=(.001,.501,.999,.999))
    g.quad((-9,-1.55,-1.6),(18,0,0),(0,0,-8),2,(.2,.31,.32,1))
    for i in range(-2,3):
        g.quad((i*3.4-.057,-1.55,-9.47),(.114,0,0),(0,7,0),3,(.067,.133,.16,1))
    g.quad((-9,2.1,-9.44),(18,0,0),(0,.09,0),3,(.91,.54,.11,1))
    g.end()
    orange = (.95,.23,.043)
    bronze = (.76,.43,.14)
    dark = (.032,.068,.086)
    steel = (.24,.37,.4)
    ivory = (.94,.87,.61)
    glow = (.12,.89,1.)
    ball = g.ellipsoid
    g.quad((-1.37,-.93,-.25),(1.2,0,0),(0,1.53,0),11,(.06,.68,.67,.85),0,(.501,.001,.999,.499))
    ball((0,-.05,0),(.46,.61,.32),orange)
    ball((0,.63,0),(.55,.5,.5),bronze,kind=2)
    ball((0,.64,.18),(.5,.46,.39),ivory)
    ball((0,.65,.38),(.455,.34,.27),dark,kind=2)
    ball((0,.06,.265),(.21,.17,.08),dark)
    ball((0,.06,.329),(.133,.11,.041),glow,kind=3)
    for i in (-1,1):
        ball((.17*i,.66,.635),(.043,.081,.024),glow,kind=3)
        ball((.52*i,.61,.02),(.087,.174,.132),steel,kind=2)
        ball((.215*i,-.78,0),(.178,.46,.19),orange)
        ball((.215*i,-1.12,.046),(.19,.235,.25),dark)
        ball((.215*i,-1.31,.1),(.215,.12,.311),steel,kind=2)
    ball((-.51,-.015,0),(.15,.43,.2),orange)
    ball((-.52,-.395,.05),(.166,.186,.159),dark)
    ball((.52,.29,0),(.41,.164,.179),orange,12,0,'joint')
    ball((.93,.29,0),(.347,.14,.15),steel,12,2,1.)
    ball((1.22,.29,.06),(.17,.18,.19),dark,12,0,1.)
    g.end()
    ball(ATTACHMENT,(.235,.243,.212),bronze,13,2,1.)
    ball(ATTACHMENT+[0,0,.131],(.174,.187,.119),(1,.49,.063),13,3,1.)
    g.end()
    g.quad((-3.05,2.54,-2.9),(1.08,0,0),(0,1.38,0),14,white)
    g.end()
    for i,(l,b,r,t,z,c) in enumerate(PANES):
        g.quad((l,b,z),(r-l,0,0),(0,t-b,0),20+i,c)
        g.end()
    return g


def pose(t, mode=0, cutoff=.5, water=-.52, shadow=True, wet=True, lamp=True, select=True):
    frame = np.zeros((18,4),np.float32)
    near,far,f = .3,32.,1.95
    frame[:4] = [[f*H/W,0,0,0],[0,f,0,0],[0,0,-(far+near)/(far-near),-2*far*near/(far-near)],
                 [0,0,-1,0]]
    forward = unit(np.array([.67,-.42,-1]))
    right = unit(np.cross(forward,[0,1,0]))
    sun = np.array([right/11,np.cross(right,forward)/7,forward/12])
    frame[4:7,:3] = sun
    frame[4:7,3] = -sun@[0,0,-6]
    frame[7,3] = 1
    angle = .62-2.03*t
    c,s = np.cos(angle),np.sin(angle)
    rot = np.array([[c,-s,0],[s,c,0],[0,0,1]])
    translation = np.array([-.65+.84*t,.025*np.sin(2*np.pi*t),-5])
    frame[8:11,:3] = np.eye(3)
    frame[8:11,3] = translation
    frame[11:14,:3] = rot
    frame[11:14,3] = translation+PIVOT-rot@PIVOT
    inv = np.linalg.inv(frame[:4])
    frame[14] = (W,H,W/H/f,1/f)
    frame[15] = (*inv[3,2:4],1,13)
    frame[16] = (water,cutoff,water>0,t)
    frame[17] = (shadow,wet,0,select)
    light = np.zeros((46,4),np.float32)
    light[:4] = inv
    light[8] = (1.2,.65,-2.6,7.6)
    light[24] = (4*lamp,2.1*lamp,.8*lamp,.08)
    light[43] = (-1,0,8,0)
    light[44] = (0,W,H,-32)
    light[45] = (0,1,0,0)
    return mode,frame,light


def fixture(work):
    rows = {f'step{i}':pose(t) for i,t in enumerate(np.linspace(0,1,9))}
    rows.update(detach=pose(0,1), noBlocker=pose(0,2), reverse=pose(0,4),
                noGlass=pose(0,8), unclip=pose(0,16), noMask=pose(0,cutoff=0),
                noSun=pose(0,shadow=False), noWater=pose(0,wet=False), submerged=pose(0,water=.52),
                noLamp=pose(0,lamp=False), noSelect=pose(0,select=False), repeat=pose(0))
    g = geometry()
    atlas, glyphs = textures()
    with (work/'scene.bin').open('wb') as out:
        out.write(struct.pack('<8I',0x4d335331,W,H,S,len(g.vertices),len(g.indices),len(rows),6))
        for data,dtype in [(g.draws,'<u4'),(g.vertices,'<f4'),(g.indices,'<u4')]:
            out.write(np.asarray(data,dtype).tobytes())
        out.write(atlas.tobytes())
        out.write(glyphs.tobytes())
        for mode,frame,light in rows.values():
            out.write(struct.pack('<I',mode))
            out.write(frame.tobytes())
            out.write(light.tobytes())
    return rows,dict(extent=[W,H],shadow=S,vertices=len(g.vertices),
                     triangles_per_list=[n//3 for _,n in g.draws],
                     sha256=dt.digest((work/'scene.bin').read_bytes()))


def read_one(fd):
    frame = {}
    for key in CHANNELS:
        shape = (H,W) if key in ('z','referenceDepth') else (S,S) if key in ('sun','referenceZ') else (H,W,4)
        data = np.fromfile(fd,dtype='<f4',count=np.prod(shape)).reshape(shape)
        check(np.isfinite(data).all(), 'non-finite output',key)
        frame[key] = data
    return frame


Y,X = np.mgrid[:H,:W]+.5


def compare(p):
    """For equal inputs qualify exact decisions separately from floating point drift."""
    cov, delta, bad = dt.differences(p['referenceLight'],p['local'])
    check(not cov.any() and not bad.any(), 'point response',cov.sum(),bad.sum(),delta.max())
    check(np.array_equal(p['referenceZ'],p['sun']), 'sun D32F')
    check(np.array_equal(p['referenceHud'],p['hud']), 'label')
    check(np.array_equal(p['referencePick'][...,0],p['pick'][...,0]), 'part coverage')
    uv = np.max(np.abs(p['referencePick'][...,1:3]-p['pick'][...,1:3]))
    depth = np.max(np.abs(p['referenceDepth']-p['z']))
    check(uv<2**-16 and depth<=2**-21, 'skin coverage depth or UV',uv,depth)
    return dict(max_point=float(delta.max()),max_uv=float(uv),max_depth=float(depth))


def over(fg,bg):
    return fg[...,:3]+bg*(1-fg[...,3:])


def validate(name,row,p,atlas,glyphs):
    mode,scene,_ = row
    flags = scene[17]
    water,cutoff,below,phase = scene[16]
    pick = p['pick']
    ids = pick[...,0]
    z = p['z'].astype(float)
    expected = [1,2,3,10,11,12]+([] if mode&1 else [13])
    check(np.array_equal(np.unique(ids),expected), 'scene coverage',name)
    check(np.all((z>0)&(z<1)) and (p['sun']==1).any() and p['sun'].min()>0, 'depth convention')
    # Unproject independently in double precision, without using the
    # candidate's inverse-depth constants. This also supplies fragment rays.
    rays = np.stack([(2*X/W-1)/scene[0,0],(2*Y/H-1)/scene[1,1],-np.ones_like(X)],axis=-1)
    depth = scene[2,3]/(2*z-1+scene[2,2])
    end = rays*depth[...,None]
    check(np.max(np.abs(end[...,1]-pick[...,3]))<1e-4, 'eye-space position')  # 0.1 mm
    tex = atlas[(pick[...,2]*256).astype(int),(pick[...,1]*256).astype(int)]
    mask = ids==11
    wall = ids==1
    check(mask.sum()>500 and wall.sum()>10000 and np.all(tex[mask,3]*.85>=cutoff), 'texture coverage')
    check(np.max(np.abs(tex[wall,:3]-p['base'][wall,:3]))<1e-6,'opaque texture')
    # Map the actual opaque surfaces back into the shadow map. Exclude
    # boundary-ambiguous candidates only from this double precision check,
    # never from the full-depth oracle above.
    light = (end@scene[4:7,:3].T+scene[4:7,3]+1)*.5
    uv = light[...,:2]*S
    at = np.clip(np.floor(uv),0,S-1).astype(int)
    blocker = p['sun'][at[...,1],at[...,0]]
    stable = np.min(np.abs(uv-uv.round()),axis=-1)>.001
    margin = light[...,2]-blocker-.0025
    stable &= np.abs(margin)>1.e-5
    dark = ((light>=0)&(light<=1)).all(axis=-1)&(margin>0)&bool(flags[0])
    check(stable.mean()>.98 and np.array_equal(dark[stable],p['hdr'][stable,3]==0),
          'sun lookup',name,int(np.sum(stable&(dark!=(p['hdr'][...,3]==0)))))
    q = p['normal'][...,:2].astype(float)*4-2
    qlen = np.sum(q*q,axis=-1,keepdims=True)
    normal = np.concatenate((q*np.sqrt(np.maximum(0,1-qlen/4)),1-qlen/2),axis=-1)
    sky = [.22,.31,.40]*(.87+.25*normal[...,1:2])
    direct = [1.25,1.08,.82]*np.clip(normal@unit(-scene[6,:3]),0,1)[...,None]*p['hdr'][...,3:]
    hdr = p['base'][...,:3]*(sky+direct+2.7*p['base'][...,3:])+p['referenceLight'][...,:3]
    check(np.allclose(hdr,p['hdr'][...,:3],rtol=dt.REL,atol=dt.ABS),'HDR reference')
    pre,post = (np.zeros((H,W,4)) for _ in range(2))
    occluded = 0
    for l,b,r,t,z,c in ([] if mode&8 else PANES[::-1] if mode&4 else PANES):
        x,y = -z*rays[...,0],-z*rays[...,1]
        on = (x>l)&(x<r)&(y>b)&(y<t)
        occluded += int(np.sum(on&(depth<=-z)))
        opposite = (y<water)!=bool(below)
        for layer,side in [(pre,opposite),(post,~opposite)]:
            use = on&(depth>-z)&side
            layer[use] = np.array([*c[:3],1])*c[3]+layer[use]*(1-c[3])
    for key,layer in [('before',pre),('after',post)]:
        check(np.max(np.abs(p[key]-layer))<1e-6, 'glass coverage or order',name,key,
              np.sum(np.any(np.abs(p[key]-layer)>1e-6,axis=-1)))
    bg = over(pre,hdr)
    across = (end[...,1]<water)!=bool(below)
    active = (across|bool(below))&bool(flags[1])
    check(np.array_equal(p['wet'][...,3],across&active),'water region')
    t = np.ones_like(X)
    t[across] = water/end[...,1][across]
    v = end*t[...,None]
    length = np.linalg.norm(v if below else end-v,axis=-1)
    transmission = np.exp(-length[...,None]*[.88,.32,.19])
    wet = bg*transmission+[.025,.20,.27]*(1-transmission)
    x,z = v[...,0],v[...,2]
    glint = .5+.5*np.sin(z*18+np.sin(x*6+phase)+.4*np.sin(x*12-z*4)+phase)
    mix = ((.15+.09*glint)*across)[...,None]
    wet = wet*(1-mix)+[.21,.56,.67]*mix
    wet[~active] = bg[~active]
    check(np.allclose(wet,p['wet'][...,:3],rtol=dt.REL,atol=4e-5),'water colour',
          name,np.max(np.abs(wet-p['wet'][...,:3])))
    value = over(post,wet)*scene[15,2]
    value = value/(1+value)
    rgb = np.where(value<.0031308,12.92*value,1.055*value**(1/2.4)-.055)
    check(np.allclose(rgb,p['tone'][...,:3],rtol=dt.REL,atol=5e-5),'exposure')
    # The control uses the pinned highlight vertex and actual texture
    # coverage. Verify selection and UI priority across the entire frame.
    part = p['referencePick'][...,0]==scene[15,3]
    edge = part&np.logical_or.reduce([part!=np.roll(part,k,axis)
                                     for k in (-1,1) for axis in (0,1)])
    if flags[3]:
        rgb[edge] = (1,.86,.27)
    hud = np.zeros_like(p['hud'])
    if mode&16:
        hud[H-37:H-7,9:137] = glyphs
    else:
        hud[H-34:H-10,14:123] = glyphs[3:27,5:114]
    check(np.array_equal(hud,p['hud']),'HUD clip')
    hit = pick.copy()
    covered = hud[...,3]>0
    hit[covered] = np.stack([np.full_like(X,900),X,Y,np.ones_like(X)],axis=-1)[covered]
    check(np.array_equal(hit,p['hit']),'HUD and world picking')
    diff = np.abs(over(hud,rgb)-p['screen'][...,:3])
    check(diff.max()<1.e-4 and (p['screen'][...,3]==1).all(), 'composed colour',name,diff.max())
    return dict(screen_error=float(diff.max()),stable_sun=int(stable.sum()),glass_hidden=occluded,
                attachment=int(part.sum()),submerged=int((part&across).sum()),edge=int(edge.sum()),
                mask=int(mask.sum()),point_covered=int(np.sum(p['local'][...,3]==0)),
                shaded=int(np.sum(p['hdr'][...,3]==0)))


def check_change(name,base,p):
    def changed(k):
        a,b = base[k],p[k]
        return int(np.sum(np.any(a!=b,axis=-1) if a.ndim==3 else a!=b))
    def same(*keys):
        for k in keys:
            check(not changed(k),name,'unexpected change in',k)

    ids = p['pick'][...,0]
    changes = {key:changed(key) for key in ('pick','sun','before','after','screen','hit')}
    changes['shadow_receivers'] = int(np.sum(base['hdr'][...,3]!=p['hdr'][...,3]))
    if name=='repeat':
        same(*CHANNELS)
        return changes
    check(changes['screen']>0,name,'inactive control')
    if name in ('detach','noMask'):
        delta = ids!=base['pick'][...,0]
        check(changes['pick']>100 and changes['sun']>50 and changes['shadow_receivers']>0,name)
        if name=='detach':
            check(np.array_equal(delta,base['pick'][...,0]==13),'stale attachment')
        else:
            check(np.all(ids[delta]==11),'mask affected other geometry')
        return changes
    same('z','normal','base','surface','pick')
    if name!='noLamp':
        same('local')
    if name=='noBlocker':
        check(changes['sun']>100 and changes['shadow_receivers']>100 and
              np.all(p['hdr'][...,3]>=base['hdr'][...,3]), 'offscreen occluder')
    else:
        same('sun')
    if name=='noLamp':
        check(np.max(np.abs(p['local'][...,:3]))==0 and changes['screen']>10000 and
              not changes['shadow_receivers'],'point isolation')
    elif name=='noSun':
        check(np.all(p['hdr'][...,3]==1) and changes['shadow_receivers']>1000,'sun isolation')
    elif name!='noBlocker':
        same('hdr')
    if name=='reverse':
        check(min(changes['before'],changes['after'])>100, 'transparent order')
    if name=='noGlass':
        check(not np.any(p['before']) and not np.any(p['after']), 'glass list clear')
    if name=='noWater':
        same('before','after')
        check(not np.any(p['wet'][...,3]),'water toggle')
    if name=='noSelect':
        same('hit','hud','tone')
        check(changes['screen']>20 and np.all(ids[np.any(base['screen']!=p['screen'],axis=-1)]==13),
              'outline outside selected part')
    if name=='unclip':
        same('tone')
        check(changes['hit']==128*30-109*24==changes['screen'],'scissor')
    return changes


def analyse(work,rows):
    atlas,glyphs = textures()
    comparisons,animation,controls,values = [],[],{},[]
    hashes = {}
    with (work/'scene.raw').open('rb') as fd:
        for name,row in rows.items():
            p = read_one(fd)
            if name=='step0':
                base = p
            hashes[name] = dt.digest(b''.join(a.tobytes() for a in p.values()))
            comparisons.append(compare(p))
            r = validate(name,row,p,atlas,glyphs)
            values.append(r)
            if not name.startswith('step'):
                controls[name] = check_change(name,base,p)
                continue
            # The lens is offset from the geometric centre of the housing.
            # Its silhouette centroid must track the projected joint to a pixel.
            scene = row[1]
            centre = scene[11:14]@np.r_[ATTACHMENT,1]
            q = scene[:4]@np.r_[centre,1]
            y,x = np.where(p['pick'][...,0]==13)
            error = np.linalg.norm([(x+.5).mean()-(q[0]/q[3]+1)*W/2,
                                    (y+.5).mean()-(q[1]/q[3]+1)*H/2])
            check(error<1 and r['attachment']>200 and r['glass_hidden']>1000,
                  name,'attachment or glass')
            r['tool_centroid_error_px'] = float(error)
            r['shadow_sha256'] = dt.digest(p['sun'].tobytes())
            r['display_sha256'] = dt.digest(p['screen'].tobytes())
            animation.append(r)
        check(fd.read()==b'', 'unexpected output')
    for key in ('shadow_sha256','display_sha256'):
        check(len({r[key] for r in animation})==len(animation),key,'stale pose')
    check(not animation[0]['submerged'] and
          any(0<r['submerged']<r['attachment'] for r in animation) and
          animation[-1]['attachment']==animation[-1]['submerged'],'tool did not cross water')
    check(hashes['step0']==hashes['repeat'],'non-repeatable render')
    return dict(frames=len(rows),hashes=hashes,animation=animation,control_pixel_changes=controls,
                oracle=dict(**{key:max(d[key] for d in comparisons) for key in comparisons[0]},
                            point_coverage_changes=0,point_outside_budget=0,part_id_changes=0,
                            hud_changes=0,shadow_depth_changes=0,
                            display_samples=W*H*len(rows),shadow_samples=S*S*len(rows)),
                analytic=dict(stable_sun_samples=sum(d['stable_sun'] for d in values),
                              max_screen_error=max(d['screen_error'] for d in values)))


def execute(work,rows,mapping,*,route='direct'):
    command = [work/'scene_replay.exe',mapping]+([] if route=='direct' else [route])
    lines = subprocess.check_output(command,cwd=work,text=True,
                                    timeout=120).splitlines()
    renderer,version,pages,counts = lines
    changed = int(pages)
    check(0<changed<S*S,'dirty face must have a visible change')
    stats = dict(zip(dt.COUNTERS,map(int,counts.split()),strict=True))
    check(stats['uploads']==6 and stats['war']==stats['waw']==(len(rows)-1)*len(CHANNELS)
          and stats['cross_submission']>=2*stats['war'],'resource history',stats)
    times = {i:{} for i in range(len(rows))}
    with (work/'draws.csv').open() as f:
        for sample in csv.DictReader(f):
            t = times[int(sample['frame'])]
            key = sample['pass']
            check(key not in t and int(sample['gpu_ns'])>=0,'timestamp')
            t[key] = int(sample['gpu_ns'])
    check(len(times[0])==14 and all(t.keys()==times[0].keys() for t in times.values()),'timed passes')
    # Exclude first-use compilation, negative controls and all oracle draws.
    samples = [times[i] for i,name in enumerate(rows) if name.startswith('step') and i]
    keys = [k for k in times[0] if not k.startswith('ref')]
    def dist(values):
        return dict(zip(('median','p95','max'),np.percentile(values,[50,95,100]).tolist()))
    timing = dict(samples=len(samples),passes={k:dist([t[k] for t in samples]) for k in keys},
                  sum_draws=dist([sum(t[k] for k in keys) for t in samples]))
    return dict(device=renderer,gl=version,**stats,gpu_draw_ns=timing,
                retained=dict(edited_texels=changed,neighbor_changes=0,
                              published=[True,True,False,True],face_writes=[3,1,1,3]))


def preview(work,rows):
    """Encode three untouched RGB display taps in a horizontal PNG strip."""
    images = []
    with (work/'scene.raw').open('rb') as fd:
        for name in rows:
            p = read_one(fd)
            if name in ('step0','step6','step8'):
                images.append(p['screen'][::-1,:,:3])
    rgb = np.rint(np.clip(np.concatenate(images,axis=1),0,1)*255).astype('uint8')
    raw = b''.join(b'\0'+row.tobytes() for row in rgb)
    def chunk(tag,data):
        return struct.pack('>I',len(data))+tag+data+struct.pack('>I',zlib.crc32(tag+data))
    header = struct.pack('>IIBBBBB',W*len(images),H,8,2,0,0,0)
    output = dt.SCRATCH/'scene-replay.png'
    output.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',header)+chunk(b'IDAT',zlib.compress(raw))+
                       chunk(b'IEND',b''))
    print(output)


def qualify(work,write_preview):
    rows,desc = fixture(work)
    code = shaders(work)
    dt.toolchain()
    subprocess.run([dt.HERE/'scene_replay.cmd'],cwd=work,check=True)
    stats = {}
    for mode in ('coherent','flush'):
        stats[mode] = execute(work,rows,mode)
        result = analyse(work,rows)
        if mode=='coherent':
            first = result
        else:
            check(result==first,'mapping or poisoned state changed a diagnostic tap')
    if write_preview:
        preview(work,rows)
    project = dt.HERE.parent
    files = ('proof/scene_replay.py','proof/scene_replay.cpp','proof/scene_replay.cmd',
             'shaders/scene_replay.slang','core/frame_plan.h','core/presentation.h',
             'core/lamp_plan.h','core/view_family.h','core/resources.h','core/resource_plan.h',
             'proof/view_family_test.cpp','proof/scene_lists_test.cpp','adapters/scene_extract.h','core/scene_lists.h',
             'gl46/api.h','gl46/device.h','gl46/raster.h')
    return dict(scene=desc,code=code,sources={f:dt.digest((project/f).read_bytes()) for f in files},
                depth='Conventional GL NDC [-1,1], lower left, D32F less and clear 1. No point shadow.',
                scope=[
                    'Synthetic camera-relative scene with immutable indexed CPU draw lists.',
                    'Firestorm 7.2.5 point fragment uses the same scene G-buffer. PBR cutout uses the same sun vertices.',
                    'Firestorm object skin and highlight with PBR cutout supply independent IDs, UV and eye depth. '
                    'An indexed Firestorm uiV/uiF quad supplies the clipped label.',
                    'Shadow lookup, blended glass, water, exposure, highlight border, hit priority and final colour '
                    'use analytic checks. Full Firestorm frame and in-world testing are outside this fixture.',
                    'Separate retention control uses three D32F images and the same directional caster list. '
                    'One edited face, an injected publication failure and full repair. Excluded from scene counters.',
                    'GPU timestamps bracket individual draws only on animation steps 1-8. Each diagnostic '
                    'frame waits on readback. The sums exclude setup, clears, transfers and reference draws.'],
                budgets=dict(point_abs=dt.ABS,point_relative=dt.REL,uv=2**-16,depth=2**-21,
                             screen=1.e-4,sun_lookup_edge_exclusion_texels=.001,
                             sun_lookup_depth_exclusion=1.e-5),
                runs=stats,mapping_match=True,taps=list(CHANNELS),per_mapping=first)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true',help='write anonymous evidence after successful checks')
    parser.add_argument('--preview',action='store_true',help='write three display taps to scratch/scene-replay.png')
    args = parser.parse_args()
    dt.SCRATCH.mkdir(parents=True,exist_ok=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(dt.SCRATCH)
    with tempfile.TemporaryDirectory(dir=dt.SCRATCH,prefix='m3-') as name:
        result = qualify(Path(name),args.preview)
    if args.record:
        OUT.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8')
    data = result['per_mapping']
    print('PASS M3',data['frames'],'frames x 2 mappings x',len(CHANNELS),'taps')
    print(data['oracle'],data['analytic'])


if __name__=='__main__':
    main()
