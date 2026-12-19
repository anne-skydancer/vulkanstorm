# SPDX-License-Identifier: GPL-3.0-or-later
"""Plot the densest reference edges from the three pressure trials locally."""
from pathlib import Path
import numpy as np
from matplotlib import pyplot as plt
import argparse
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('folder',type=Path)
base=parser.parse_args().folder
fig,axes=plt.subplots(3,4,figsize=(14,9.3),dpi=110,facecolor='#111925')
fig.subplots_adjust(left=.028,right=.972,top=.835,bottom=.092,wspace=.028,hspace=.065)
fig.text(.03,.94,'Point-light shadows  /  Monarch’s floor',fontsize=22,weight=700,color='#ffffff')
fig.text(.03,.899,'Three recorded camera poses    •    One light per row    •    Identical receivers across each row',fontsize=12,color='#c1d0df')
for ax,title in zip(axes[0],['Viewer filter  ·  64 tile','128 native root','1,024 virtual face','64-ray disk reference']):
    ax.set_title(title,fontsize=12,color='#eff6fa',loc='left',pad=10)
for row,key in zip(axes,('12-7','14-1','16-5')):
    z=np.load(base/'point-virtual'/(key+'.npz'))
    old=np.load(base/'point-quality'/(key+'.npz'))
    if not np.array_equal(old['valid'],z['valid']):
        raise ValueError('different receiver masks')
    h,r=190,240
    rows,cols=z['edge'].shape
    grid=((i,j) for i in range(0,rows-h+1,10) for j in range(0,cols-r+1,10))
    y,x=max(grid,key=lambda a:z['edge'][a[0]:a[0]+h,a[1]:a[1]+r].sum())
    for ax,v in zip(row,[old['draw_64']/255,z['root'][...,1],z['sparse'][...,1],z['disk']]):
        ax.set_axis_off()
        col=np.array([.055,.073,.091])[None,None,:]+np.array([.84,.85,.85])[None,None,:]*np.clip(v[...,None],0,1)
        col[~z['valid']]=[.18,.27,.39]
        ax.imshow(col[y:y+h,x:x+r],origin='lower',interpolation='nearest',aspect='auto')
fig.text(.03,.048,'Black is blocked. White is lit. Blue marks excluded pixels. Crops maximize reference edge coverage.',color='#c1d0df',fontsize=11)
fig.savefig(base/'point-virtual'/'visibility.png')
