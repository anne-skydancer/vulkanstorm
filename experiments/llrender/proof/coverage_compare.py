# SPDX-License-Identifier: GPL-3.0-or-later
"""Four versus eight raster samples and one versus four receiver reads."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

import coverage_gpu as cg
import coverage_room as room
import coverage_fixture as fixture
import numpy as np
from replay import require, sha

TARGET = cg.tr.TARGET.with_name('coverage.json')


def score(field,lamp):
    truth = lamp.blocked
    edge = lamp.edge
    area = lamp.disk
    valid = lamp.valid
    incorrect = (field<.5)!=truth
    absolute = abs(field-area)
    return Counter(centre_errors=int((valid&incorrect).sum()),edge_errors=int((edge&incorrect).sum()),
                   lost=int((valid&truth&incorrect).sum()),added=int((valid&~truth&incorrect).sum()),
                   mae_sum=float(absolute[valid].sum(dtype=float)),edge_mae_sum=float(absolute[edge].sum(dtype=float)),
                   penumbra=int(((field>.1)&(field<.9)&valid).sum()))


def render(gpu,raster,work,lamp,pose,reads=(1,4),time=False):
    gpu.describe(raster,lamp,pose)
    raster.draw(work)
    gpu.publish(raster)
    fields = {}
    points = lamp.points
    n = raster.samples
    for count in reads:
        v = gpu.evaluate(points,count)
        require(v.min()>=0 and v.max()<=1,
                f'{int((v[:,0]<0).sum())} invalid lookups out of {len(points)}, pose {pose}')
        require(np.array_equal(v[:,0]<.5,v[:,1]<.5),'toe displaced contour')
        for col,suffix in [(0,''),(1,'_gentle')]:
            name = f's{n}_r{count}'+suffix
            field = np.zeros(lamp.valid.shape,'f4')
            field[lamp.valid] = v[:,col]
            fields[name] = field
    timing = gpu.times(raster,work,points,reads[-1]) if time else None
    return fields,timing


def evaluate(src,scene,private,fixture_mode):
    sums = defaultdict(Counter)
    count = Counter()
    timings = {}
    peak = np.argmax([lamp.edge.sum() for lamp in scene.lights])
    with cg.Renderer(cg.SIDE,cg.SIDE) as g:
        gpu = cg.Coverage(g,src)
        work = cg.upload(g,scene.v,scene.indices)
        for j,lamp in enumerate(scene.lights):
            count.update(lamps=1,pairs=len(lamp.points),edge=int(lamp.edge.sum()),
                         blocked=int((lamp.blocked&lamp.valid).sum()))
            values = {}
            for n in (4,8):
                r = cg.cr.Raster(g,src,lamp.faces,n)
                try:
                    fields,_ = render(gpu,r,work,lamp,scene.tick)
                    if j==peak:
                        timings[str(n)] = dict(receivers=len(lamp.points),reads=1 if n==4 else 4,
                            gpu_ms_p50_p95=gpu.times(r,work,lamp.points,1 if n==4 else 4))
                    values.update(fields)
                finally:
                    r.close()
            for name,v in values.items():
                sums[name].update(score(v,lamp))
            if private and j==peak:
                private.mkdir(parents=True,exist_ok=True)
                name = ('figure-' if fixture_mode else 'floor-')+str(scene.tick)
                extra = dict(beauty=scene.beauty) if fixture_mode else {}
                np.savez_compressed(private/(name+'.npz'),**extra,valid=lamp.valid,blocked=lamp.blocked,
                                    edge=lamp.edge,disk=lamp.disk,**values)
    for result in sums.values():
        result['edge_mae'] = result.pop('edge_mae_sum')/count['edge']
        result['mae'] = result.pop('mae_sum')/count['pairs']
    print('pose',scene.tick,'timing',timings,'pairs',count['pairs'],flush=True)
    return dict(tick=scene.tick,triangles=len(scene.indices),counts=count,measurements=sums,
                most_edges=int(peak),timings=timings)


def run(folder,private,fixture_only):
    src = cg.shaders()
    with cg.Renderer(cg.SIDE,cg.SIDE) as g:
        gpu = cg.Coverage(g,src)
        controls = [dict(depth=cg.cr.controls(g,src,n),coverage=cg.controls(g,src,gpu,n)) for n in (4,8)]
    figures = [evaluate(src,scene,private,True) for scene in fixture.scenes()]
    floors = [] if fixture_only else [evaluate(src,scene,private,False) for scene in room.scenes(folder)]
    if not fixture_only:
        require(sum(p['counts']['pairs'] for p in floors)==5221386,'incomplete archived floor')
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                glsl_sha256={k:sha(s.encode()) for k,s in src.items()},
                interior=512,guard=16,controls=controls,figures=figures,floors=floors,
                scope=['Slang raster + vertex probe. MSAA D32F scratch and resolved RG16F coverage by receiving plane.',
                       'sN_rM is N raster samples and M bilinear lookups. Gentle onset after reconstruction.',
                       'Previous recovered room masks, fresh centre rays and archived 64-ray disk coverage.',
                       'Each isolated highlight lamp uses all six faces. GPU elapsed, 6 warmups and 16 measurements.',
                       'No material alpha, tint, live state changes, or viewer frame timing.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    parser.add_argument('--fixture-only',action='store_true')
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    require(not (args.record and args.fixture_only),'refusing partial evidence')
    report=run(args.folder,args.private,args.fixture_only)
    if args.record:
        TARGET.write_text(json.dumps(report,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
