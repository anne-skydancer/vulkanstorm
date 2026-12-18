# SPDX-License-Identifier: GPL-3.0-or-later
"""M1WA v1 private whole-avatar report. Stream one pair of displays at a time."""
import argparse
from collections import Counter
from dataclasses import dataclass
from hashlib import sha256
import json
import math
from pathlib import Path
import struct

import numpy as np
from PIL import Image

from replay import require

HEADER = struct.Struct('<16I8f')
THRESHOLD = .01
PRE,POST,LIVE,FRESH,FORWARD,WEIGHT = range(6)


@dataclass
class Frame:
    info: dict
    pixels: np.ndarray
    flags: np.ndarray
    values: np.ndarray
    torso: object
    lookup: np.ndarray

    @property
    def size(self):
        return self.info['width'],self.info['height']

    @property
    def paired(self):
        return self.info['measured_lamps']>0


def decode(header,stream,digest=None):
    require(len(header)==HEADER.size,'truncated display header')
    (display,frame,w,h,n,opaque,alpha,candidates,refreshed,measured,skipped,ran,waiting,
     capped,outside,total,elapsed,cosine,lx,ly,hx,hy,span,reserved) = HEADER.unpack(header)
    require(0<w<=8192 and 0<h<=8192 and n<=w*h<=4194304,'invalid viewport or pixel count')
    require(outside+n==w*h and total<=1021*outside,'invalid outside control')
    require(refreshed<=candidates,'more refreshed faces than candidates')
    require(all(map(math.isfinite,(elapsed,cosine,lx,ly,hx,hy,span,reserved))) and
            (cosine==-2 or abs(cosine)<=1.00001),'invalid projection or orientation')
    view = 'unknown' if cosine==-2 else 'back' if cosine>=.5 else 'front' if cosine<=-.5 else 'side'
    info = dict(display=display,frame=frame,width=w,height=h,view=view,
                back_facing_cos=None if cosine==-2 else cosine,opaque_draws=opaque,alpha_draws=alpha,
                candidate_faces=candidates,refreshed_faces=refreshed,measured_lamps=measured,
                skipped_lamps=skipped,ran=ran,waiting=waiting,capped=capped,elapsed_own_ms=elapsed,
                outside_pixels=outside,outside_mean=total/(256*outside) if outside else None)
    data = stream.read(16*n)
    require(len(data)==16*n,'truncated avatar pixels')
    if digest is not None:
        digest.update(header)
        digest.update(data)
    packed = np.frombuffer(data,'<u4').reshape(n,4)[:,0]
    flags = (packed>>30).astype(np.uint8)
    x,y = packed&8191,(packed>>16)&8191
    require(not np.any(packed&0x2000e000) and np.all(flags) and
            np.all(x<w) and np.all(y<h),'invalid pixel flags or coordinates')
    pixels = (x+y*w).astype(np.int32)
    lookup = np.full(w*h,-1,dtype=np.int32)
    order = np.arange(n,dtype=np.int32)
    lookup[pixels] = order
    require(np.array_equal(lookup[pixels],order),'duplicate avatar pixel')
    # Do not interpret the flag/coordinate word as two half-floats.
    values = np.frombuffer(data,'<f2').reshape(n,8)[:,2:].astype(np.float32)
    require(np.isfinite(values).all(),'nonfinite avatar sample')
    torso = None
    dx,dy = hx-lx,hy-ly
    length = math.hypot(dx,dy)
    if -1 not in (lx,ly,hx,hy) and length>=1 and span>=1:
        # A strip aligned with the projected spine. Membership still requires
        # an actual visible sample. Never infer ownership from this rectangle.
        u,v = x.astype(np.float32)+(.5-lx),y.astype(np.float32)+(.5-ly)
        along = u*dx+v*dy
        torso = (along>=0)&(along<=length*length)&(np.abs(u*dy-v*dx)<=.5*span*length)
    return Frame(info,pixels,flags,values,torso,lookup)


def mean(values):
    return float(np.mean(values,dtype=np.float64)) if len(values) else None


def change(delta):
    """Signed change in linear luma. All area counts are numbers of pixels."""
    if not len(delta):
        return None
    magnitude = np.abs(delta)
    return dict(pixels=len(delta),mean=mean(delta),mean_abs=mean(magnitude),
                p95_abs=float(np.percentile(magnitude,95)),peak_abs=float(magnitude.max()),
                area_fraction=float(np.count_nonzero(magnitude>THRESHOLD)/len(delta)),
                brighter=int(np.count_nonzero(delta>THRESHOLD)),
                darker=int(np.count_nonzero(delta < -THRESHOLD)))


def region(f,mask=slice(None)):
    flags,values = f.flags[mask],f.values[mask]
    opaque = (flags&1)!=0
    alpha = (flags&2)!=0
    count = len(flags)
    w,h = f.size
    result = dict(visible=count,viewport_fraction=count/(w*h),
                  opaque=int(opaque.sum()),alpha=int(alpha.sum()),overlap=int((opaque&alpha).sum()),
                  forward_mean=mean(values[:,FORWARD]),alpha_weight_mean=mean(values[alpha,WEIGHT]),
                  pre_opaque_mean=mean(values[opaque,PRE]),post_opaque_mean=mean(values[opaque,POST]),
                  paired=None)
    if f.paired and opaque.any():
        delta = values[opaque,FRESH]-values[opaque,LIVE]
        result['paired'] = dict(change(delta),live_mean=mean(values[opaque,LIVE]),
                                fresh_mean=mean(values[opaque,FRESH]),
                                overlap_above=int(np.count_nonzero(alpha[opaque]&(np.abs(delta)>THRESHOLD))))
    return result


def compare(old,f):
    # Join by screen coordinate, never by append order. Entering and leaving
    # pixels are reported separately and never compared to a black background.
    match = old.lookup[f.pixels]
    now = np.flatnonzero(match>=0)
    before = match[now]
    a,b = old.values[before],f.values[now]
    n = len(now)
    union = len(f.pixels)+len(old.pixels)-n
    same = old.flags[before]==f.flags[now]
    delta = b[:,FORWARD]-a[:,FORWARD]
    opaque = (old.flags[before]&f.flags[now]&1)!=0
    result = dict(previous=old.info['display'],viewer_frame_step=f.info['frame']-old.info['frame'],
                  view_changed=old.info['view']!=f.info['view'],
                  shared=n,entered=len(f.pixels)-n,left=len(old.pixels)-n,
                  intersection_over_union=n/union if union else None,
                  changed_flags=n-int(same.sum()),forward=change(delta),
                  pre_opaque=change(b[opaque,PRE]-a[opaque,PRE]),
                  post_opaque=change(b[opaque,POST]-a[opaque,POST]),estimated_post_opaque=None,
                  torso_forward=None,torso_pre_opaque=None,torso_post_opaque=None,
                  torso_estimated_post_opaque=None,outside_delta=None)
    if old.info['outside_pixels'] and f.info['outside_pixels']:
        result['outside_delta'] = f.info['outside_mean']-old.info['outside_mean']
    def estimate(mask):
        if not (old.paired and f.paired):
            return None
        def estimated(values):
            return values[mask,POST]+(values[mask,FRESH]-values[mask,LIVE])
        return change(estimated(b)-estimated(a))
    result['estimated_post_opaque'] = estimate(opaque)
    if old.torso is not None and f.torso is not None:
        strip = old.torso[before]&f.torso[now]
        result['torso_forward'] = change(delta[strip])
        both = opaque&strip
        result['torso_pre_opaque'] = change(b[both,PRE]-a[both,PRE])
        result['torso_post_opaque'] = change(b[both,POST]-a[both,POST])
        result['torso_estimated_post_opaque'] = estimate(both)
    return result


def write_maps(output,f,old):
    """Transparent background. Retain the full viewport and flip GL origin once."""
    w,h = f.size
    maps = {}
    def save(name,idx,rgb):
        image = np.zeros((h*w,4),np.uint8)
        image[idx,:3] = rgb
        image[idx,3] = 255
        maps[name] = f"display-{f.info['display']:06d}-{name}.png"
        Image.fromarray(image.reshape(h,w,4)[::-1]).save(output/maps[name])

    def signed(name,idx,values):
        # Cyan for negative, orange for positive. Fixed scale across frames.
        level = np.sqrt(np.minimum(1,np.abs(values)/.25))
        hue = np.where((values>0)[:,None],(255,154,50),(56,208,255))
        save(name,idx,np.rint(level[:,None]*hue).astype(np.uint8))

    palette = np.array([(0,0,0),(65,189,165),(162,138,246),(255,194,71)],np.uint8)
    save('visibility',f.pixels,palette[f.flags])
    if f.torso is not None:
        save('torso-projection',f.pixels[f.torso],palette[f.flags[f.torso]])
    opaque = (f.flags&1)!=0
    for name,key,mask in [('forward',FORWARD,slice(None)),('pre',PRE,opaque),('post',POST,opaque)]:
        levels = np.rint(255*np.sqrt(np.clip(f.values[mask,key],0,1))).astype(np.uint8)
        save(name,f.pixels[mask],levels[:,None])
    if f.paired and opaque.any():
        signed('fresh-minus-live',f.pixels[opaque],f.values[opaque,FRESH]-f.values[opaque,LIVE])
    if old is not None:
        match = old.lookup[f.pixels]
        shared = match>=0
        if shared.any():
            signed('forward-change',f.pixels[shared],
                   f.values[shared,FORWARD]-old.values[match[shared],FORWARD])
    return maps


def pooled(changes):
    """Pool pixel counts, never average per-display percentiles."""
    data = [v for v in changes if v]
    pixels = sum(v['pixels'] for v in data)
    brighter = sum(v['brighter'] for v in data)
    darker = sum(v['darker'] for v in data)
    return dict(paired_displays=len(data),paired_pixels=pixels,brighter=brighter,darker=darker,
                area_fraction=(brighter+darker)/pixels if pixels else None,
                peak_abs=max((v['peak_abs'] for v in data),default=None))


def analyse(path,output):
    path,output = Path(path),Path(output)
    output.mkdir(parents=True,exist_ok=True)
    rows,best,views = [],{},Counter()
    previous = previous_offset = None
    gaps = missing = resets = 0
    with path.open('rb') as stream:
        magic = stream.read(8)
        require(magic==struct.pack('<4sI',b'M1WA',1),'unknown whole-avatar stream')
        digest = sha256(magic)
        while header:=stream.read(HEADER.size):
            offset = stream.tell()-HEADER.size
            f = decode(header,stream,digest)
            row = f.info
            views[row['view']]+=1
            row['whole'] = region(f)
            row['torso'] = region(f,f.torso) if f.torso is not None else None
            row['temporal'] = None
            link = None
            if previous is not None:
                gap = row['display']-previous.info['display']-1
                require(gap>=0,'non-increasing display number')
                gaps += int(gap>0)
                missing += gap
                resets += int(f.size!=previous.size)
                if not gap and f.size==previous.size:
                    row['temporal'] = compare(previous,f)
                    link = previous_offset
            rows.append(row)

            def consider(reason,score):
                if score>0 and (reason not in best or score>best[reason][0]):
                    best[reason] = score,offset,link

            consider('largest_visible_area',row['whole']['visible'])
            for name,zone in [('whole',row['whole']),('back_projection',row['torso'])]:
                if name!='whole' and (zone is None or row['view']!='back'):
                    continue
                pair = zone['paired']
                if pair:
                    consider(name+'_paired_area',pair['brighter']+pair['darker'])
                    consider(name+'_paired_peak',pair['peak_abs'])
                if row['temporal'] and (name=='whole' or not row['temporal']['view_changed']):
                    diff = row['temporal']['forward' if name=='whole' else 'torso_forward']
                    if diff:
                        consider(name+'_forward_change_area',diff['brighter']+diff['darker'])
            previous,previous_offset = f,offset

        def fetch(offset):
            stream.seek(offset)
            return decode(stream.read(HEADER.size),stream)

        examples = []
        for offset in sorted({v[1] for v in best.values()}):
            reasons = {k:v[0] for k,v in best.items() if v[1]==offset}
            old_offset = next(v[2] for v in best.values() if v[1]==offset)
            sample = fetch(offset)
            prior = fetch(old_offset) if old_offset is not None else None
            examples.append(dict(display=sample.info['display'],scores=reasons,
                                 maps=write_maps(output,sample,prior)))

    totals = {k:sum(r[k] for r in rows) for k in ('opaque_draws','alpha_draws','candidate_faces',
              'refreshed_faces','measured_lamps','skipped_lamps','outside_pixels')}
    totals.update({k:sum(r['whole'][k] for r in rows) for k in ('visible','opaque','alpha','overlap')})
    area = sum(r['width']*r['height'] for r in rows)
    totals.update(displays=len(rows),with_avatar=sum(bool(r['whole']['visible']) for r in rows),
                  views=dict(views),gaps=gaps,missing_displays=missing,
                  displays_with_skips=sum(r['skipped_lamps']>0 for r in rows),
                  capped_displays=sum(r['capped']>0 for r in rows),
                  resizes=resets,visible_fraction=totals['visible']/area if area else None,
                  **pooled(r['whole']['paired'] for r in rows))
    totals['no_refresh_control'] = pooled(r['whole']['paired'] for r in rows if not r['refreshed_faces'])
    totals['back_projection'] = pooled(r['torso']['paired'] for r in rows
                                       if r['view']=='back' and r['torso'])
    report = dict(spdx='GPL-3.0-or-later',input_sha256=digest.hexdigest(),totals=totals,
                  threshold=THRESHOLD,examples=examples,
                  maps='Opaque teal, alpha violet, overlap gold. Transparent pixels are outside the map. '
                       'Luminance uses square-root scaling to white at 1. Orange is positive and cyan negative '
                       'with square-root scaling to full colour at 0.25 absolute change.',
                  limits=['Visible area counts the union of opaque and forward alpha footprints once per pixel. '
                          'Forward luminance includes the composited scene within that footprint.',
                          'Paired values are fresh minus live for measured lamps on opaque pixels before forward. '
                          'Overlap includes foreground alpha. No paired shading is inferred for alpha alone.',
                          'Brighter and darker count changes strictly beyond the threshold in linear luminance. '
                          'Current shadow faces may be reused. Skipped lamps leave incomplete coverage. '
                          'Refreshed faces count attempted work before light culling. An unchanged pair does '
                          'not imply that every refreshed face reached an illuminated receiver.',
                          'Temporal changes compare shared screen coordinates on consecutive displays. Motion, '
                          'occlusion and changing lighting can all alter those values. Estimated post adds only '
                          'the paired lamp delta on each display.',
                          'The torso strip extends one shoulder span across the projected pelvis-to-neck axis. '
                          'Back and front use pelvis-relative camera cosine at least 0.5 or at most -0.5. This projection does '
                          'not establish which anatomical surface is visible.',
                          'The outside control averages the changing scene outside the union, clipped to 3.99 '
                          'and quantized in increments of 1/256.'],
                  displays=rows)
    pending = output/'report.json.partial'
    pending.write_text(json.dumps(report,allow_nan=False,separators=(',',':'))+'\n',encoding='utf-8')
    pending.replace(output/'report.json')
    return report


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path',type=Path)
    parser.add_argument('output',type=Path)
    args = parser.parse_args()
    print(json.dumps(analyse(args.path,args.output)['totals'],indent=2))
