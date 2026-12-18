# SPDX-License-Identifier: GPL-3.0-or-later
"""Independent CPU measurement of sheet pressure on recovered point-shadow pages."""
import argparse
from collections import Counter
import json
import math
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

os.environ['OPENBLAS_NUM_THREADS'] = '1'
os.environ['MKL_NUM_THREADS'] = '1'
os.environ['OMP_NUM_THREADS'] = '1'
import numpy as np

from replay import ATTACHED, AVATAR, RIGGED, UNKNOWN, decode, require, sha
from room import BODY, Surface, skin, unpack
from schedule_demand import census
from tilt import trace

HERE = Path(__file__).resolve().parent
TARGET = HERE.parent/'evidence'/'room-overflow.json'
TMP = HERE.parents[2]/'.fixture-tmp'/'m01'
TICKS = (12,14,16)
MODELS = ('resolved','white_fallback','blend_cores_as_sheets','in_reach','world_only','avatar_only')
DEPTHS = ('raw','unique_d32','unique_unorm16','unique_object')
SIDE = 64


def build(tmp):
    compiler = shutil.which('g++')
    require(compiler,'g++ is needed for the CPU rasterizer')
    binary = tmp/('count.exe' if os.name=='nt' else 'count')
    command = [compiler,'-std=c++17','-O3','-ffp-contract=off',str(HERE/'room_overflow.cpp'),'-o',str(binary)]
    if os.name=='nt':
        command.append('-static')
    subprocess.run(command,cwd=tmp,check=True)
    return binary


def transformed_uv(part):
    # room.slang transformUV. Texture rows and UVs both use bottom-left origin.
    s = part.material
    sx,sy,du,dv,angle = s.uv
    c,t = math.cos(angle),math.sin(angle)
    u,v = part.vertices['uv'].astype(float).T
    if s.pbr:
        x,y = u*sx,(1-v)*sy
        return c*x+t*y+du,1-(c*y-t*x+dv)
    x,y = u-.5,v-.5
    return (c*x+t*y)*sx+.5+du,(c*y-t*x)*sy+.5+dv


def packet(slot,mode,missing,moving,alpha,cutoff,verts,indices,pixels=None):
    vertices = np.ascontiguousarray(verts,dtype='<f8')
    indices = np.ascontiguousarray(indices,dtype='<u4')
    require(vertices.shape==(len(verts),5) and np.isfinite(vertices).all() and
            indices.ndim==1 and len(indices)%3==0 and indices.max()<len(verts),'bad CPU mesh')
    if not missing:
        require(pixels is not None and pixels.shape==(64,64,4),'missing alpha swatch')
    return (struct.pack('<6I2d',len(vertices),len(indices),slot,mode,missing,moving,alpha,cutoff)
            +(b'' if missing else pixels[:,:,3].tobytes())+vertices.tobytes()+indices.tobytes())


def collect(binary,lights,parts,encode):
    with subprocess.Popen([str(binary)],stdin=subprocess.PIPE,stdout=subprocess.PIPE) as task:
        task.stdin.write(struct.pack('<2I',len(lights),len(parts)))
        for slot,pos,reach in lights:
            task.stdin.write(struct.pack('<4dI',*pos,reach,slot))
        for part in parts:
            task.stdin.write(encode(part))
        task.stdin.close()
        data = task.stdout.read()
        require(task.wait()==0,'CPU worker failed')
    # The last field records whether any actual blocker wrote depth.
    depths = np.frombuffer(data,'<u2').reshape(len(lights),len(MODELS),len(DEPTHS)+1,6,5*SIDE*SIDE)
    require(np.all(depths[:,:,1:-1]<=depths[:,:,:1]),'coalescing created layers')
    require(np.all(depths[:,:,-1]<=1),'opaque presence')
    return depths


def checks(binary):
    # Front-facing plane pairs cover +Z. Split along the shared diagonal, so a
    # double count there would fail the whole-face equality check. One reversed
    # winding guards against depending on the camera's backface policy.
    def square(z,mode=1,alpha=.5,slot=1,missing=2,moving=0,pixels=None):
        v = [(x*z,y*z,z,u,v) for x,y,u,v in
             ((-1,-1,0,0), (1,-1,1,0), (1,1,1,1), (-1,1,0,1))]
        return packet(slot,mode,missing,moving,alpha,.5,v,[0,1,2,3,2,0],pixels)
    def run(parts):
        return collect(binary,[(99,(0,0,0),3.5)],parts,lambda p:p)[0,:,:,4]
    parts = [square(1),square(2),square(2),square(3),square(4,moving=1),
             square(4.5,missing=1),square(5,mode=0),square(5),square(6),
             square(.5,slot=99,mode=0),square(.5,alpha=0),square(.5,mode=2,alpha=.1)]
    samples = run(parts)
    require(np.array_equal(run(parts[::-1]),samples),'order dependency')
    require(np.all(samples[0]==np.array([5,4,4,1,1])[:,None]),'wall, same depth or diagonal')
    require(np.all(samples[[0,1,2,4,5],0]==np.array([5,6,5,4,1])[:,None]) and
            samples[3,0,0]==3 and samples[3,0,32*64+32]==4,'policy separation')
    require(np.all(run([square(1,alpha=1),square(2)])[:,0]==np.array([0,0,2,0,0,0])[:,None]),
            'opaque blend core')
    mask = np.zeros((64,64,4),np.uint8)
    mask[:,:32,3] = 255
    at = run([square(1,mode=2,alpha=1,missing=0,pixels=mask),square(2)])[0,0]
    require(np.all(at[:4096].reshape(64,64)[:,:32]==0) and np.count_nonzero(at)==len(at)//2,
            'texture cutoff')
    packed = run([square(1),square(1.00001),square(1.00002)])[0]
    require(np.all(packed==np.array([3,3,1,1,0])[:,None]),'UNORM16 sensitivity')
    separate = run([square(1,slot=i+1) for i in range(4)])[0]
    require(np.all(separate==np.array([4,1,1,4,0])[:,None]),'separate owners at one depth')
    classic = Surface((1.,)*4,(0.,)*3,0.,1.,2,0,.5)
    pbr = Surface((1.,)*4,(0.,)*3,0.,1.,2,0,.5,pbr=True)
    require(mask_cutoff(classic)==.88 and mask_cutoff(pbr)==.5,'classic/PBR coverage')


def prepare(scene,source):
    parts = []
    stats = Counter()
    for slot,obj in source.items.items():
        if not obj.point_caster:
            continue
        stats['candidate_objects'] += 1
        stats['unknown_source_bounds'] += int(bool(obj.flags&UNKNOWN))
        m = scene.meshes.get(slot)
        if not m or not m.parts:
            stats['empty_or_absent_objects'] += 1
            continue
        stats['partial_objects'] += int(bool(m.issues))
        moving = int(bool(obj.flags&(AVATAR|RIGGED|ATTACHED) or m.parent[0]))
        for p in m.parts:
            s = p.material
            mode = s.alpha
            stats['recovered_parts'] += 1
            stats['recovered_triangles'] += len(p.indices)//3
            if m.kind==BODY:
                # Body material in room.py is a placeholder, not a measured opaque blocker.
                stats['placeholder_body_parts'] += 1
                missing = 1
            elif mode==3:
                stats['unspecified_alpha_parts_skipped'] += 1
                continue
            elif mode==0:
                stats['opaque_parts'] += 1
                missing = 2
            elif mode==1 and s.base[3]<=.02:
                stats['invisible_blend_parts'] += 1
                continue
            else:
                missing = 0 if s.pixels is not None else (1 if s.texture else 2)
                kind = 'blend' if mode==1 else 'mask'
                stats[kind+('_missing_swatch' if missing==1 else '_resolved')] += 1
            parts.append((slot,p,moving,missing))
    return parts,dict(stats)


def mask_cutoff(surface):
    # Surface.from_face routes translucent legacy colours to blend. The
    # remaining classic masks have unit vertex alpha, so the two tests
    # measured in shadow_mask_test.py reduce to a single threshold.
    if surface.alpha==2 and not surface.pbr:
        require(surface.base[3]==1.,'unexpected legacy mask opacity')
        return max(.88,surface.cutoff)
    return surface.cutoff


def encode_part(entry):
    slot,p,moving,missing = entry
    s = p.material
    vertices = np.column_stack((skin(p),*transformed_uv(p)))
    return packet(slot,s.alpha,missing,moving,s.base[3],mask_cutoff(s),vertices,p.indices,s.pixels)


def pages(values):
    """Split the six images into the six roots and 24 row-major fine pages."""
    roots = values[:,:,:SIDE*SIDE].reshape(-1,6,1,SIDE*SIDE)
    fine = values[:,:,SIDE*SIDE:].reshape(-1,6,2,SIDE,2,SIDE)
    return roots,fine.transpose(0,1,2,4,3,5).reshape(-1,6,4,SIDE*SIDE)


def rates(a):
    bins = np.bincount(np.minimum(a.ravel(),4),minlength=5)
    three,four = int(bins[3]),int(bins[4])
    return dict(total=a.size,zero=int(bins[0]),one=int(bins[1]),two=int(bins[2]),
                three=three,four_or_more=four,peak=int(a.max()),over_two=three+four,
                percent_over_two=round(100*(three+four)/a.size,6))


def pressure(values):
    roots,fine = pages(values)
    fails = [layer.max(-1)>2 for layer in (roots,fine)]
    both = fails[0]&fails[1]
    return dict(lamp_samples=len(values),lamps_over_two=int(np.count_nonzero((values>2).any((1,2)))),
                largest_single_sample_over_two=int((values>2).sum((1,2)).max()),
                layers=int(values.sum()),texels=rates(values),
                root_texels=rates(roots),fine_texels=rates(fine),
                root_pages=rates(roots.max(-1)),fine_pages=rates(fine.max(-1)),
                fine_failed_with_failed_root=int(both.sum()),
                fine_failed_with_usable_root=int((fails[1]&~fails[0]).sum()),
                otherwise_in_capacity_texels_in_double_failed_pages=int(np.count_nonzero(fine[both]<=2)))


def exposed(counts):
    # Count occupied depth texels made unreachable by the old lookup.
    # A visible leak would additionally require a receiver behind them.
    roots,fine = pages(counts[:,0])
    _,solid = pages(counts[:,-1])
    both = (roots.max(-1)>2)&(fine.max(-1)>2)
    return dict(fine_solid=int(solid.sum()),unreachable=int(solid[both].sum()),
                unreachable_without_overflow_at_texel=int(solid[both][fine[both]<=2].sum()),
                max_over_two_per_lamp=int((counts[:,0]>2).sum((1,2)).max()))


def capacity(values):
    root,fine = pages(values)
    roots,children = root.max(-1),fine.max(-1)
    rows = []
    for k in (2,3,4,8,16,32,64):
        over = values>k
        rows.append(dict(limit=k,texels=int(over.sum()),
                         excess_layers=int(values[over].sum())-k*int(over.sum()),
                         root_pages=int((roots>k).sum()),fine_pages=int((children>k).sum()),
                         double_failure=int(((children>k)&(roots>k)).sum())))
    return rows


def checks_pages():
    v = np.zeros((1,6,5*SIDE*SIDE),dtype=np.uint16)
    v[0,0,0] = 4
    for face in (0,1):
        v[0,face,SIDE*SIDE+63] = 3
        v[0,face,SIDE*SIDE+64] = 3
    out = pressure(v)
    # A separate blocker on a good texel next to an overloaded one. The
    # same geometry in face 1 has a usable root and must not be counted.
    solid = np.zeros_like(v)
    solid[0,:2,SIDE*SIDE+62:SIDE*SIDE+64] = 1
    require(exposed(np.stack((v,solid),axis=1))==dict(
        fine_solid=4,unreachable=2,unreachable_without_overflow_at_texel=1,
        max_over_two_per_lamp=5),'blocked sibling counts')
    require(out['root_pages']['over_two']==1 and out['fine_pages']['over_two']==4 and
            out['fine_failed_with_failed_root']==out['fine_failed_with_usable_root']==2 and
            out['otherwise_in_capacity_texels_in_double_failed_pages']==8190,'page grouping')


def run_tick(binary,folder,tick,eye):
    path = folder/'packets'/f'{tick}.m1'
    raw = path.read_bytes()
    payload = path.with_suffix('.m1g').read_bytes()
    source = decode(raw)
    _,lamps,digest = census(folder,tick,eye)
    require(source.digest==digest,'census changed during measurement')
    lights = [(key[0],pose[:3],1.5*params[6]) for key,spot,pose,params in lamps if not spot]
    require(0<len(lights)<=16,'no eligible point lamps')
    scene = unpack(raw,payload)
    parts,stats = prepare(scene,source)
    counts = collect(binary,lights,parts,encode_part)
    row = dict(tick=tick,census_sha256=digest,geometry_sha256=sha(payload),
               coverage=stats,resolved=pressure(counts[:,0,0]),opaque=exposed(counts[:,0]))
    print(tick,len(lights),'point lamps, texels over two',row['resolved']['texels']['over_two'],flush=True)
    return row,counts,{source.items[k].key for k,_,_ in lights}


def measure(binary,folder):
    angles = (folder/'packets'/'angles.bin').read_bytes()
    reference = json.loads((TARGET.parent/'schedule-demand.json').read_bytes())
    require(sha(angles)==reference['angles_sha256'],'wrong recording')
    displays = {f['sample']:i for i,f in enumerate(trace(angles)) if f['sample'] in TICKS}
    require(tuple(displays)==TICKS,'incomplete sample series')
    rows,layers,keys = [],[],set()
    for tick,index in displays.items():
        eye = struct.unpack_from('<3f',angles,12+944*index+56)
        row,counts,lamps = run_tick(binary,folder,tick,eye)
        keys.update(lamps)
        rows.append(row)
        layers.append(counts)
    all_counts = np.concatenate(layers)
    sensitivity = {name:pressure(all_counts[:,i,0]) for i,name in enumerate(MODELS)}
    for j in range(1,len(DEPTHS)):
        sensitivity[DEPTHS[j]] = pressure(all_counts[:,0,j])
    # Model independent partition builds. Both must succeed for a lookup.
    split = np.maximum(all_counts[:,4,0],all_counts[:,5,0])
    sensitivity['split_max'] = pressure(split)
    return dict(spdx='GPL-3.0-or-later',angles_sha256=sha(angles),
                distinct_recorded_lamp_keys=len(keys),samples=rows,models=sensitivity,
                opaque={MODELS[i]:exposed(all_counts[:,i]) for i in (0,1,3)},
                resolved_capacity_curve=capacity(all_counts[:,0,0]),
                method=[
                    'Three M1SP/M1GM samples. For each, use schedule_demand.census to select the sixteen nearest '
                    'eligible nearby point lamps. Repeated lamps count per sample. No projected spots or emitter self mesh.',
                    'Re-skin every recovered point caster. CPU two-sided triangle rasterization uses point.slang axes, '
                    '0.05 to 16 m axial clip, 8 subpixel bits at 128 square, half-open edges, one sample at each '
                    '64 square root and 128 square fine texel centre. Fine faces split into four 64 square pages.',
                    'Resolved uses mode 0 opaque, mode 2 mask at the material cutoff (at least 0.88 for classic), mode 1 blend only. '
                    'Ignore blend alpha <=0.02 and treat >=0.98 zero-transmission cores as opaque. '
                    'Use room.slang UV convention and bilinear repeat of recorded 64 square alpha at level 0. '
                    'Only sheets strictly in front of the nearest reversed D32F blocker count.',
                    'Page bins classify the maximum at any texel. Double failure means both the fine page and its '
                    'corresponding root exceed two, even at different texels. Rates include empty pages and texels.',
                    'Unreachable counts fine texels with written solid depth on double-failed pages. '
                    'It counts distinct atlas locations per lamp sample, without filtering or assuming a receiver.',
                    'unique_d32 and unique_unorm16 count distinct stored depths instead of fragments on resolved '
                    'rays. Coincidence does not prove duplicate geometry. Coalescing would still need to multiply transmission.',
                    'unique_object is an intentionally aggressive sensitivity test, counting each object only once per ray '
                    'even if it supplies several physically distinct surfaces. It cannot replace per-layer transmission.'
                ],
                limits=[
                    'Recovered geometry only. Empty, partial, missing and budget-limited records prevent inference of '
                    'live overflow. Missing blockers and missing sheets bias in opposite directions. No receiver weighting.',
                    'Resolved excludes unspecified alpha, placeholder body materials and missing blend or mask swatches. '
                    'white_fallback inserts opaque body placeholders and unit texture alpha where a swatch is missing. '
                    'blend_cores_as_sheets counts zero-transmission blend cores in the layer budget instead of depth.',
                    'in_reach also restricts hits to a sphere of 1.5 times the recorded radius. Other models use the '
                    'complete virtual frustum. This does not reproduce the viewer draw list, page demand, materials or timing.',
                    'world_only and avatar_only build disjoint pools independently. Avatar includes rigged, attached, '
                    'body and parented mesh records. split_max uses the larger per-texel pool count for capacity, '
                    'not physical layer totals. This proxy does not classify moving world geometry.'
                ])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path,nargs='?')
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if args.record and not args.folder:
        parser.error('specify the packet session')
    TMP.mkdir(parents=True,exist_ok=True)
    for var in ('TMP','TEMP','TMPDIR'):
        os.environ[var] = str(TMP)
    with tempfile.TemporaryDirectory(dir=TMP) as scratch:
        worker = build(Path(scratch))
        checks(worker)
        checks_pages()
        if args.folder:
            result = measure(worker,args.folder)
            if args.record:
                TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
            require(result==json.loads(TARGET.read_bytes()),'room overflow evidence mismatch')
            for name,model in result['models'].items():
                print(name,*[model[k]['over_two'] for k in ('texels','root_pages','fine_pages')],
                      model['fine_failed_with_failed_root'])
        print('PASS')
