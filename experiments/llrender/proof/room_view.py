# SPDX-License-Identifier: GPL-3.0-or-later
"""Interactive inspection of a local recording or the packaged 60-body control."""
import argparse
from pathlib import Path
import tkinter as tk

import numpy as np
from PIL import Image, ImageTk

import room_bench
from room import load, require
from room_gpu import Renderer
from room_replay import packets, viewpoint

ROOT = Path(__file__).resolve().parents[3]
BG, BAR, FG, DIM, ACCENT = '#11171e','#1a222d','#f2f5f8','#adb9c8','#6ed9ba'


def latest():
    home = ROOT/'reports/llrender/observations'
    return next((p for p in sorted(home.glob('*-room'),reverse=True)
                 if (p/'replay/replay.json').is_file()),None)


class View:
    def __init__(self,window,gpu,folder):
        self.window,self.gpu = window,gpu
        self.selection = None
        self.steps = []
        self.pending = False
        self.running = False
        self.task = None
        self.illuminate = True
        self.yaw = self.pitch = 0.
        self.offset = np.zeros(3)
        self.index = 0
        self.anchor = None
        self.framebuffer = None
        if folder:
            self.steps = [p for p in packets(folder) if self.world(p)]
            require(self.steps,'no world snapshots in this recording')
            self.pivot = 4.
            title = folder.name
        else:
            parts,self.lamps,self.pose = room_bench.series()
            gpu.prepare(parts)
            self.steps = list(range(60))
            self.pivot = 14.
            title = '60 avatars   /   synthetic control'
        window.title('Vulkanstorm   |   Room replay')
        window.configure(bg=BG)
        window.resizable(False,False)
        self.top = tk.Frame(window,bg=BG)
        self.top.pack(fill='x',padx=16,pady=10)
        self.label(self.top,'ROOM REPLAY',ACCENT,12).pack(side='left')
        self.label(self.top,title,DIM).pack(side='left',padx=18)
        self.switch = self.button(self.top,'Point lights on',self.light)
        self.switch.pack(side='right')
        self.button(self.top,'Reset view',self.reset).pack(side='right',padx=8)
        self.canvas = tk.Canvas(window,width=gpu.width,height=gpu.height,highlightthickness=0,bg=BAR)
        self.canvas.pack()
        self.image = self.canvas.create_image(0,0,anchor='nw')
        self.note = self.canvas.create_text(16,16,text='',anchor='nw',font=('Consolas',11),fill='white')
        self.bottom = tk.Frame(window,bg=BG)
        self.bottom.pack(fill='x',padx=16,pady=(12,5))
        self.play = self.button(self.bottom,'Play',self.toggle)
        self.play.pack(side='left')
        self.button(self.bottom,'‹',lambda:self.step(-1)).pack(side='left',padx=(8,2))
        self.button(self.bottom,'›',lambda:self.step(1)).pack(side='left')
        self.position = self.label(self.bottom,'',FG)
        self.position.pack(side='right',padx=(12,0))
        self.timeline = tk.Canvas(self.bottom,bg=BG,height=22,highlightthickness=0)
        self.timeline.pack(side='left',fill='x',expand=True,padx=(12,0))
        self.timeline.bind('<Button-1>',self.seek)
        self.timeline.bind('<B1-Motion>',self.seek)
        self.timeline.bind('<Configure>',self.indicator)
        self.canvas.bind('<Button-1>',lambda e:setattr(self,'anchor',(e.x,e.y)))
        self.canvas.bind('<B1-Motion>',self.drag)
        self.canvas.bind('<MouseWheel>',lambda e:self.move(0,e.delta/600))
        window.bind('<Key>',self.key)
        self.label(window,'Drag to orbit     Wheel to move     W A S D to travel     Q E for height     '
                   'Space to play     ← → to step     L for lights     R to reset',DIM,9).pack(pady=(4,13))
        self.request()

    @staticmethod
    def world(path):
        with path.open('rb') as handle:
            return handle.read(16)[12:16]==b'\1\0\0\0'

    @staticmethod
    def label(parent,text,color,size=10):
        return tk.Label(parent,bg=BG,fg=color,text=text,font=('Segoe UI',size,'bold' if size==12 else 'normal'))

    @staticmethod
    def button(parent,text,command):
        return tk.Button(parent,bg=BAR,fg=FG,activebackground=ACCENT,activeforeground=BG,
                         text=text,font=('Segoe UI',10),relief='flat',bd=0,padx=12,pady=4,
                         cursor='hand2',takefocus=False,command=command)

    def indicator(self,_=None):
        bar = self.timeline
        bar.delete('all')
        width = max(1,bar.winfo_width()-16)
        x = 8+width*self.index/max(1,len(self.steps)-1)
        bar.create_line(8,11,width+8,11,fill='#435367',width=3)
        bar.create_line(8,11,x,11,fill=ACCENT,width=3)
        bar.create_oval(x-5,6,x+5,16,fill=ACCENT,outline='')

    def request(self):
        if not self.pending:
            self.pending = True
            self.window.after_idle(self.refresh)

    def refresh(self):
        self.pending = False
        value = self.steps[self.index]
        self.indicator()
        self.position.config(text=f'{self.index+1} / {len(self.steps)}')
        if self.selection!=self.index:
            if isinstance(value,Path):
                snap = load(value)
                if not snap.parts or snap.camera is None:
                    self.canvas.itemconfig(self.image,image='')
                    self.canvas.itemconfig(self.note,text='Snapshot lacks a camera or surfaces')
                    self.selection = None
                    return
                self.lamps,self.camera = snap.lights,snap.camera
                summary = snap.summary()
                self.status = f"Sample {snap.scene.tick}    {summary['unknown_casters']} unknown bounds"
                self.gpu.prepare(snap.parts,share=True)
            else:
                self.camera = room_bench.camera(0)
                self.status = 'Local mesh test'
                self.gpu.repose(*self.pose(value))
            self.selection = self.index
        camera = viewpoint(self.camera,self.offset,self.yaw,self.pitch,self.pivot)
        image,_,stats = self.gpu.replay(camera,self.lamps if self.illuminate else [])
        self.framebuffer = ImageTk.PhotoImage(Image.fromarray(image))
        self.canvas.itemconfig(self.image,image=self.framebuffer)
        self.canvas.itemconfig(self.note,text=f"{self.status}    {stats['triangles']:,} triangles    "
                              f"{stats['lights']} points    {stats['missing_texture_parts']} missing textures")

    def toggle(self):
        self.running = not self.running
        self.play.config(text='Pause' if self.running else 'Play')
        if self.running:
            self.advance()
        elif self.task is not None:
            self.window.after_cancel(self.task)
            self.task = None

    def advance(self):
        self.step(1)
        self.task = self.window.after(800 if isinstance(self.steps[0],Path) else 55,self.advance)

    def step(self,delta):
        self.index = (self.index+delta)%len(self.steps)
        self.request()

    def seek(self,event):
        x = (event.x-8)/max(1,self.timeline.winfo_width()-16)
        self.index = round(min(1.,max(0.,x))*(len(self.steps)-1))
        self.request()

    def drag(self,event):
        if self.anchor is not None:
            self.yaw += .23*(event.x-self.anchor[0])
            self.pitch = min(85.,max(-85.,self.pitch+.23*(event.y-self.anchor[1])))
            self.request()
        self.anchor = (event.x,event.y)

    def move(self,axis,distance):
        self.offset[axis] += distance
        self.request()

    def light(self):
        self.illuminate = not self.illuminate
        self.switch.config(text='Point lights on' if self.illuminate else 'Point lights off')
        self.request()

    def reset(self):
        self.yaw = self.pitch = 0.
        self.offset.fill(0)
        self.request()

    def key(self,event):
        key = event.keysym.lower()
        if key in ('left','right'):
            self.step(1 if key=='right' else -1)
        elif key in ('w','s','a','d','q','e'):
            self.move('wsadqe'.index(key)//2,.25 if key in 'wae' else -.25)
        elif key in ('space','l','r','escape'):
            {'space':self.toggle,'l':self.light,'r':self.reset,'escape':self.window.destroy}[key]()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path,nargs='?')
    parser.add_argument('--demo',action='store_true')
    parser.add_argument('--check-only',action='store_true')
    args = parser.parse_args()
    folder = None if args.demo else (args.folder or latest())
    root = tk.Tk()
    if args.check_only:
        root.withdraw()
    with Renderer(1088,612) as gpu:
        view = View(root,gpu,folder)
        if args.check_only:
            root.update()
            first = view.framebuffer
            require(first is not None,'no image')
            view.move(0,.1)
            view.light()
            view.step(1)
            root.update()
            require(view.framebuffer is not first and not view.illuminate,'no update')
            view.toggle()
            root.update()
            view.toggle()
            view.reset()
            root.update()
            require(not view.running and not view.offset.any(),'transport')
            root.destroy()
            print('PASS. Interactive replay controls.')
        else:
            root.mainloop()


if __name__=='__main__':
    main()
