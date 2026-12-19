# SPDX-License-Identifier: GPL-3.0-or-later
"""Plot measured visibility from the private maps written by split_floor.py --private."""
import argparse
import json
from pathlib import Path

from matplotlib import colormaps
from matplotlib.backends.backend_agg import FigureCanvasAgg
from matplotlib.figure import Figure
from matplotlib.patches import Rectangle
import numpy as np

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'/'split-floor.json'
COLUMNS = [('cubic', 'Paired cubic', 'One depth for all samples'),
           ('planeLinear', 'Linear on the floor plane', 'Depth follows the floor'),
           ('planeCubic', 'Cubic on the floor plane', 'Depth follows the floor'),
           ('disk', '64-ray disk reference', 'Visibility from ray tests')]
WIDTH, HEIGHT = 208, 150
BLUE = '#346daa'


def densest(edge):
    """Count edge pixels in every possible crop, breaking ties by lower y, then lower x."""
    if edge.ndim != 2 or edge.shape[0] < HEIGHT or edge.shape[1] < WIDTH or not edge.any():
        raise ValueError('missing or undersized edge mask')
    area = np.pad(edge, ((1, 0), (1, 0))).cumsum(0, dtype=np.int64).cumsum(1)
    h, w = HEIGHT, WIDTH
    counts = area[h:, w:] + area[:-h, :-w] - area[h:, :-w] - area[:-h, w:]
    y, x = np.unravel_index(counts.argmax(), counts.shape)
    return np.s_[y:y+h, x:x+w]


def select(folder):
    scenes = json.loads(EVIDENCE.read_bytes())['scenes']
    if len(scenes) != 3:
        raise ValueError('expected three recorded views')
    for tick in sorted(scenes, key=int):
        scene = scenes[tick]
        best, count, pairs, edges = None, 0, 0, 0
        # A tie selects the lower lamp index. Only the reference edge mask
        # determines the crop, independently of all four plotted methods.
        for lamp in range(scene['lamps']):
            path = folder/f'{tick}-{lamp}.npz'
            with np.load(path) as data:
                valid, edge = data['valid'], data['edge']
                if valid.dtype != bool or edge.dtype != bool or valid.shape != edge.shape or (edge & ~valid).any():
                    raise ValueError('invalid receiver mask')
                pixels = int(edge.sum())
                pairs += int(valid.sum())
                edges += pixels
                if pixels > count:
                    best, count = path, pixels
        if not best or (pairs, edges) != (scene['pairs'], scene['edge']):
            raise ValueError('maps do not match split-floor evidence')
        yield best


def plot(folder,scale):
    # Keep both the native and enlarged crops aligned to output pixels.
    native = scale==1
    width, height, dpi = (964,680,100) if native else (1840,1200,100)
    fig = Figure(figsize=(width/dpi, height/dpi), dpi=dpi, facecolor='#121c29')
    FigureCanvasAgg(fig)
    left, top, gap = (76,134,12) if native else (108,192,12)
    w,h = WIDTH*scale, HEIGHT*scale
    checks = []
    light, muted = '#f6f9fc', '#becddd'
    visibility = colormaps['gray'].with_extremes(bad=BLUE)

    def label(x, y, text, size, color=light, weight='normal'):
        fig.text(x/width, 1-y/height, text, va='center', color=color, size=size, weight=weight)

    if native:
        label(22, 30, 'Point light shadows at native replay size', 18, weight='bold')
        label(22, 60, 'One output pixel per sample from the 1,024 × 640 replay. Each row uses the same floor pixels and light.', 11, muted)
    else:
        label(32, 46, 'Point light shadows on the floor', 24, weight='bold')
        label(32, 88, 'Magnified visibility tests on recovered opaque floor geometry only. '
                      'Each row shows one recorded view and one light.', 14, muted)
    for col, (_, title, detail) in enumerate(COLUMNS):
        x = left + col*(w+gap)
        label(x, top-47 if native else 135, title, 10 if native else 15, weight='bold')
        label(x, top-23 if native else 165, detail, 9 if native else 12, muted)

    for row, path in enumerate(select(folder)):
        y = top + row*(h+gap)
        label(10 if native else 22, y+h/2, f'View {row+1}', 10 if native else 12, weight='bold')
        with np.load(path) as data:
            crop = densest(data['edge'])
            mask = data['valid']
            valid = mask[crop]
            for col, (key, _, _) in enumerate(COLUMNS):
                field = data[key]
                if field.shape != mask.shape:
                    raise ValueError('visibility field and receiver mask differ')
                values = field[crop][valid]
                if not np.all((values >= 0) & (values <= 1)):
                    raise ValueError('invalid visibility field')
                x = left + col*(w+gap)
                colors = visibility(np.ma.array(field[crop],mask=~valid)[::-1],bytes=True)
                block = colors.repeat(scale,axis=0).repeat(scale,axis=1)
                fig.figimage(block,x,height-y-h,origin='upper')
                checks.append((x,y,block))

    for x, color, name in [(32, 'black', 'Blocked'), (183, 'white', 'Lit'), (269, BLUE, 'Excluded')]:
        fig.add_artist(Rectangle((x/width, 35/height), 20/width, 20/height, transform=fig.transFigure,
                                 facecolor=color, edgecolor=muted, linewidth=.8))
        label(x+30, height-45, name, 12)
    if native:
        label(457, height-45, 'Opaque floor only   •   Densest reference edges per view', 10, muted)
    else:
        label(457, height-45, '2× magnification   •   Lower-left origin   •   Each row uses the light and '
                               'crop with the most reference shadow edge pixels.', 12, muted)
    fig.canvas.draw()
    pixels = np.asarray(fig.canvas.buffer_rgba())
    for x,y,block in checks:
        if not np.array_equal(pixels[y:y+h,x:x+w],block):
            raise ValueError('output differs from exact integer pixel replication')
    fig.savefig(folder/('native.png' if native else 'edges.png'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path, help='directory containing the split-floor .npz maps')
    base = parser.parse_args().folder
    for scale in (1,2):
        plot(base,scale)
