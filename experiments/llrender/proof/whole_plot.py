# SPDX-License-Identifier: GPL-3.0-or-later
"""Opt-in numerical comparison for a private M1WA session. Reads no images."""
import argparse
from functools import lru_cache
from hashlib import sha256
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from replay import require
from tilt import trace
from whole_report import HEADER, POST, FRESH, LIVE, THRESHOLD, decode, region

INK, MUTED, GRID = '#f0f3f5','#aebdcc','#344452'
ACTUAL, FRESH_COLOUR = '#ebb77c','#58d6c6'
PANEL = (22,34,46)


@lru_cache(maxsize=32)
def font(size,bold):
    for family in (('segoeuib.ttf','DejaVuSans-Bold.ttf') if bold else ('segoeui.ttf','DejaVuSans.ttf')):
        try:
            return ImageFont.truetype(family,size)
        except OSError:
            pass
    raise RuntimeError('Segoe UI or DejaVu Sans required')


def load(folder):
    report = json.loads((folder/'whole/report.json').read_bytes())
    require(report['threshold']==THRESHOLD,'unexpected luma threshold')
    rows = {r['display']:r for r in report['displays']}
    candidates = [r for r in rows.values() if r['view']=='back' and r['whole']['paired']]
    require(candidates,'no paired opaque rear views')
    def area(row):
        pair = row['whole']['paired']
        # A perfect comparison still needs a representative full silhouette.
        return pair['brighter']+pair['darker'],pair['pixels']
    ranked = sorted(candidates,key=area,reverse=True)
    maximum = area(ranked[0])[0]
    clocks = {i:f['elapsed_ms'] for i,f in enumerate(
        trace((folder/'packets/angles.bin').read_bytes()),1)}
    require(rows.keys()<=clocks.keys(),'unpaired clock')
    # Bind the selected record to this report. Seek using the variable count
    # without decoding other displays a second time.
    with (folder/'packets/whole.bin').open('rb') as stream:
        digest = sha256()
        while chunk:=stream.read(8<<20):
            digest.update(chunk)
        require(digest.hexdigest()==report['input_sha256'],'different whole-avatar capture')
        stream.seek(8)
        offsets = {}
        while header:=stream.read(HEADER.size):
            d,_,_,_,n = HEADER.unpack(header)[:5]
            offsets[d]=stream.tell()-HEADER.size
            stream.seek(16*n,1)
        # Among equal changes prefer an unclipped silhouette. This only
        # selects an illustration and cannot remove a measured display.
        fallback = None
        for best in ranked:
            if area(best)[0]!=maximum:
                break
            d=best['display']
            stream.seek(offsets[d])
            f = decode(stream.read(HEADER.size),stream)
            require(region(f)==best['whole'],'raw pixels and summary disagree')
            w,h = f.size
            p=f.pixels
            if fallback is None:
                fallback=d,f
            if p.min()>=w and p.max()<(h-1)*w and (p%w).min()>0 and (p%w).max()<w-1:
                return rows,clocks,d,f
        if fallback:
            return rows,clocks,*fallback
    raise ValueError('missing selected display')


def colour(v,signed=False):
    # Fixed transfer functions across both estimates and every session.
    if signed:
        hue = np.where((v<0)[...,None],(72,194,249),(255,167,71))
        value = np.sqrt(np.clip(np.abs(v)/.25,0,1))
    else:
        hue = np.array([255,255,255])
        value = np.sqrt(np.clip(v/.40,0,1))
    return np.rint(value[...,None]*hue).astype(np.uint8)


def plot(folder):
    folder = Path(folder)
    rows,clocks,d,f = load(folder)
    r = rows[d]
    mask = (f.flags&1)!=0
    w,h = f.size
    x,y = f.pixels[mask]%w,h-1-f.pixels[mask]//w
    touched = min(x.min(),w-1-x.max(),y.min(),h-1-y.max())==0
    x,y = x-x.min(),y-y.min()
    width,height = int(x.max())+1,int(y.max())+1
    actual = f.values[mask,POST]
    delta = f.values[mask,FRESH]-f.values[mask,LIVE]
    amended = actual+delta
    pair = r['whole']['paired']
    n = pair['brighter']+pair['darker']
    # Build maps directly from scalar observations. Preserve one sample
    # per plotted pixel, expanding the canvas when a larger view is used.
    col = max(340,width+48)
    edge = 32+3*col
    bottom = 225+max(960,height)
    canvas = np.zeros((bottom+180,edge+600,3),np.uint8)
    canvas[:] = (12,22,32)
    for i,channel in enumerate((actual,amended,delta)):
        left = 32+i*col
        canvas[147:bottom+15,left:left+col-14] = PANEL
        canvas[225+y,left+(col-14-width)//2+x] = colour(channel,i==2)
    for i,signed in enumerate((False,True)):
        left = 54 if not i else 54+2*col
        length = 2*col-60 if not i else col-60
        gradient = np.linspace(-.25,.25,length) if signed else np.linspace(0,.40,length)
        canvas[bottom+37:bottom+52,left:left+length] = colour(gradient,signed)
    image = Image.fromarray(canvas)
    draw = ImageDraw.Draw(image)
    def text(x,y,value,size=22,colour=INK,bold=False,anchor='lt'):
        draw.text((x,y),value,font=font(size,bold),fill=colour,anchor=anchor)

    scheduled = (folder/'packets/schedule.csv').exists()
    labels = (('Scheduled','Dense estimate','Dense minus live') if scheduled else
              ('Measured','Fresh estimate','Fresh minus live'))
    heading = ('Avatar lighting with scheduled and dense shadows' if scheduled else
               'Avatar lighting with cached and refreshed shadows')
    text(32,23,heading,42,bold=True)
    text(34,93,f'Rear view    /    Display {d:,}    /    {clocks[d]/1000:.3f} s from first cull    /    '
         f'{len(x):,} opaque pixels    /    {r["measured_lamps"]} lamps compared    /    {r["skipped_lamps"]} skipped',23,MUTED)
    for i,title in enumerate(labels):
        text(32+i*col+(col-14)//2,172,title,27,INK,True,'mt')
    for x0,x1,labels in ((54,2*col-6,('0','0.20','0.40')),(54+2*col,3*col-6,('−0.25','0','+0.25'))):
        for xpos,label,anchor in zip((x0,(x0+x1)//2,x1),labels,('lt','mt','rt')):
            text(xpos,bottom+60,label,19,MUTED,anchor=anchor)

    start = edge+26
    text(start,155,f'{n/len(x):.1%}',62,FRESH_COLOUR,True)
    text(start,238,'of visible opaque pixels change by > 0.01',23,bold=True)
    text(start,284,f'{pair["brighter"]:,} brighter',25,'#ffa747',True)
    text(start+266,284,f'{pair["darker"]:,} darker',25,'#61c4f9',True)
    text(start,342,'Mean linear luminance over time',28,bold=True)
    for xpos,c,label in ((start,ACTUAL,labels[0]),(start+230,FRESH_COLOUR,labels[1])):
        draw.line((xpos,406,xpos+34,406),fill=c,width=4)
        text(xpos+46,406,label,21,c,anchor='lm')

    series = {}
    for key in ('whole','torso'):
        values = []
        for index,row in rows.items():
            sec = (clocks[index]-clocks[d])/1000
            zone = row[key]
            if -.5<=sec<=1 and row['view']=='back' and zone and zone['paired']:
                base = zone['post_opaque_mean']
                values.append((index,sec,base,base+zone['paired']['mean']))
        series[key] = values
    limit = max(.12,math.ceil(max(max(v[2:]) for values in series.values() for v in values)*50)/50)
    for i,key in enumerate(('whole','torso')):
        y0 = 490+362*i
        x0,x1 = start+58,start+503
        title = 'All visible opaque pixels' if not i else 'Projected torso in rear view'
        text(start,y0-44,title,24,INK,True)
        def xy(seconds,luma):
            return x0+round((seconds+.5)*(x1-x0)/1.5),y0+round(207*(1-luma/limit))
        for level in (0,limit/2,limit):
            yy = xy(0,level)[1]
            draw.line((x0,yy,x1,yy),fill=GRID,width=2)
            text(x0-10,yy,f'{level:.2f}',18,MUTED,anchor='rm')
        for tick in (-.5,0,.5,1.):
            xx = xy(tick,0)[0]
            if tick==0:
                draw.line((xx,y0,xx,y0+207),fill='#899dad',width=2)
            text(xx,y0+219,f'{tick:g}',18,MUTED,anchor='mt')
        for k,c in ((2,ACTUAL),(3,FRESH_COLOUR)):
            previous = None
            for item in series[key]:
                a,b = xy(item[1],item[k])
                if previous and item[0]==previous[0]+1:
                    draw.line((*xy(previous[1],previous[k]),a,b),fill=c,width=3)
                radius = 6 if item[0]==d else 3
                draw.ellipse((a-radius,b-radius,a+radius,b+radius),fill=c)
                previous = item
        text((x0+x1)//2,y0+254,'Seconds relative to selected display',18,MUTED,anchor='mt')
    text(start,bottom-32,'The visible mask can change between displays.',19,MUTED)
    if touched:
        text(start,bottom+10,'The silhouette reaches the viewport edge.',19,MUTED)
    text(32,bottom+103,'Measured after local lighting and before forward alpha. The estimate adds the same-pose lamp difference to each measured pixel.',21)
    text(32,bottom+139,'Fixed square-root display scales clip at the labelled limits. Counts use linear values. The torso projection cannot identify an exact back surface.',20,MUTED)
    path = folder/'whole/lighting.png'
    image.save(path)
    with Image.open(path) as check:
        check.verify()
    return path


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    print(plot(parser.parse_args().folder))
