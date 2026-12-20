# SPDX-License-Identifier: GPL-3.0-or-later
"""Distinguish filtering of glass from filtering a blended painting behind it."""
import argparse
import json
import re
from unittest.mock import patch

import numpy as np

import glass_texture as glass

BG = (.18, .18, .18, 0.)
STILL, PAN, STOP = 24, 12, 32
TEST = glass.TEST


class Fixture:
    """Use only the current path of the existing pan harness."""
    def __str__(self):
        return str(TEST)

    def read_text(self, **kw):
        source = TEST.read_text(**kw)
        # Skip the unrelated historical shader programs and their Git loads.
        source, n = re.subn(r'# The before: the shaders of OLD_REF.*?# per pixel, the samples',
                            'VARIANT_OLD={}\n# per pixel, the samples', source, flags=re.S)
        if n != 1:
            raise ValueError('historical fixture changed')
        source, n = re.subn(r'^pan_variant_old=program\(.*$', 'pan_variant_old=pan_variant',
                            source, flags=re.M)
        if n != 1:
            raise ValueError('pan program changed')
        line = 'float t = 0.55 + 0.45 * sin(6.2831853 * dot(obj, tdir) / period + phase);'
        if source.count(line) != 1:
            raise ValueError('texture fixture changed')
        return source.replace(line, '''float t = period < 0.0 ? 1.0 :
            .45 + (obj.y < 16.0 ? .34 : .015) * sin(6.2831853 * obj.x / period + .3);''')


def setup():
    with patch.object(glass, 'TEST', Fixture()):
        ns = glass.harness()
    # Keep the real colour correction and target rounding. Bypass only
    # the final two-radius spatial filter in the diagnostic twin.
    source = ns['viewer']('alphaStochasticCompositeF.glsl')
    line = 'vec3 r = st_half(st_smoothed(px));'
    if source.count(line) != 1:
        raise ValueError('composite changed')
    unsmoothed = source.replace(line, 'float k; vec3 r = st_half(st_drawn(px,k).rgb);')
    ns['no_smooth'] = ns['program']([(0x8B31, ns['screen_vertex']), (0x8B30, unsmoothed),
                                    (0x8B30, ns['viewer']('stochasticResolveUtilF.glsl'))])
    ns['regular'] = ns['composite']
    ns['paint_scene'] = None
    clear = ns['clear']

    def prefill(bits):
        clear(bits)
        if bits == 0x4000 and ns['paint_scene'] is not None:
            # The opaque painting is physically in the RGBA16F destination
            # before compositing. No painting colour enters the history.
            z, a, rgb, seed, glow, geo = ns['paint_scene']
            ns['disable'](ns['BLEND'])
            ns['disable'](ns['DEPTH_TEST'])
            ns['pan_layer'](ns['pan_shade'], z, a, rgb, slope=geo)
    ns['clear'] = prefill
    return ns


def scene(ns, opacity, count):
    def layer(z, a, rgb, period, seed):
        return ns['L'](z, a, rgb, seed=seed, slope=dict(kind=0, period=period, tdir=(1.,0.), phase=0.))
    paint = layer(.6, 1. if opacity is None else opacity, (1.,.85,.7), 3., 77)
    panes = [layer(.3, .23, (.85,.9,1.), -1., 5), layer(.45, .17, (.2,.25,.3), -1., 6)][:count]
    ns['set_opaque'](.8 if opacity is None else 1.)
    histories = dict(current=ns['new_temporal'](), before_smooth=ns['new_temporal'](), raw=None)
    images = {k: [] for k in ('sorted', *histories)}
    for frame in range(1, STILL+PAN+STOP+1):
        moving = STILL < frame <= STILL+PAN
        ns['TEMPORAL_FRAME'][0] = frame
        ns['PAN'][0] = (.5*min(PAN, max(0, frame-STILL)), 0.)
        images['sorted'].append(ns['sorted_reference'](panes+[paint], BG))
        ns['paint_scene'] = paint if opacity is None else None
        for mode, history in histories.items():
            if history is not None:
                history['reproj'] = ns['pan_reproj']((.5 if moving else 0., 0.))
            ns['composite'] = ns['no_smooth'] if mode == 'before_smooth' else ns['regular']
            ns['stochastic'](panes if opacity is None else panes+[paint], 8, 8,
                             scene_rgba=BG, temporal=history, readback=False)
            data = np.empty((ns['H'], ns['W'], 4), dtype='f4')
            ns['readbuffer'](ns['COLOR0'])
            ns['readpixels'](0, 0, ns['W'], ns['H'], ns['RGBA'], ns['FLOAT'], data.ctypes.data)
            images[mode].append(data)
        ns['paint_scene'] = None
    if ns['geterror']() != 0:
        raise AssertionError('GL error')
    report = {}
    for name, rows in (('strong', slice(3, 13)), ('subtle', slice(19, 29))):
        clips = {k: np.stack(v)[:, rows, 22:106, :3].astype('f8') for k, v in images.items()}
        ref = clips.pop('sorted')
        if not np.isfinite(ref).all() or np.any(np.diff(ref[-STOP:], axis=0)):
            raise AssertionError('sorted reference changed after stopping')
        pattern = ref-ref.mean(axis=(1, 2), keepdims=True)
        report[name] = {}
        for mode, data in clips.items():
            gain = np.mean(data*pattern, axis=(1,2,3))/np.mean(pattern**2, axis=(1,2,3))
            end = STILL+PAN
            report[name][mode] = dict(
                still_gain=float(gain[STILL-8:STILL].mean()),
                pan_gain=float(gain[end-4:end].mean()),
                stopped_gains=[float(gain[end+i-1]) for i in (1, 4, 8, 16, 32)],
                final=glass.metrics(data[-8:], ref[-8:]))
    return report


def evaluate():
    ns = setup()
    rows = {}
    for key, opacity in [('opaque', None), ('blend_1', 1.), ('blend_098', .98)]:
        for count in range(3):
            name = key+'_'+str(count)
            row = rows[name] = scene(ns, opacity, count)
            for band, profile in row.items():
                now = profile['current']
                print(name, band, 'still/pan/stop1/stop32/step',
                      *(round(v, 6) for v in (now['still_gain'], now['pan_gain'],
                        now['stopped_gains'][0], now['stopped_gains'][-1], now['final']['step_rms'])),
                      'before smooth/raw', *(round(profile[k]['final']['contrast_gain'], 6)
                                             for k in ('before_smooth', 'raw')))
                if (opacity is None or count == 0) and abs(now['final']['contrast_gain']-1.) > .02:
                    raise AssertionError(name+' control texture loss')
    return dict(spdx='GPL-3.0-or-later', gl=ns['get_string'](0x1F02).decode(), size=[128, 32],
                still=STILL, pan=PAN, stop=STOP, stopped_frames=[1, 4, 8, 16, 32],
                scope='Static geometry. Half-pixel camera pan with exact reprojection. Sorted RGBA32F '
                      'at the same position. Three-pixel stripes, amplitude 0.34 and 0.015. '
                      'Opaque destination or blended opacity 1 or 0.98. Suffix counts uniform panes '
                      'with opacity 0.23 then 0.17. Gain 1 reproduces the sorted pattern. '
                      'Before smooth bypasses only spatial smoothing. Raw disables temporal and '
                      'spatial filtering. Final measures last 8 stopped frames in linear RGB.',
                results=rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    result = evaluate()
    if args.record:
        (glass.HERE.parent/'evidence/glass-painting.json').write_bytes(
            (json.dumps(result, indent=2, allow_nan=False)+'\n').encode('ascii'))
