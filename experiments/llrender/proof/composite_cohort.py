# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay all complete linked v3 avatars, then six simultaneous casters under one point lamp."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
from types import SimpleNamespace

import composite_caster as caster
import composite_gpu
import coverage_avatar as av
import numpy as np
import point_rays
import room
from replay import AVATAR, CONTROL, HUD, NO_POSE, RIGGED, UNKNOWN, decode, require, sha

cg = av.cg
TARGET = av.TARGET.with_name('composite-cohort.json')
NAMES = ('full','body','composite')
TICKS = range(6,18)
COUNTS = [0,0,2,6,4,3,4,3,3,3,4,4]
LAMP = np.array([-2.2,-1.45,5.75])
GROUP_LAMP = np.array([-3.4,-4.45,5.75])


def admit(source, frame, history):
    # Use the original ownership and bounds from M1SP. Unpacking M1GM
    # supplies the validated geometry, including shared vertex streams.
    links = defaultdict(list)
    for slot, item in source.items.items():
        if not item.flags & HUD:
            links[item.key if item.flags & AVATAR else item.parent].append(slot)
    stats, accepted = Counter(), []
    for owner in source.items.values():
        if not owner.flags & AVATAR or owner.flags & (CONTROL|HUD):
            continue
        group = links[owner.key]
        kinds = ['body' if source.items[s].key == owner.key else
                 'rigged' if source.items[s].flags & RIGGED else 'rigid' for s in group]
        if set(kinds) != {'body','rigged','rigid'}:
            reason = 'missing_link_class'
        elif any(s not in frame.meshes or frame.meshes[s].issues or not frame.meshes[s].parts
                 for s in group):
            reason = 'incomplete_mesh'
        elif owner.flags & (UNKNOWN|NO_POSE):
            reason = 'unknown_pose_or_bounds'
        else:
            reason = 'accepted'
            accepted.append((owner,list(zip(group,kinds,strict=True))))
        history[owner.key][reason] += 1
        stats[reason] += 1
        stats['observations'] += 1
    require(len(accepted)==COUNTS[source.tick-6], 'changed linked cohort')
    return accepted, stats


def geometry(folder, frame, owner, group, recipes):
    # Keep offsets into the full vertex array even for invisible parts.
    # The reference discards only zero-base-alpha faces, like st.geometry.
    tick = frame.scene.tick
    lo, hi = np.array(owner.box).reshape(2,3)
    centre = (lo+hi)*.5
    vertices, indices, parts = [], [], []
    offset = 0
    for slot, kind in group:
        for part in frame.meshes[slot].parts:
            xyz = room.skin(part)
            require((xyz>=lo-caster.st.sd.PAD).all() and (xyz<=hi+caster.st.sd.PAD).all(),
                    'caster outside padded bounds')
            parts.append((part,offset,kind))
            vertices.append(xyz-centre)
            if part.material.base[3]!=0:
                indices.append(part.indices.reshape(-1,3)+np.uint32(offset))
            offset += len(xyz)
    v, tri = np.vstack(vertices).astype('f4'), np.vstack(indices)
    height = float(v[tri.ravel(),2].min())-.001
    scene = SimpleNamespace(centre=centre,key=owner.key,tick=tick,v=v,indices=tri,height=height)
    model = recipes.assemble(folder,scene,parts)
    m, n = model.body_count, model.body_faces
    require(model.tri[:n].max()<m and model.tri[n:].min()>=m and model.feet.shape==(2,3),
            'missing body or attachments')
    variants = dict(full=(v,tri), body=(model.v[:m],model.tri[:n]), composite=(model.v,model.tri))
    return SimpleNamespace(variants=variants, centre=centre, feet=model.feet, stats=model.stats,
                           compact=model)


def combine(people):
    # Preserve the measured relative translations and heights. A single
    # centre, receiving plane, lamp, and set of six faces serve the group.
    require(len(people)==6, 'expected six simultaneous subjects')
    centre = np.mean([p.centre for p in people],axis=0)
    combined = {}
    for name in NAMES:
        vertices, triangles = [], []
        offset = 0
        for p in people:
            v, tri = p.variants[name]
            vertices.append((v+(p.centre-centre)).astype('f4'))
            triangles.append(tri+np.uint32(offset))
            offset += len(v)
        combined[name] = np.vstack(vertices), np.vstack(triangles)
    feet = np.vstack([p.feet+(p.centre-centre) for p in people])
    return SimpleNamespace(variants=combined, feet=feet, centre=centre)


def ground(model, group):
    v, tri = model.variants['full']
    size = 1024 if group else 384
    active = v[tri.ravel()]
    lo, hi = active.min(0).astype(float), active.max(0).astype(float)
    x, y = (lo[:2]+hi[:2])*.5
    axis = (np.arange(size)+.5-size/2)/64
    # Leave additional space on the side opposite the single test light.
    a, b = np.meshgrid(axis+x+.625,axis+y+.375)
    floor = np.column_stack((a.ravel(),b.ravel(),np.full(size*size,lo[2]-.001)))
    height = floor[0,2]
    offset = GROUP_LAMP if group else LAMP
    origin = offset.copy()
    origin[2] += height
    faces, _, points, slopes, z0 = av.cc.room.projection(offset,24. if group else 12.,floor-origin)
    faces[:,0,2] = origin[2]
    valid = np.ones((size,size),bool)
    lamp = SimpleNamespace(faces=faces,points=points,slopes=slopes,z0=z0,valid=valid)
    return lamp, floor


def measure(gpu, model, tick, people=(), producer=None):
    lamp, floor = ground(model, bool(people))
    mask = lamp.valid
    origin = lamp.faces[0,0,:3]
    v, tri = model.variants['full']
    truth = point_rays.blocked(v[tri],[origin],floor)[0].reshape(mask.shape)
    require(truth.any(), 'empty ray reference')
    near = np.zeros_like(mask)
    for foot in model.feet:
        d = floor[:,:2]-foot[:2]
        near |= (np.einsum('ij,ij->i',d,d)<.10**2).reshape(mask.shape)
    edge = av.cc.room.pq.boundary(mask,truth)
    row = dict(tick=tick, triangles={k:len(t) for k,(_,t) in model.variants.items()},
               sole_height_mm=np.round((model.feet[:,2].astype(float)-floor[0,2])*1000,3).tolist(),
               border_hits=int(truth.sum()-truth[1:-1,1:-1].sum()), edge=int(edge.sum()))
    if people:
        # A separately traced union guards against a missing or shifted caster.
        occupancy = np.zeros(mask.shape,'u1')
        counts = []
        start = 0
        for person in people:
            end = start+len(person.variants['full'][1])
            blocked = point_rays.blocked(v[tri[start:end]],[origin],floor)[0].reshape(mask.shape)
            occupancy += blocked
            counts.append(int(blocked.sum()))
            start = end
        require(start==len(tri) and min(counts)>0 and (occupancy>1).any() and np.array_equal(occupancy>0,truth),
                'combined rays disagree with separate subjects')
        row.update(individual_blocked=counts, overlapping_rays=int((occupancy>1).sum()),
                   union_mismatch=0)
    fields = {'rays':(~truth).astype('f4')}
    scores = {}
    raster = cg.cr.Raster(gpu.g,gpu.src,lamp.faces,8)
    try:
        for i, (name,(v,tri)) in enumerate(model.variants.items()):
            jobs = av.jobs_for(tri,lamp)
            if producer is not None and name=='composite':
                row['max_pose_error_m'] = producer.pose(model.compact)
                gpu.g._put(cg.COMMANDS,jobs)
                work = (0,len(jobs))
            else:
                work = cg.upload(gpu.g,v,tri,jobs)
            values, _ = av.cc.render(gpu,raster,work,lamp,3*tick+i,(4,))
            field = fields[name] = values['s8_r4_gentle']
            hit = field<.5
            score = av.compare(truth,hit,mask,near)
            score.update(lost=int((truth & ~hit).sum()), added=int((hit & ~truth).sum()),
                         edge_errors=int((edge & (truth!=hit)).sum()),
                         added_near_feet=int((near & hit & ~truth).sum()))
            scores[name] = score
    finally:
        raster.close()
    return row, scores, fields


def metrics(scores):
    result = {}
    for name, counts in scores.items():
        result[name] = av.summary(counts)
        if not counts['near_feet']:
            result[name]['near_foot_retention_pct'] = None
    return result


def sheet(path, rows, group=False):
    from matplotlib.backends.backend_agg import FigureCanvasAgg
    from matplotlib.figure import Figure
    n = 1 if group else 2
    cell = 1024 if group else 384
    step = (cell+4)*4+20
    band = cell+54
    w, h = n*step+16, ((len(rows)+n-1)//n)*band+116
    fig = Figure(figsize=(w/100,h/100),dpi=100,facecolor='#111922')
    FigureCanvasAgg(fig)
    def label(x,y,s,size=11,bold=False):
        fig.text(x/w,1-y/h,s,va='center',color='#f6f7fc' if bold else '#b6cadd',
                 size=size,weight='bold' if bold else 'normal')
    title = 'Six simultaneous avatars' if group else 'Recorded avatars under one test light'
    label(16,25,title,17,True)
    for col in range(n):
        for j,key in enumerate(('Centre rays','Full mesh','Joint-driven body','Body with attachments')):
            label(16+col*step+j*(cell+4),60,key,12,True)
    for i,(tag, fields) in enumerate(rows):
        x, y = 16+(i%n)*step, 78+(i//n)*band
        for j, field in enumerate(fields.values()):
            gray = np.rint(20+208*field[::-1]).astype('u1')
            fig.figimage(np.repeat(gray[...,None],3,axis=2),x+j*(cell+4),h-y-cell,origin='upper')
        label(x,y+cell+18,tag)
    label(16,h-25,f'{cell//64} × {cell//64} m per view    /    Point rays against the full mesh    /    Eight samples per texel and four reads for all three raster views')
    fig.savefig(path)
    fig.clear()


def run(folder, private=None):
    recipes = caster.Recipes()
    src = composite_gpu.shaders()
    recipe_hash = sha(Path(caster.__file__).read_bytes())
    history, numbers, per_subject = defaultdict(Counter), {}, {}
    admissions, poses, photos = [], [], []
    totals = defaultdict(Counter)
    with cg.Renderer(cg.SIDE,cg.SIDE) as g:
        gpu = cg.Coverage(g,src)
        producer = composite_gpu.Producer(gpu)
        for tick in TICKS:
            path = folder/'packets'/f'{tick}.m1'
            census, payload = path.read_bytes(), path.with_suffix('.m1g').read_bytes()
            source = decode(census)
            require(source.world and source.tick==tick and payload[:8]==b'M1GM\x03\0\0\0','wrong corpus')
            frame = room.unpack(census,payload)
            selected, stats = admit(source,frame,history)
            admissions.append(dict(tick=tick,packet_sha256=sha(payload),**stats))
            people = []
            for owner, group in selected:
                tag = numbers.setdefault(owner.key,f'S{len(numbers)+1:02d}')
                person = geometry(folder,frame,owner,group,recipes)
                row, scores, fields = measure(gpu,person,tick,producer=producer)
                row.update(subject=tag,recipe=dict(person.stats),scores=metrics(scores))
                poses.append(row)
                subject = per_subject.setdefault(tag,defaultdict(Counter))
                for name, score in scores.items():
                    subject[name].update(score)
                    totals[name].update(score)
                if private:
                    photos.append((tag,tick,fields))
                if tick==9:
                    people.append(person)
            del frame, payload
            if tick==9:
                union, scores, fields = measure(gpu,combine(people),tick,people)
                union['scores'] = metrics(scores)
                if private:
                    sheet(private/'cohort-union.png',[('Tick 9     /     Recorded relative placement',fields)],True)
            print(tick,len(selected),len(poses),'observations',len(numbers),'subjects',flush=True)
    require(len(poses)==producer.count==36 and len(numbers)==12, 'cohort changed')
    subjects = {tag:dict(admission=dict(history[key]),scores=metrics(per_subject[tag]))
                for key,tag in numbers.items()}
    if private:
        seen, first, all_rows = set(), [], []
        for tag,tick,fields in sorted(photos):
            pair = (f'{tag}     /     Tick {tick}',fields)
            all_rows.append(pair)
            if tag not in seen:
                first.append(pair)
                seen.add(tag)
        sheet(private/'cohort.png',first)
        sheet(private/'cohort-all.png',all_rows)
    return dict(spdx='GPL-3.0-or-later',device=g.info['device'],gl=g.info['gl'],
                shaders={k:sha(s.encode()) for k,s in src.items() if k in ('cast','fill','resolveEight','fourReads','poseOnce')},
                recipe_sha256=recipe_hash,budget=caster.BUDGET,interior=512,guard=16,samples=8,reads=4,
                lamp_offset_m=LAMP.tolist(),union_lamp_offset_m=GROUP_LAMP.tolist(),
                observations=len(poses),subjects=subjects,admissions=admissions,
                summary=metrics(totals),union=union,poses=poses,
                scope=['All complete known non-control avatar records with both rigged and rigid attachments in v3 world packets.',
                       'Opaque two-sided nonzero-base-alpha geometry. No textures, transmission, viewer path or performance estimate.',
                       'Original posed positions and a fixed synthetic point light per subject. Each 6 m square lies 1 mm below the outfit.',
                       'Centre rays use original geometry. The individual composite uses one Slang vertex pass. All raster results use four reads and gentle onset.',
                       'Foot retention uses true shadow samples within 10 cm in XY of either proxy sole. A null result means no such samples.',
                       'Tick 9 uses preposed vertices and measured relative placement on a shared 16 m square. The lamp was offset to exercise overlap. Excluded from individual totals.',
                       'All receiver grids use 64 pixels per metre. Contact sheets display the first pose per subject and all poses separately.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--private',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if args.private:
        args.private.mkdir(parents=True,exist_ok=True)
    result = run(args.folder,args.private)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    print(result['summary'])
    print(result['union'])
