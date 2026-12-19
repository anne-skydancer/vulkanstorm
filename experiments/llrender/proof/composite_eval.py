# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare full geometry, the bare body, fitted volumes and reduced attachment meshes."""
import argparse
from collections import Counter
import json
from pathlib import Path

import composite_caster as caster
import composite_gpu
from composite_shell import Shell
import coverage_avatar as avatar
import numpy as np
from replay import require,sha

cg = composite_gpu.cg
TARGET = avatar.TARGET.with_name('composite-avatar.json')
NAMES = ('full','body','shell','composite')


def render(gpu,scene,model,producer,shell,peak):
    lamps = [*scene.lights,avatar.offset_lamp(scene,True),avatar.offset_lamp(scene)]
    outputs = {}
    stats = {}
    for variant,name in enumerate(NAMES):
        if name=='full':
            v,tri = scene.v,scene.indices
        elif name=='body':
            v,tri = model.v[:model.body_count],model.tri[:model.body_faces]
        elif name=='shell':
            v,tri = shell
        else:
            v,tri = model.v,model.tri
            error = producer.pose(model)
        if name!='composite':
            gpu.g._put(cg.VERTICES,v)
            gpu.g._put(cg.INDICES,tri)
        fields = []
        submitted = 0
        for j,light in enumerate(lamps):
            jobs = light.jobs if name=='full' else avatar.jobs_for(tri,light)
            if j<len(scene.lights):
                submitted += int(jobs[:,0].sum(dtype='u8'))//3
            gpu.g._put(cg.COMMANDS,jobs)
            r = cg.cr.Raster(gpu.g,gpu.src,light.faces,8)
            try:
                fields_out,times = avatar.cc.render(gpu,r,(0,len(jobs)),light,scene.tick*10+variant,
                                                     (4,),time=j==peak)
                if j==peak:
                    measurement = times
                fields.append(fields_out['s8_r4_gentle'])
            finally:
                r.close()
        outputs[name] = fields
        stats[name] = dict(triangles=len(tri),vertices=len(v),submitted=submitted,
                           gpu_ms_p50_p95=measurement)
    return outputs,stats,error


def compare(gpu,scene,model,producer,shell,private,totals):
    # The foot neighbourhood and lamp selection are fixed before evaluating any variant.
    near = np.min(((scene.floorXY[:,:,None,:]-model.feet[:,:2])**2).sum(3),axis=2)<.10**2
    peak = np.argmax([np.count_nonzero(l.blocked&l.valid&l.in_range) for l in scene.lights])
    fields,stats,error = render(gpu,scene,model,producer,shell,peak)
    for name in NAMES:
        counts = Counter()
        for j,lamp in enumerate(scene.lights):
            where = lamp.valid&lamp.in_range
            trial = fields[name][j]
            baseline = fields['full'][j]
            counts.update(avatar.compare(lamp.blocked,trial<.5,where,near))
            delta = abs(baseline-trial)
            counts['absolute_error_sum'] += float(delta[where].sum(dtype=float))
            counts['large_differences'] += int(((delta>.5)&where).sum())
        stats[name]['quality'] = avatar.summary(counts)
        totals[name].update(counts)
    if private:
        caster.save(private,scene,model)
        for k,view in [(-2,'side'),(-1,'above')]:
            masks = {name:fields[name][k] for name in NAMES}
            require(min(min(f[[0,-1]].min(),f[:,[0,-1]].min()) for f in masks.values())>.99,
                    'cropped display')
            np.savez_compressed(private/f'{view}-{scene.tick}.npz',**masks)
    print(scene.tick,[(k,s['triangles'],s['quality']['iou_pct'],s['quality']['near_foot_retention_pct'])
                      for k,s in stats.items()],flush=True)
    return dict(tick=scene.tick,lamps=len(scene.lights),in_sphere=sum(int((l.valid&l.in_range).any())
                 for l in scene.lights),pairs=sum(len(l.points) for l in scene.lights),
                 timed_receivers=len(scene.lights[peak].points),skin_max_error_m=error,
                 pose_gpu_ms_p50_p95=producer.timing(model),cache=model.stats,variants=stats)


def run(folder,private):
    prev = json.loads(avatar.TARGET.read_bytes())
    shaders = composite_gpu.shaders()
    old = json.loads(avatar.cc.TARGET.read_bytes())['glsl_sha256']
    require(all(sha(shaders[k].encode())==v for k,v in old.items()),'changed coverage program')
    totals = {k:Counter() for k in NAMES}
    parts,rows = [],[]
    recipes = caster.Recipes()
    volumes = None
    with cg.Renderer(cg.SIDE,cg.SIDE) as g:
        gpu = cg.Coverage(g,shaders)
        producer = composite_gpu.Producer(gpu)
        def collect(p,offset,kind):
            parts.append((p,offset,kind))
        for scene in avatar.motion.scenes(folder,on_part=collect):
            m = recipes.assemble(folder,scene,parts)
            parts.clear()
            if volumes is None:
                volumes = Shell(folder,scene)
            v,tri = volumes.pose(folder,scene)
            shell = (np.vstack((m.v[:m.body_count],v)),np.vstack((m.tri[:m.body_faces],tri+np.uint32(m.body_count))))
            rows.append(compare(gpu,scene,m,producer,shell,private,totals))
        require(producer.count==len(rows)==6,'expected a single pose producer per frame')
    for name,reference in [('body','sphere_person'),('full','sphere_full')]:
        require(all(avatar.summary(totals[name])[k]==v for k,v in prev['summary'][reference].items()),
                'changed '+name+' control')
    stats = {}
    for name in NAMES:
        all_rows = [r['variants'][name] for r in rows]
        stats[name] = dict(quality=avatar.summary(totals[name]),
                           triangles=[x['triangles'] for x in all_rows],
                           submitted=sum(x['submitted'] for x in all_rows))
    require(sum(r['pairs'] for r in rows)==4683716 and sum(r['lamps'] for r in rows)==86 and
            sum(r['in_sphere'] for r in rows)==73 and stats['full']['submitted']==prev['submitted'][0],
            'changed replay census')
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                interior=512,guard=16,samples=8,reads=4,pose_count=producer.count,
                glsl_sha256={k:sha(shaders[k].encode()) for k in ['poseOnce','cast','resolveEight','fourReads']},
                summary=stats,poses=rows,scope=[
                'Opaque silhouette trial only. Includes every nonzero-base-alpha face. No transparency qualification.',
                'Full detail uses the original face culler. Reduced casters submit a whole mesh on requested faces.',
                'Independent full centre rays inside the spherical range. Absolute differences compare filtered visibility against filtered full.',
                'GPU stage intervals for the most blocked lamp per pose. Pose timing measured separately on resident input.',
                'Display lamps are synthetic and excluded from statistics. No avatar receivers or live viewer timing.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    parser.add_argument('--record',action='store_true')
    args=parser.parse_args()
    result=run(args.folder,args.private)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary'])
