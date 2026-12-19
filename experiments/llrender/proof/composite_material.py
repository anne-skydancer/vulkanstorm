# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit material routing and count a solid-only shadow reduction with full separate alpha geometry."""
import argparse
from collections import Counter, defaultdict
from dataclasses import replace
import json
from pathlib import Path
from types import SimpleNamespace

import composite_caster as caster
import numpy as np
from replay import require
from room import Surface

TARGET = Path(__file__).resolve().parents[1]/'evidence'/'composite-material.json'
ROUTES = ('solid','cutout','transmission','unresolved','invisible')


def classify(m):
    # The opaque comparison excludes zero base alpha throughout. M1SP
    # scene.h reserves 3 for unknown opacity (including non-RGB legacy
    # textures without an explicit mode). Never infer solidity from that.
    if m.base[3] == 0:
        return 'invisible'
    if m.alpha not in (0,1,2):
        return 'unresolved'
    if m.alpha in (1,2) and m.texture and m.pixels is None:
        return 'unresolved'
    if m.alpha == 1 or (not m.pbr and m.base[3] < 1):
        return 'transmission'
    return 'cutout' if m.alpha == 2 else 'solid'


def signature(m):
    # Equality of recovered Surface fields only. A texture token refers
    # to at most one captured swatch within this pose.
    alpha = (m.alpha,m.base[3],m.cutoff)
    material = (alpha,m.base,m.emissive,m.metallic,m.roughness,m.flags,
                m.pbr,m.uv,m.texture,m.pixels is not None)
    return alpha,material


def duplicates(groups):
    counts = Counter(groups=0, members=0, extra_parts=0, extra_triangles=0,
                     differing_alpha=0, differing_material=0, differing_route=0)
    breakdown = Counter()
    for parts in groups.values():
        if len(parts)<2:
            continue
        alpha,material = zip(*(signature(p.material) for p in parts))
        policies = set(classify(p.material) for p in parts)
        # Exact same bind vertices (including attributes), indices and
        # palette. This emulates the apparent duplicate key in Recipes.
        extra = (len(parts)-1)*len(parts[0].indices)//3
        counts.update(groups=1,members=len(parts),extra_parts=len(parts)-1,extra_triangles=extra,
                      differing_alpha=int(len(set(alpha))>1),differing_material=int(len(set(material))>1),
                      differing_route=int(len(policies)>1))
        modes = '+'.join(str(m[0]) for m in sorted(alpha))
        breakdown[modes] += extra
    return dict(counts,extra_triangles_by_mode_pair=dict(breakdown))


def controls():
    solid = Surface((1.,)*4,(0.,)*3,0.,1.,0,0,.5)
    translucent = (.8,.7,.6,.5)
    pixels = np.full((64,64,4),255,dtype='u1')
    cases = [
        ('opaque',solid,'solid'),
        ('untextured mask',replace(solid,alpha=2),'cutout'),
        ('mask with swatch',replace(solid,alpha=2,texture=1,pixels=pixels),'cutout'),
        ('missing mask',replace(solid,alpha=2,texture=1),'unresolved'),
        ('missing blend',replace(solid,alpha=1,texture=1),'unresolved'),
        ('blend',replace(solid,alpha=1,base=translucent),'transmission'),
        ('zero base',replace(solid,alpha=1,texture=1,base=(1.,1.,1.,0.)),'invisible'),
        ('unknown mode',replace(solid,alpha=3),'unresolved'),
        ('unknown with swatch',replace(solid,alpha=3,texture=1,pixels=pixels),'unresolved'),
        ('legacy partial factor',replace(solid,base=translucent),'transmission'),
        ('missing PBR mask',replace(solid,pbr=True,alpha=2,texture=1,base=translucent),'unresolved'),
        ('PBR mask with partial factor',replace(solid,pbr=True,alpha=2,base=translucent),'cutout'),
        ('PBR opaque with partial factor',replace(solid,pbr=True,base=translucent),'solid')]
    differences = {}
    for name,m,expected in cases:
        require(classify(m)==expected, 'material reference failed for '+name)
        actual = caster.route(m)
        require(actual in ROUTES,'unrecognised caster route')
        if actual != expected:
            differences[name] = dict(caster=actual,reference=expected)
    def part(m):
        return SimpleNamespace(material=m,indices=np.zeros(6,'u4'))
    conflict = duplicates({0:[part(solid),part(replace(solid,alpha=1))],
                           1:[part(solid),part(replace(solid,texture=3))]})
    require(conflict['differing_material']==2 and conflict['differing_alpha']==1 and
            conflict['differing_route']==1 and conflict['extra_triangles']==4, 'duplicate owner accounting')
    require(not differences, 'material routing differs from independent reference '+str(differences))
    owner = part(solid)
    other = part(replace(solid,alpha=1))
    entries = [(part(solid),0,'body'), (owner,1,'rigged'), (other,2,'rigged')]
    compact,detailed = caster.separate(entries)
    require(len(compact)==len(detailed)==1 and compact[0][0] is owner and detailed[0][0] is other,
            'lost an owner or included the classic body')
    owner.material = replace(solid,alpha=2)
    compact,detailed = caster.separate(entries)
    require(not compact and len(detailed)==2 and detailed[0][0] is owner and detailed[1][0] is other,
            'material-only transition did not preserve both owners')
    return dict(cases=len(cases),caster_differences=differences,material_transition=True)


def census(parts, indices, nonzero):
    solid, full, groups = [], [], defaultdict(list)
    by_route = Counter({k:0 for k in ROUTES})
    recipe = Counter(by_route)
    modes = Counter()
    missing = Counter(mask=0, blend=0, unknown=0, unknown_emissive_flag=0)
    offset = 0
    body = 0
    for p,start,kind in parts:
        n = len(p.indices)//3
        m = p.material
        subset = slice(offset,offset+n)
        require(np.array_equal(indices[subset],p.indices.reshape(-1,3)+start) and
                np.all(nonzero[subset] == (m.base[3]!=0)), 'source partition drift')
        offset += n
        if kind == 'body':
            body += n
            continue
        route = classify(m)
        by_route[route] += n
        recipe[caster.route(m)] += n
        if route == 'invisible':
            continue
        modes[str(m.alpha)] += n
        groups[caster.identity(p),p.palette.tobytes()].append(p)
        if route == 'solid':
            solid.append((p,start,kind))
        else:
            # One original range per owner, retaining its UV, texture,
            # cutoff and alpha. Never deduplicate transmitting surfaces.
            full.append((p,start,kind))
        if m.alpha == 3:
            missing['unknown'] += n
            missing['unknown_emissive_flag'] += n*int(bool(m.flags & 4))
        elif route == 'unresolved':
            missing['mask' if m.alpha==2 else 'blend'] += n
    active = sum(modes.values())
    require(offset == len(indices) and body+active == int(nonzero.sum())
            and active+by_route['invisible']==sum(by_route.values())==sum(recipe.values())
            and by_route['unresolved']==missing['mask']+missing['blend']+missing['unknown'],
            'inconsistent source census')
    def owners(items):
        return [(id(p),start,kind) for p,start,kind in items]
    compact,detailed = caster.separate(parts)
    require(by_route==recipe and owners(compact)==owners(solid) and owners(detailed)==owners(full),
            'material route or original range owner differs from independent reference')
    return compact,detailed,dict(original_body=body,nonzero_attachments=active,
                           by_route=dict(by_route),nonzero_by_mode=dict(modes),
                           unresolved_breakdown=dict(missing),nonzero_duplicates=duplicates(groups))


def run(folder):
    tests = controls()
    recipes = caster.Recipes()
    rows = []
    for tick,key,bounds,_ in caster.st.assignments(folder):
        parts = []
        xyz,indices,nz,info,_ = caster.st.geometry(folder,tick,key,bounds,
            on_part=lambda p,i,k: parts.append((p,i,k)))
        require(info['complete_linked_geometry'],'incomplete linked geometry')
        solid,full,item = census(parts,indices,nz)
        centre = (np.array(bounds[:3])+bounds[3:])*.5
        scene = SimpleNamespace(tick=tick,key=key,centre=centre,v=(xyz-centre).astype('f4'))
        model = recipes.assemble(folder,scene,solid)
        reduced = len(model.tri)-model.body_faces
        full_count = sum(len(p.indices)//3 for p,_,_ in full)
        require(full_count+item['by_route']['solid']==item['nonzero_attachments'] and
                not model.stats['duplicate_parts'] and 0<reduced<=recipes.budget,
                'solid reduction or owner coverage changed')
        result = dict(body=model.body_faces,solid=reduced,full_owners=len(full),full_triangles=full_count,
                      total=len(model.tri)+full_count)
        rows.append(dict(tick=tick,**item,separate_geometry=result))
        print(tick,item['by_route'],result['total'],'combined triangles',flush=True)
        del parts,full,solid,model,xyz,indices,nz,scene
    require(len(rows)==6,'incomplete pose series')
    return dict(spdx='GPL-3.0-or-later',controls=tests,solid_budget=recipes.budget,poses=rows,
                scope=['One avatar, six recorded poses. Counts are per pose before lamp and face repetition.',
                       'As in the opaque replay, exclude zero base alpha and separate the classic body placeholder.',
                       'Mode 0 is opaque, 1 blended, 2 masked. Capture mode 3 means unresolved. '
                       'Flag 4 identifies a legacy emissive mode when present.',
                       'Texture-dependent masks and blends require a recorded swatch. A 64-square swatch is a coarse observation.',
                       'Duplicate groups compare bind vertex bytes, indices and pose palette. '
                       'Alpha differences compare mode, base alpha and cutoff. Material differences include alpha.',
                       'Only independently classified solid attachments enter Recipes.assemble. '
                       'Other owners keep their full original ranges. Counts alone do not evaluate opacity.',
                       'Compact vertices have a separate UV stream and material owner ranges. This count-only control does not sample them.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path,nargs='?')
    parser.add_argument('--test',action='store_true')
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    if args.test:
        print(controls())
    if args.folder:
        report = run(args.folder)
        if args.record:
            TARGET.write_text(json.dumps(report,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    elif args.record or not args.test:
        parser.error('specify --test or a room directory')
