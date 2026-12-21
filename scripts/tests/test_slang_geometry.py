# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify viewer-facing Slang world contracts without starting the viewer."""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
from shaders import world_geometry as g


class WorldGeometry(unittest.TestCase):
    def test_registered_shaders_and_capture_entry(self):
        self.assertEqual(len(g.MAPPINGS), len(g.ENTRIES))
        self.assertEqual(set(g.SOURCES), set(g.MAPPINGS.values()))
        self.assertEqual({g.CLASS1 / name for name in g.SOURCES}, set(g.OUTPUT.rglob('*.glsl')))
        for original, generated in g.MAPPINGS.items():
            with self.subTest(stage=original):
                self.assertEqual(len(list(g.CLASS1.parent.glob('class*/' + original))), 1)
                self.assertTrue((g.SOURCE / g.SOURCES[generated]).is_file())
                text = (g.CLASS1 / generated).read_text(encoding='utf-8')
                self.assertTrue(text.startswith(g.HEADER))
                # lllampclip::wrap executes before preprocessing.
                self.assertEqual(text.count('void main()'), 1)
                self.assertNotIn('uniform block_', text)
                self.assertNotIn('layout(location', text)

    def test_world_and_hud_have_distinct_clip_contracts(self):
        for stage in g.SPLIT:
            text = g.path_for(stage).read_text(encoding='utf-8')
            self.assertIn('invariant gl_Position;', text)
            if stage not in ('pbropaqueV', 'pbralphaV'):
                self.assertNotIn('modelview_projection_matrix', text)
        self.assertEqual(g.variants('pbropaqueV'), (('IS_HUD',),))
        motion = g.path_for(g.MOTION).read_text(encoding='utf-8')
        self.assertTrue(motion.startswith(g.HEADER + '#undef main\n'))
        self.assertEqual(motion.partition('void main()')[2].count('alpha_motion_surface();'), 2)
        self.assertEqual(motion.count('motionPalette[110]'), 1)

    @unittest.skipUnless(shutil.which('glslangValidator'), 'requires glslangValidator')
    def test_device_limits_and_interpolation(self):
        def active(name, **defines):
            source = g.path_for(name).read_text(encoding='utf-8')
            options = [f'-D{key}={value}' for key, value in defines.items()]
            return subprocess.check_output(['glslangValidator', '--stdin', '-S', 'vert', '-E', *options],
                                           input=source, text=True)

        # The expression in the viewer is maximum uniform block bytes
        # divided by 48, then multiplied by three vec4s per joint.
        for limit in (16384, 65536):
            for skin in (False, True):
                options = {'HAS_SKIN': 1} if skin else {}
                slots = limit // 16
                rows = (limit // 48) * 3
                text = active(g.GLTF, MAX_NODES_PER_GLTF_OBJECT=rows, MAX_UBO_VEC4S=slots, MULTI_UV=1,
                              ALPHA_BLEND=1, **options)
                field = 'gltf_joints' if skin else 'gltf_nodes'
                self.assertRegex(text, rf'\b{field}\s*\[\s*{rows}\s*\]')
                self.assertRegex(text, rf'\bgltf_material_data\s*\[\s*{slots}\s*\]')
                self.assertRegex(text, rf'\bnodeSlots\s*=\s*{rows};')
                self.assertRegex(text, rf'\bmaterialSlots\s*=\s*{slots};')
                self.assertRegex(text, r'centroid\s+out\s+vec3\s+vary_fragcoord;')
                self.assertRegex(text, r'flat\s+out\s+float\s+vary_sign;')
        # Viewer cloth is tested by presence even when its value is 0.
        self.assertIn('in vec4 clothing;', active('avatarV', AVATAR_CLOTH=0))
        self.assertNotIn('in vec4 clothing;', active('avatarV'))
        self.assertIn('out vec4 vary_position;', active('skyV', HAS_HDRI=1))
        self.assertNotIn('out vec4 vary_position;', active('skyV'))

    @unittest.skipUnless(shutil.which('slangc'), 'requires the Slang compiler')
    def test_precision_and_layout_negative_controls(self):
        with tempfile.TemporaryDirectory() as temporary:
            work = Path(temporary)
            for stage, flags in ((g.GLTF, ('HAS_SKIN', 'UNLIT')), (g.MOTION, ('HAS_SKIN',))):
                g._parts(work, stage, flags)
                raw = (work / (stage.split('/')[-1] + '.vert')).read_text(encoding='utf-8')
                with self.assertRaisesRegex(ValueError, 'materialized'):
                    g.adapt(stage, raw.replace('precise mat4x4', 'mat4x4'), flags)
                if stage == g.GLTF:
                    with self.assertRaisesRegex(ValueError, 'table layout'):
                        g.adapt(stage, raw.replace('gltf_joints_0[1023]', 'gltf_joints_0[1024]'), flags)
                    with self.assertRaisesRegex(ValueError, 'separate precise'):
                        g.adapt(stage, re.sub(r'\bprecise vec4\b', 'vec4', raw), flags)
                else:
                    with self.assertRaisesRegex(ValueError, 'incomplete motion'):
                        g.adapt(stage, raw.replace('alpha_motion_surface', 'missing'), flags)


if __name__ == '__main__':
    unittest.main()
