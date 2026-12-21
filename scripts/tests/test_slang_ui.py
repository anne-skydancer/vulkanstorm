# SPDX-License-Identifier: GPL-3.0-or-later
"""Check interface routing, geometry variants and precision guards without a GL context."""
from itertools import product
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from shaders import user_interface as ui


class InterfaceShaders(unittest.TestCase):
    def test_inventory(self):
        screen = {'interface/' + program + stage + '.glsl'
                  for program in ('copy', 'glowcombine', 'glowcombineFXAA') for stage in 'VF'}
        logical = {p.parent.name + '/' + p.name for p in ui.CLASS1.parent.glob('class*/interface/*.glsl')}
        self.assertEqual(logical - screen | {'deferred/highlightF.glsl'}, ui.MAPPINGS.keys())
        self.assertTrue(screen <= logical)
        published = {p.relative_to(ui.CLASS1).as_posix() for p in ui.OUTPUT.rglob('*.glsl')}
        self.assertEqual(published, set(ui.MAPPINGS.values()))
        self.assertEqual(published, ui.SOURCES.keys())
        self.assertEqual(ui.MODULES, set(ui.SOURCES.values()))

    def test_all_permutations_are_exercised(self):
        cases = list(ui.program_cases())
        self.assertEqual({name for stages, _ in cases for name in stages}, ui.ENTRIES.keys())
        for stage, flags in ui.PERMUTATIONS.items():
            active = {tuple(flag in defines for flag in flags) for stages, defines in cases if stage in stages}
            self.assertEqual(active, set(product((False, True), repeat=len(flags))), stage)

    def test_reject_type_change(self):
        source = ('#version 460\nlayout(column_major) uniform;\nlayout(column_major) buffer;\n'
                  'layout(location = 0) in vec3 position_0;\n')
        self.assertEqual(ui.adapt('uiV', source), 'in vec3 position;\n')
        with self.assertRaisesRegex(ValueError, 'unexpected vec4 position'):
            ui.adapt('uiV', source.replace('vec3', 'vec4'))

    def test_reject_fused_projection(self):
        ir = ('OpMemberDecorate %5 0 Invariant\nOpDecorate %2 NoContraction\n'
              'OpDecorate %3 NoContraction\n%2 = OpMatrixTimesVector %1 %7 %4\n'
              '%3 = OpMatrixTimesVector %1 %8 %2\n')
        ui._check_projection('highlightV', 'gl', ir)
        for broken in (ir.replace(' Invariant', ''), ir.replace(' NoContraction', '', 1),
                       ir.replace('%8 %2', '%8 %4')):
            with self.assertRaisesRegex(ValueError, 'split projection'):
                ui._check_projection('highlightV', 'gl', broken)


if __name__ == '__main__':
    unittest.main()
