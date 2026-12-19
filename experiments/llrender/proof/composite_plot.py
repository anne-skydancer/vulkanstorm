# SPDX-License-Identifier: GPL-3.0-or-later
"""Native-size shadow visibility from the composite GL replay. No image-space blur."""
import argparse
import json
from pathlib import Path
import numpy as np
from matplotlib.backends.backend_agg import FigureCanvasAgg
from matplotlib.figure import Figure
from coverage_plot import BG, INK, LABEL
from replay import require

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'


def chart(folder,view,all_rows):
    columns = range(12,18)
    report = json.loads((EVIDENCE/'composite-avatar.json').read_bytes())['summary']
    legends = [('full','Full geometry'),('body','Body alone')]
    if all_rows:
        legends.append(('shell','Body and fitted volumes'))
    legends.append(('composite','Body and simplified attachments'))
    width,height = 1596,102+len(legends)*300
    fig = Figure(figsize=(width/100,height/100),dpi=100,facecolor=BG)
    FigureCanvasAgg(fig)
    def label(x,y,s,size=12,weight=False):
        fig.text(x/width,1-y/height,s,color=INK if weight else LABEL,weight='bold' if weight else 'normal',
                 size=size,va='center')
    label(16,28,'Avatar shadows    /    Six recorded poses',18,True)
    label(1040,28,'512 × 512 per face     /     8 samples     /     4 bilinear reads')
    checks = []
    for row,(name,heading) in enumerate(legends):
        counts = report[name]['triangles']
        detail = ' – '.join(f'{v:,}' for v in sorted({min(counts),max(counts)}))+' triangles'
        y = 93+300*row
        label(16,y-21,heading,14,True)
        label(1320,y-21,detail,12)
        for i,tick in enumerate(columns):
            with np.load(folder/f'{view}-{tick}.npz') as data:
                rgb = np.rint(20+data[name][::-1,:]*208).astype('u1')
                block = np.repeat(rgb[:,:,None],3,axis=2)
                x = 15+i*262
                fig.figimage(block,x,height-y-256,origin='upper')
                checks.append((x,y,block))
    label(16,height-24,'Each square covers 4 × 4 m. The test lamp stays at a fixed offset. All faces with nonzero base alpha cast opaque shadows in this comparison.')
    fig.canvas.draw()
    canvas = np.asarray(fig.canvas.buffer_rgba())
    require(all(np.array_equal(canvas[y:y+256,x:x+256,:3],img) for x,y,img in checks),
            'resampled silhouette')
    fig.savefig(folder/(view+('-variants.png' if all_rows else '.png')))


def floor(folder):
    w,h = 356,278
    width,height = 3*(w+6)+24,3*(h+6)+122
    fig = Figure(figsize=(width/100,height/100),dpi=100,facecolor=BG)
    FigureCanvasAgg(fig)
    def label(x,y,s,size=12,weight=False):
        fig.text(x/width,1-y/height,s,color=INK if weight else LABEL,weight='bold' if weight else 'normal',
                 size=size,va='center')
    label(16,25,'Additional shadow on the recorded floor',18,True)
    for j,key in enumerate(('Full geometry','Body alone','Body and attachments')):
        label(16+j*(w+6),61,key,13,True)
    for i,tick in enumerate((12,14,16)):
        with np.load(folder/f'floor-{tick}.npz') as data:
            y,x = np.nonzero(data['fixed']-data['full']>.02)
            x0 = int(np.clip((x.max()+x.min()-w)//2,0,data['full'].shape[1]-w))
            y0 = int(np.clip((y.max()+y.min()-h)//2,0,data['full'].shape[0]-h))
            crop = np.s_[y0:y0+h,x0:x0+w]
            for j,name in enumerate(('full','body','composite')):
                loss = data['fixed'][crop]-data[name][crop]
                block = np.repeat(np.rint(228-208*loss).astype('u1')[:,:,None],3,axis=2)
                block[~data['valid'][crop]] = [50,87,127]
                fig.figimage(block[::-1],16+j*(w+6),height-84-i*(h+6)-h,origin='upper')
    label(16,height-24,'One lamp per recording    /    Stationary shadows subtracted    /    Blue marks excluded pixels    /    Native size',11)
    fig.savefig(folder/'floor.png')


def cutouts(folder):
    report = json.loads((EVIDENCE/'composite-cutout.json').read_bytes())
    height,width = 406,1036
    fig = Figure(figsize=(width/100,height/100),dpi=100,facecolor=BG)
    FigureCanvasAgg(fig)
    def label(x,y,s,size=12,weight=False):
        fig.text(x/width,1-y/height,s,color=INK if weight else LABEL,weight='bold' if weight else 'normal',
                 size=size,va='center')
    label(16,26,'Masked attachment    /    One recorded lamp',18,True)
    with np.load(folder/'mask.npz') as data:
        y,x = np.nonzero(data['valid']&(data['solid']<.999))
        x0,y0 = (int(x.max()+x.min())//2-20,int(y.max()+y.min())//2-20)
        crop = np.s_[y0:y0+40,x0:x0+40]
        for i,(name,heading,n) in enumerate([
                ('reference','Original',report['triangles'][0]),
                ('compact','Spatial reduction',report['triangles'][1]),
                ('cards_5000','Preserved surfaces',report['alternatives']['cards_5000'])]):
            left = 16+i*336
            label(left,62,heading,13,True)
            label(left,85,f'{n:,} triangles',11)
            a = np.rint(20+data[name][crop]*208).astype('u1')
            rgb = np.repeat(a[:,:,None],3,axis=2)
            rgb[~data['valid'][crop]] = [50,87,127]
            fig.figimage(np.repeat(np.repeat(rgb[::-1],6,0),6,1),left,60,origin='upper')
            fig.figimage(rgb[::-1],left+254,60,origin='upper')
    label(16,379,'6× nearest-neighbour detail and native size    /    64 × 64 texture sample    /    Blended surfaces excluded',11)
    fig.savefig(folder/'mask.png')


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    folder=parser.parse_args().folder
    for view in ('side','above'):
        for all_rows in (False,True):
            chart(folder,view,all_rows)
    if (folder/'floor-16.npz').exists():
        floor(folder)
    if (folder/'mask.npz').exists():
        cutouts(folder)
