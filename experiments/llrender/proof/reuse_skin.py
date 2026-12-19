# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the actual opaque rigged vertex function bodies on the range replay."""
import _ctypes
import argparse
from collections import Counter, defaultdict
import ctypes as C
import json
import os
from pathlib import Path
import tempfile

import reuse_replay as rr
import numpy as np
from replay import require, sha
from room_gpu import Renderer, VERTICES, FRAME, PALETTE, INDICES, COMMANDS, U, I, S, B, FLOAT

tr, rpt = rr.tr, rr.rpt
TARGET = rr.TARGET.with_name('reuse-skin.json')
SOURCE = tr.REPO/'indra/newview/app_settings/shaders/class1'


def programs():
    # Keep both complete function bodies. Only replace their input declarations
    # to batch the palette bases and light matrices across all parts and faces.
    skin = (SOURCE/'avatar/objectSkinV.glsl').read_text(encoding='utf-8')
    shadow = (SOURCE/'deferred/shadowSkinnedV.glsl').read_text(encoding='utf-8')
    pins = dict(object_skin=sha(skin.encode()),shadow=sha(shadow.encode()))
    header = """#version 460 core
#extension GL_ARB_shader_viewport_layer_array : require
#define MAX_JOINTS_PER_MESH_OBJECT 110
struct Light { mat4 view; mat4 projection; };
layout(std430,binding=1) readonly buffer Views { Light lamps[]; };
"""
    replacements = [('in vec4 weight4;', 'layout(location=2) in vec4 weight4;'),
                    ('uniform int skin_palette_offset = -1;', 'layout(location=3) in int skin_palette_offset;'),
                    ('uniform mat4 modelview_matrix;', '#define modelview_matrix lamps[gl_BaseInstance].view'),
                    ('uniform mat4 projection_matrix;', '#define projection_matrix lamps[gl_BaseInstance].projection'),
                    ('in vec3 position;', 'layout(location=0) in vec3 position;')]
    src = header+skin+'\n#define main castShadow\n'+shadow
    for old,new in replacements:
        require(src.count(old)==1,'unexpected shader input '+old)
        src = src.replace(old,new)
    src += '\n#undef main\nvoid main() { castShadow(); gl_Layer = gl_BaseInstance; }\n'
    require(skin[skin.index('mat4 getObjectSkinnedTransform()'):] in src and
            shadow[shadow.index('void main()'):] in src,'shader arithmetic changed')
    shaders = tr.shaders()
    shaders['cast'] = src
    return shaders,pins


def upload(g,parts,xyz,views):
    # The static and classic body control uses one identity influence on
    # already posed positions. All rigged vertices go through packed skinning.
    vertices = np.zeros((len(xyz),9),'f4')
    vertices[:,:3] = xyz
    vertices[:,4] = .5
    palette = [np.eye(4,dtype='f4')[:3]]
    base = 3
    for part,first,kind in parts:
        if kind!='rigged':
            continue
        r = slice(first,first+len(part.vertices))
        (bind,weights,_,mat),_ = rr.pack(part,xyz[r])
        require(len(mat)<=110 and np.max(np.floor(weights))<len(mat),'joint overflow')
        vertices[r,:4],vertices[r,4:8] = bind,weights
        vertices.view('i4')[r,8] = base
        palette.append(mat.reshape(-1,4))
        base += 3*len(mat)
    g._put(VERTICES,vertices)
    g._put(FRAME,np.concatenate(palette))
    g._put(PALETTE,views)
    fn = g.ctx['fn']
    # Preserve the viewer projection. Reverse only the depth range to use
    # the fixture's GREATER test and zero depth clear.
    fn('glClipControl',None,U,U)(0x8CA1,0x935E)
    fn('glDepthRange',None,C.c_double,C.c_double)(1.,0.)
    fn('glVertexArrayVertexBuffer',None,U,U,U,S,I)(g.vao,0,g.buffers[VERTICES],0,36)
    g.disable_attribute(g.vao,1)
    for loc in (2,3):
        g.enable_attribute(g.vao,loc)
        fn('glVertexArrayAttribBinding',None,U,U,U)(g.vao,loc,0)
    fn('glVertexArrayAttribFormat',None,U,U,I,U,B,U)(g.vao,2,4,FLOAT,0,16)
    fn('glVertexArrayAttribIFormat',None,U,U,I,U,U)(g.vao,3,1,0x1404,32)
    g._check('packed skinning inputs')


def run(folder,lib):
    shaders,pins = programs()
    reference = json.loads(rr.TARGET.read_bytes())
    require(reference['header_sha256']==rr.sources()['header_sha256'],'replay header changed')
    rows,totals,gpu = [],Counter(),defaultdict(list)
    with Renderer(rpt.SIDE,rpt.SIDE) as g:
        for tick,key,bounds,_ in tr.st.assignments(folder):
            expected = next(p for p in reference['poses'] if p['tick']==tick)
            sample = rpt.vr.sample(folder/'packets'/f'{tick}.m1')
            centre,faces,lamps = rpt.point_faces(sample,bounds)
            parts = []
            def visit(part,offset,kind):
                if part.material.base[3]!=0:
                    parts.append((part,offset,kind))
            xyz,indices,nz,coverage,digest = tr.st.geometry(folder,tick,key,bounds,on_part=visit)
            require(digest==expected['geometry_sha256'] and lamps==expected['lamps'] and
                    len(faces)==expected['faces'] and coverage['complete_linked_geometry'],'incomplete pose')
            tri = np.ascontiguousarray(indices[nz],'u4')
            views = rr.matrices(centre,faces)
            kept,_,_ = rr.native(lib,parts,xyz,tri,views)
            dense,dropped = rr.partition(parts,np.asarray(xyz-centre,'f4'),tri,faces,kept,lib.blockSize())
            gl = tr.Replay(g,shaders,faces,side=rpt.SIDE)
            upload(g,parts,xyz,views)
            g._put(INDICES,tri)
            g._put(COMMANDS,np.concatenate((dense,kept,dropped)))
            g.use(gl.cast)
            work = dict(dense=[(0,len(dense))],kept=[(dense.nbytes,len(kept))],
                        dropped=[(dense.nbytes+kept.nbytes,len(dropped))])
            depth = rpt.read(gl,work['dense'])
            require(depth.any() and np.array_equal(depth,rpt.read(gl,work['kept'])),'skinned depths changed')
            require(not rpt.read(gl,work['dropped']).any(),'discarded skin covered a texel')
            metrics = {k:rpt.pipeline_stats(gl,w) for k,w in work.items()}
            for k,stats in metrics.items():
                require(stats['submitted']==expected['counters'][k]['submitted'],'different submitted set')
                for name,count in stats.items():
                    totals[k+'_'+name]+=count
            del work['dropped']
            times = rpt.times(gl,work)
            for k,t in times.items():
                gpu[k].extend(t)
            row = dict(tick=tick,geometry_sha256=digest,faces=len(faces),lamps=lamps,texels=depth.size,
                       covered=int(np.count_nonzero(depth)),depth_sha256=sha(depth),counters=metrics,
                       mismatch=0,discarded_coverage=0)
            rows.append(row)
            totals.update({k:row[k] for k in ('texels','faces','lamps','covered','mismatch','discarded_coverage')})
            print(tick,len(faces),row['covered'],flush=True)
        require(len(rows)==6 and totals['texels']==reference['summary']['texels'],'incomplete census')
        return dict(spdx='GPL-3.0-or-later',gl=g.info['gl'],device=g.info['device'],sources=rr.sources(),
                    shader_functions=pins,fixture_shader_sha256=sha(shaders['cast'].encode()),
                    interior=rpt.vr.CORE,guard=rpt.vr.GUARD,summary=dict(totals),poses=rows,
                    warmup=rpt.WARM,runs_per_pose=rpt.RUNS,
                    gpu_ms_p50_p95={k:tr.stats(t).tolist() for k,t in gpu.items()},
                    scope=['Opaque rigged GLSL function bodies with batched inputs and layered output.',
                           'Repacked captured weights and folded bind shape. Body and rigid parts use identity skin.',
                           'Six earlier poses of one whole avatar. No alpha textures, scene, GL state sorting or crowd.',
                           'One full array clear and one indirect batch per timed variant. GPU queries exclude CPU selection.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    root = tr.REPO/'.fixture-tmp/m01'
    root.mkdir(exist_ok=True,parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(root)
    with tempfile.TemporaryDirectory(dir=root) as work:
        lib = rr.build(Path(work))
        try:
            result = run(args.folder,lib)
        finally:
            _ctypes.FreeLibrary(lib._handle)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary'])
    print(result['gpu_ms_p50_p95'])
