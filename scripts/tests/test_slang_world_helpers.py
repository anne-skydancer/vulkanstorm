# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify GL helper exports, KHR precision and the portable 48-byte pose layout."""
from pathlib import Path
import re
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
from shaders import build, world_helpers as helpers, world_vertices


class HelperContractTest(unittest.TestCase):
    def test_uniform_bounds_and_pose_mode(self):
        joint = (ROOT / 'indra/llcharacter/lljoint.h').read_text(encoding='utf-8-sig')
        count = int(re.search(r'\bLL_MAX_JOINTS_PER_MESH_OBJECT\s*=\s*(\d+);', joint)[1])
        for path in (helpers.SKIN, helpers.RING):
            source = path.read_text(encoding='utf-8')
            self.assertIn(f'uniform mat3x4 matrixPalette[{count}];', source)
            self.assertIn(f'vec4({count - 1}.0)', source)
            self.assertEqual('displayPose' in source, path == helpers.RING)
            self.assertEqual('readonly buffer' in source, path == helpers.RING)

    def test_readonly_and_stride(self):
        layout = ' ArrayStride 48 MatrixStride 16 ColMajor Binding 5'
        display = layout + layout.replace('Binding 5', 'Binding 7') + ' Offset 5280 NonWritable'
        helpers._validate_pose(layout, False)
        helpers._validate_pose(display, True)
        for field in ('ArrayStride 48', 'ColMajor', 'Binding 7', 'Offset 5280', 'NonWritable'):
            with self.subTest(field=field), self.assertRaises(ValueError):
                helpers._validate_pose(display.replace(field, 'ArrayStride 64', 1), True)


@unittest.skipUnless(all(shutil.which(x) for x in ('slangc', 'spirv-dis', 'spirv-val', 'glslangValidator')),
                     'requires shader build tools')
class HelperGenerationTest(unittest.TestCase):
    def test_generated_sources(self):
        outputs = helpers.outputs()
        self.assertEqual(set(outputs), set(helpers.TABLE.values()))
        self.assertEqual(len(outputs), 17)
        # Both exported UV transforms must still multiply by the completed
        # local matrix. Extra precision here changes Mesa's texture samples.
        self.assertEqual(outputs[helpers.TEXTURE].count('mat3x3 transform_'), 2)
        self.assertNotIn('precise mat3x3', outputs[helpers.TEXTURE])
        for path, source in outputs.items():
            self.assertTrue(path.is_absolute())
            self.assertEqual(path.read_text(encoding='utf-8'), source)
            self.assertNotIn('void main(', source)

    def test_precision_and_palette_controls(self):
        with tempfile.TemporaryDirectory() as directory:
            work = Path(directory)
            surface = build.compile_stage(work, world_vertices.STAGES[0])
            terrain = helpers._compile(work, helpers.MODULES[0], 'checkTerrain')
            pose = helpers._compile(work, helpers.MODULES[1], 'checkPose', True)
        for a, b in ((surface.replace('precise mat3x3', 'mat3x3'), terrain),
                     (surface, terrain.replace('precise mat3x3', 'mat3x3'))):
            with self.assertRaisesRegex(ValueError, 'KHR matrix'):
                helpers._texture(a, b)
        for field in ('binding = 7', 'readonly buffer', ' >> 8', ' & 255)', 'matrices_0[110]'):
            with self.subTest(field=field), self.assertRaises(ValueError):
                helpers._skin(pose.replace(field, 'invalid'), True)


if __name__ == '__main__':
    unittest.main()
