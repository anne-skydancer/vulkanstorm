# SPDX-License-Identifier: GPL-3.0-or-later
"""Test whole-lamp publication and quantify repair demand using submitted face layouts."""
import argparse
from collections import Counter
import json
from pathlib import Path

from light_layouts import layouts, valid_tile_size, VIRTUAL_FACE
from replay import require, sha
from venue_layouts import geometry, TARGET as LAYOUTS, GUARD


TARGET = LAYOUTS.with_name('venue-publication.json')
TIERS = (2048,4096,8192)
SPARSE_TIERS = (16384,32768)
ROOT = 64


def publish(required, revision, layers):
    """Choose one complete level with the requested light, base, dynamic and material revisions."""
    require(bool(required),'empty projection')
    for size,faces in sorted(layers.items(),reverse=True):
        if size<=2*GUARD or not valid_tile_size(size, guarded=len(required)>1):
            continue
        if all(faces.get(i)==revision for i in required):
            return size
    return None  # The caller must render repairs. No visible default.


def checks():
    # Exhaust every subset of an omnidirectional lamp and rotate stale
    # generations through light, immutable base, pose and transmission.
    current = (1,2,3,4)
    for required in (range(6),[0,1,2],[0,3,4],range(5),[0]):
        root = dict.fromkeys(required,current)
        require(publish(required,current,{}) is None,'unavailable face treated as lit')
        for bits in range(1<<len(required)):
            fine = {i:current for j,i in enumerate(required) if bits&(1<<j)}
            complete = len(fine)==len(required)
            require(publish(required,current,{512:fine})==(512 if complete else None),'mixed coarse and fine')
            require(publish(required,current,{512:fine,64:root})==(512 if complete else 64),'missing root repair')
        for channel in range(len(current)):
            old = list(current)
            old[channel]-=1
            for i in required:
                partial = dict(root)
                partial[i]=tuple(old)
                require(publish(required,current,{512:partial,256:root})==256,'stale face consumed')
                require(publish(required,current,{512:partial,64:partial}) is None,'stale root consumed')
                if len(required)>1:
                    require(publish(required,current,{544:partial,512:root})==512,'stale virtual face consumed')
        require(publish(required,current,{32:root}) is None,'zero interior admitted')
        guarded = len(required)>1
        require(publish(required,current,{544:root})==(544 if guarded else None),'guarded width')
        for invalid in (513,543,545,1056,16384,32768):
            require(publish(required,current,{invalid:root}) is None,'invalid face width admitted')


def measure(folder):
    source = json.loads(LAYOUTS.read_bytes())
    raw = (folder/'packets/layouts.bin').read_bytes()
    require(sha(raw)==source['layouts_sha256'],'different layout')
    work = Counter()
    areas = []
    tiers = TIERS
    for display,_,_,lamps in layouts(raw):
        recorded = roots = repaired = 0
        # History did not include every revision. Model one coherent
        # generation per submitted lamp in this display. Never reuse it.
        for (point,lamp),(fov,aspect,sizes) in lamps.items():
            family,angle = geometry(point,fov,aspect)
            expected = tuple(angle)
            require(set(sizes)<=set(expected),'unexpected cube projection')
            rev = (lamp,display,display,display)
            layers = {}
            for face,size in sizes.items():
                layers.setdefault(size,{})[face] = rev
                recorded += size*size
            target = max(sizes.values())
            # M1LT has no atlas dimension. Include both possible sparse area
            # budgets on virtual captures and preserve historical reports.
            if VIRTUAL_FACE in layers:
                tiers = TIERS + SPARSE_TIERS
            require(target>=ROOT,'undersized tile')
            published = publish(expected,rev,layers)
            missing = len(expected)-len(sizes)
            resample = sum(s<target for s in sizes.values())
            work['lamp_displays']+=1
            work['required_faces']+=len(expected)
            work['missing_faces']+=missing
            work['smaller_faces']+=resample
            if published is None:
                work['groups_needing_work']+=1
                work[family+'_groups_needing_work']+=1
                require(missing or resample,'rejected complete current lamp')
            else:
                require(published==target and not (missing or resample),'accepted incomplete lamp')
            # Model actual replacement draws at the maximum submitted size.
            # Do not enlarge old depth via a copy or mark unavailable faces empty.
            fixed = dict(layers[target])
            for i in expected:
                fixed.setdefault(i,rev)
            require(publish(expected,rev,{target:fixed})==target,'failed to close a projection')
            repaired += len(expected)*target*target
            roots += len(expected)*ROOT*ROOT
        areas.append((recorded,roots,repaired))
    require(len(areas)==source['displays']['displays'],'lost display')
    expected_missing = sum(g['missing_faces'] for g in source['groups'].values())
    require(work['missing_faces']==expected_missing,'layout proof disagrees')
    budget = {}
    for i,name in enumerate(('as_submitted','all_roots','all_at_finest_submitted')):
        values = [a[i] for a in areas]
        budget[name] = dict(peak_texels_per_layer=max(values),
                            peak_blocks_64=(max(values)+ROOT*ROOT-1)//(ROOT*ROOT),
                            displays_over_area={str(t):sum(v>t*t for v in values) for t in tiers})
    return dict(spdx='GPL-3.0-or-later',layouts_sha256=source['layouts_sha256'],displays=len(areas),
                work=dict(work),area=budget,
                limits=['Submitted lamps only. The trace omits lamps with no submitted face. A common '
                        'current revision is assumed only for estimating layout repair demand.',
                        'Repairs model new draws. No pixels are synthesized. Area counts include guards '
                        'and exclude packing losses, other lamps, concurrent versions and additional layers.',
                        'Uniform 64-wide roots test coverage only. Matching face resolution cannot '
                        'guarantee sufficient detail or continuity by itself.'])


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    parser.add_argument('--record',action='store_true')
    args = parser.parse_args()
    checks()
    result = measure(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    require(result==json.loads(TARGET.read_bytes()),'publication evidence mismatch')
    print(result['work'],result['area'])
