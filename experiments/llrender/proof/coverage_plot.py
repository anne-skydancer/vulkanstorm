# SPDX-License-Identifier: GPL-3.0-or-later
"""Show native GPU coverage, one display pixel per recorded receiver."""
import argparse
from pathlib import Path
import numpy as np
from matplotlib.backends.backend_agg import FigureCanvasAgg
from matplotlib.figure import Figure
from split_plot import densest

BG,INK,LABEL = '#111922','#f6f7fc','#b6cadd'


def chart(folder,figure,centre=False):
    rows = (1,2) if figure else (12,14,16)
    n = len(rows)
    w,h = (500,360) if figure else (208,150)
    gap = 6
    cols = ('s4_r1','s8_r4_gentle','blocked' if centre else 'disk')
    W,H = 3*w+gap*2+32, n*h+gap*(n-1)+140
    fig = Figure(figsize=(W/100,H/100),dpi=100,facecolor=BG)
    FigureCanvasAgg(fig)
    def label(x,y,s,size=11,bold=False):
        fig.text(x/W,1-y/H,s,color=INK if bold else LABEL,weight='bold' if bold else 'normal',
                 size=size,va='center')
    label(16,26,'Point light shadows   /   '+('Articulated figure' if figure else 'Recorded floor'),17,True)
    titles = ('One read   ·   4 samples','Four reads   ·   8 samples',
              'Direct point-light rays' if centre else '64-ray reference')
    for col,name in enumerate(titles):
        label(16+col*(w+gap),65,name,13 if figure else 10,True)
    checks = []
    for row,tick in enumerate(rows):
        name = ('figure-' if figure else 'floor-')+str(tick)
        with np.load(folder/(name+'.npz')) as data:
            crop = np.s_[:,:] if figure else densest(data['edge'])
            valid = data['valid'][crop]
            for col,key in enumerate(cols):
                light = ~data[key][crop] if key=='blocked' else data[key][crop]
                if figure:
                    gray = data['beauty'].copy()
                    gray[valid] *= (.13+.87*light[valid])
                else:
                    gray = light
                rgb = np.repeat(np.rint(gray*255).clip(0,255).astype('u1')[:,:,None],3,axis=2)
                if not figure:
                    rgb[~valid] = [52,109,170]
                x,y = 16+col*(w+gap),88+row*(h+gap)
                fig.figimage(rgb[::-1],x,H-y-h,origin='upper')
                checks.append((x,y,rgb[::-1]))
    reference = 'One ray to the point light per floor pixel' if centre else 'Disk visibility estimated by ray tracing'
    label(16,H-25,'512 × 512 per face    /    Two camera views of the same pose    /    Replayed at native size    /    '+reference
          if figure else '512 × 512 per face   /   Native crops   /   Blue marks excluded pixels',11 if figure else 10)
    fig.canvas.draw()
    canvas = np.asarray(fig.canvas.buffer_rgba())
    for x,y,block in checks:
        if not np.array_equal(canvas[y:y+h,x:x+w,:3],block):
            raise ValueError('non-native crop')
    name = 'figure' if figure else 'floor'
    fig.savefig(folder/(name+('-centre' if centre else '')+'.png'))


def silhouettes(folder,side=False):
    """Same artificial lamp offset across all poses, separate from the census."""
    W,H = 6*262+24,692
    fig = Figure(figsize=(W/100,H/100),dpi=100,facecolor=BG)
    FigureCanvasAgg(fig)
    def label(x,y,s,size=12,bold=False):
        fig.text(x/W,1-y/H,s,color=INK if bold else LABEL,weight='bold' if bold else 'normal',
                 size=size,va='center')
    label(16,26,'Six recorded poses    /    '+('Lower lamp angle' if side else 'Higher lamp angle'),18,True)
    label(16,64,'Full geometry   ·   Original body, clothes and attachments',13,True)
    label(16,365,'Joint-driven shape   ·   Same poses and light, with a generic body and shoes',13,True)
    prefix = 'side' if side else 'pose'
    for i in range(6):
        with np.load(folder/f'{prefix}-{12+i}.npz') as data:
            for j,name in enumerate(('full','person')):
                rgb = np.rint(20+data[name][::-1,:]*208).astype('u1')
                fig.figimage(np.repeat(rgb[:,:,None],3,axis=2),15+i*262,H-86-301*j-256,origin='upper')
    label(16,H-24,'Each square covers 4 × 4 m    /    Eight samples per shadow texel    /    Four reads with softened onset    /    The test lamp stays at a fixed offset from the avatar.')
    fig.savefig(folder/('poses-side.png' if side else 'poses.png'))


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    args = parser.parse_args()
    chart(args.folder,True)
    chart(args.folder,True,centre=True)
    if (args.folder/'floor-16.npz').exists():
        chart(args.folder,False)
    if (args.folder/'pose-17.npz').exists():
        silhouettes(args.folder)
    if (args.folder/'side-17.npz').exists():
        silhouettes(args.folder,True)
