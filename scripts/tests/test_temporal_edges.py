# SPDX-License-Identifier: GPL-3.0-or-later
"""Renderer-free checks for missing stochastic samples and checkerboard sky edges."""
from pathlib import Path
import re
import struct
import unittest


def shader(name):
    root = Path(__file__).resolve().parents[2] / 'indra/newview/app_settings/shaders/class1/deferred'
    text = (root / (name + 'F.glsl')).read_text(encoding='utf-8')
    return ''.join(re.sub(r'//[^\n]*|/\*.*?\*/', '', text, flags=re.S).split())


def half(value):
    return struct.unpack('e', struct.pack('e', value))[0]


class TemporalEdges(unittest.TestCase):
    def test_depth_interval_survives_storage(self):
        current = shader('alphaStochasticCurrent')
        resolve = shader('alphaStochasticResolve')
        self.assertIn('if(d<opaque-1e-5){z_far=max(z_far,d);}', current)
        self.assertIn('floatfar_inv=z_near<opaque-1e-5?1.0-z_far:0.0;', current)
        self.assertIn('total,1.0-z_near,far_inv)', current)
        self.assertIn('returnaux.a>0.0&&aux.a<=aux.b&&aux.b<=1.0;', resolve)
        self.assertIn('cur.a<=0.0||!st_has_depth(aux)', resolve)
        self.assertIn('if(c.a>0.0&&st_has_depth(neighbour)){far_min=min(far_min,neighbour.a);}', resolve)
        # A pane can win zero of eight samples over a wall or the sky. Conversely
        # a real winner at depth zero (or just below the cutoff) must survive RGBA16F.
        for opaque in (0.25, 0.9375, 1.0):
            for samples in ([], [0.0], [opaque - 1e-5], [opaque - 1.01e-5], [0.0, opaque / 2]):
                depths = samples + [opaque] * (8 - len(samples))
                winners = [d for d in depths if d < opaque - 1e-5]
                near = min(depths)
                far = max(winners, default=0.0)
                inv_far = half(1.0 - far if near < opaque - 1e-5 else 0.0)
                self.assertEqual(0.0 < inv_far <= half(1.0 - near) <= 1.0, bool(winners))

    def test_gathers_cover_composite(self):
        # The composite is separable. Each full pixel with positive bilinear
        # weight must be tested both for its half pixel and for that pixel's
        # entire 2x2 checker tile, independently of the current phase.
        for shader_name, index, stride in (('cloudsVolRecon', 'hp', 2), ('cloudsVolTrace', 'id', 4)):
            text = shader(shader_name)
            self.assertIn(f'ivec2base=ivec2({index})*{stride};', text)
            self.assertIn('base-=ivec2(greaterThanEqual(base,ivec2(cv_sizes.zw)))&(ivec2(cv_sizes.xy)&1);', text)
            for axis in ('dx', 'dy'):
                self.assertIn(f'{axis}=0;{axis}<={stride};{axis}+=2', text)
            self.assertIn('clamp(vec2(base+ivec2(dx,dy)),vec2(1.0),last)', text)
            self.assertIn('textureGather(depthMap,centre/cv_sizes.xy)', text)
            for full in (*range(1, 257), 1079, 1080, 1920, 2561, 3839):
                small = (full + 1) // 2
                gathered = []
                for start in range(0, small, stride // 2):
                    base = 2 * start
                    if base >= small and full % 2:
                        base -= 1
                    taps = set()
                    for offset in range(0, stride + 1, 2):
                        centre = max(1, min(full - 1, base + offset))
                        taps.update((centre - 1, min(centre, full - 1)))
                    gathered.append(taps)
                for pixel in range(full):
                    # (pixel + .5) * small / full - .5, with exact zero weights.
                    left, frac = divmod((2 * pixel + 1) * small - full, 2 * full)
                    for tap in (left, left + 1) if frac else (left,):
                        hp = min(small - 1, max(0, tap))
                        self.assertIn(pixel, gathered[hp // (stride // 2)], (shader_name, full, hp))

    def test_missing_cloud_taps(self):
        trace = shader('cloudsVolTrace')
        recon = shader('cloudsVolRecon')
        self.assertIn('if(!cv_tile_has_sky(id)){frag_trace=vec4(0.0,0.0,0.0,-1.0);', trace)
        self.assertIn('if(!cv_near_sky(hp)){frag_color=vec4(0.0,0.0,0.0,-1.0);', recon)
        self.assertIn('if(s.a>=0.0){mn=min(mn,s);mx=max(mx,s);}', recon)
        self.assertIn('all(greaterThanEqual(textureGather(cloud_vol_history,uv,3),vec4(0.0)))', recon)
        self.assertIn('returnh.a<0.0?fresh:h;', recon)
        self.assertEqual(recon.count('cv_history_tap('), 5)  # definition and four bilinear taps
        self.assertIn('clamp(cv_history(puv,fresh),mn,mx)', recon)


if __name__ == '__main__':
    unittest.main()
