# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""The projector filtered lookup's constants (no GL): shadowStochasticUtil.glsl's ST_SPOT_* defines agree with
llprojectorshadowpool.h's C++ twins (kRadiusMaxM, kKernelTexelsMin, kKernelTexelsMax), the kernel band is well formed,
and kCellGuard covers the widest tap plus the bilinear footprint."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[2]
UTIL = ROOT / 'indra/newview/app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl'
POOL = ROOT / 'indra/newview/llprojectorshadowpool.h'
NAMES = ('RADIUS_MAX_M', 'KERNEL_TEXELS_MAX', 'SEARCH', 'TAPS', 'KERNEL_MIN', 'PLANE_SLOPE')


def glsl_defines(text, prefix):
    return {n: float(m.group(1)) for n in NAMES
            for m in [re.search(r'^#define %s%s\s+([0-9.]+)' % (prefix, n), text, re.M)] if m}


def cpp_const(text, name):
    m = re.search(r'constexpr\s+(?:float|uint32_t)\s+%s\s*=\s*([0-9.]+)f?\s*;' % name, text)
    assert m, f'missing {name}'
    return float(m.group(1))


class ProjectorEdgeLookup(unittest.TestCase):
    def test_shader_and_pool_constants_agree(self):
        util = glsl_defines(UTIL.read_text(encoding='utf-8'), 'ST_SPOT_')
        pool = POOL.read_text(encoding='utf-8')
        self.assertEqual(sorted(util), sorted(NAMES))
        self.assertAlmostEqual(util['RADIUS_MAX_M'], cpp_const(pool, 'kRadiusMaxM'))
        self.assertAlmostEqual(util['KERNEL_MIN'], cpp_const(pool, 'kKernelTexelsMin'))
        self.assertAlmostEqual(util['KERNEL_TEXELS_MAX'], cpp_const(pool, 'kKernelTexelsMax'))
        self.assertGreaterEqual(cpp_const(pool, 'kCellGuard'), util['KERNEL_TEXELS_MAX'] + 2.0)

    def test_kernel_bounds(self):
        util = glsl_defines(UTIL.read_text(encoding='utf-8'), 'ST_SPOT_')
        self.assertGreaterEqual(util['KERNEL_MIN'], 1.0)
        self.assertLess(util['KERNEL_MIN'], util['KERNEL_TEXELS_MAX'])
        self.assertGreaterEqual(util['SEARCH'], 8.0)
        self.assertGreaterEqual(util['TAPS'], 16.0)


if __name__ == '__main__':
    unittest.main()
