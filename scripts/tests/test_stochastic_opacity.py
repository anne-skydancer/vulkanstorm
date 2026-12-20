# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the material draw and opacity shader agree about omitted inputs."""
from itertools import product
from pathlib import Path
import re
import unittest

VIEWER = Path(__file__).resolve().parents[2] / 'indra/newview'
SHADERS = VIEWER / 'app_settings/shaders'


def source(path):
    text = re.sub(r'//[^\n]*|/\*.*?\*/', '', path.read_text(encoding='utf-8'), flags=re.S)
    return ''.join(text.split())


class StochasticOpacity(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pool = source(VIEWER / 'lldrawpoolalpha.cpp')
        cls.shader = source(SHADERS / 'class3/deferred/materialF.glsl')
        start = '#ifdefined(ALPHA_STOCHASTIC)&&(DIFFUSE_ALPHA_MODE==DIFFUSE_ALPHA_MODE_BLEND)'
        cls.opacity = cls.shader.split('floatemissive=getEmissive(diffcol);', 1)[1].split(start, 1)[1].split('#elif', 1)[0]

    def test_draw_and_shader_early_exit_agree(self):
        self.assertIn('return!draw.mFullbright&&(draw.mEnvIntensity>0.f||draw.mSpecColor.mV[VALPHA]>0.f);', self.pool)
        self.assertIn('brightness=params.mFullbright?1.f:0.f;', self.pool)
        self.assertIn('mAlphaOnlyPass&&!alphaOnlyCanGlare(*draw)', self.pool)
        early = self.shader.split('voidmain(){', 1)[1].split('vec4spec=getSpecular();', 1)[0]
        self.assertIn('if((env_intensity<=0.0&&specular_color.a<=0.0)||diffcol.a>=1.0||getEmissive(diffcol)>=1.0)', early)
        self.assertIn('gl_SampleMask[0]=alpha_stochastic_mask(diffcol.a*vertex_color.a);return;', early)

    def test_omitted_glare_cannot_change_coverage(self):
        # Environment and seven local highlights are non-negative. Test
        # extreme summed highlights as well as both alpha endpoints.
        for bright, env, gloss, diffuse, tint, reflection, highlights in product(
                (0, 1), *[(0., .2, 1.)]*5, (0., .1, 1., 7.)):
            glare = min(1., (reflection*env + highlights*gloss)*(1-bright))
            shaded = max(diffuse, glare)*tint
            can_glare = not bright and (env > 0 or gloss > 0)
            early = (env <= 0 and gloss <= 0) or diffuse >= 1 or bright >= 1
            if not can_glare:
                self.assertTrue(early)
            if early:
                self.assertEqual(diffuse*tint, shaded)

    def test_environment_branch_uses_draw_uniform(self):
        # A map can set env to zero on just one side of a derivative quad.
        # The class 2 fallback performs an implicit-LOD cube lookup.
        self.assertIn('if(env_intensity>0.0){', self.opacity)
        self.assertNotIn('if(env>0.0)', self.opacity)
        self.assertIn('sampleReflectionProbesLegacy(', self.opacity)
        self.assertIn('cur_glare*=env;', self.opacity)
        self.assertEqual(re.findall(r'GLARE_LOOP\((\d+)\)', self.opacity), list('1234567'))
        self.assertIn('glare*=1.0-emissive;', self.opacity)
        self.assertIn('gl_SampleMask[0]=alpha_stochastic_mask(al);', self.opacity)

    def test_sky_skips_neighbours(self):
        main = source(SHADERS / 'class1/deferred/alphaStochasticExpandF.glsl').split('voidmain(){', 1)[1]
        self.assertLess(main.index('if(d>=1.0){gl_FragDepth=1.0;return;}'), main.index('alphaStochasticStep('))
        self.assertIn('gl_FragDepth=clamp(d+dot(gl_SamplePosition-vec2(0.5),grad),0.0,1.0);', main)


if __name__ == '__main__':
    unittest.main()
