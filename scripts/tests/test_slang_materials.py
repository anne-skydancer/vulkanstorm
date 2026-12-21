# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the deferred material inventory, viewer adapter and coverage rules."""
from dataclasses import replace
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
from shaders import build, materials

CHECKOUT = build.OUTPUT / 'gbuffer'
LAYOUTS = {layout.name: layout for layout in materials.LAYOUTS}


class InventoryTest(unittest.TestCase):
    def test_complete_deferred_set(self):
        # Index bits come from LLViewerShaderMgr. Bit pattern 01 is the
        # separate forward blend path, including stochastic transparency.
        self.assertEqual(len(LAYOUTS), len(materials.LAYOUTS))
        for targets in (3, 4):
            self.assertEqual(LAYOUTS[f'pbr{targets}'].vertex, 'pbropaque')
            for mode, vertex in enumerate(('avatarEyes', 'diffuse', 'diffuseNoColor',
                                           'bump', 'diffuse', 'diffuse')):
                layout = LAYOUTS[f'simple{mode}_{targets}']
                self.assertEqual((layout.vertex, layout.skinned), (vertex, mode >= 3))
                self.assertIn(f'GBUFFER_SIMPLE={mode}', layout.stage().defines)
            for index in range(16):
                name = f'legacy{index}_{targets}'
                if index & 3 == 1:
                    self.assertNotIn(name, LAYOUTS)
                    continue
                layout = LAYOUTS[name]
                self.assertEqual((layout.vertex, layout.skinned), ('material', True))
                self.assertCountEqual(layout.flags, (
                    f'GBUFFER_MODE={index & 3}', f'GBUFFER_NORMAL={index >> 3}',
                    f'GBUFFER_SPECULAR={(index >> 2) & 1}'))
        self.assertGreaterEqual(sum(1 + x.skinned for x in LAYOUTS.values()), 70)
        for layout in LAYOUTS.values():
            self.assertIn(layout.targets, (3, 4))
            self.assertIn(f'GBUFFER_EMISSIVE={layout.targets - 3}', layout.stage().defines)
            self.assertNotIn('GBUFFER_MODE=1', layout.stage().defines)

    def test_orphan_and_duplicate(self):
        entries = materials.LAYOUTS
        with patch.object(materials, 'LAYOUTS', tuple(x for x in entries if x.family != 'simple')):
            with self.assertRaisesRegex(ValueError, 'simple.slang'):
                build.check_registry()
        with patch.object(materials, 'LAYOUTS', (*entries, entries[0])):
            with self.assertRaisesRegex(ValueError, 'duplicate'):
                build.check_registry()

    def test_checked_in_interfaces(self):
        self.assertEqual({p.stem for p in CHECKOUT.glob('*.glsl')}, set(LAYOUTS))
        for name, layout in LAYOUTS.items():
            with self.subTest(layout=name):
                text = (CHECKOUT / (name + '.glsl')).read_text(encoding='utf-8')
                self.assertNotRegex(text, r'entryPointParam_|\bmaterial\.|std140|gl_SampleMask|gl_FragDepth')
                targets = re.findall(r'layout\(location = (\d+)\)\s+out vec4 gbuffer_(\w+);', text)
                roles = ('diffuse', 'specular', 'normal', 'emissive')[:layout.targets]
                self.assertCountEqual(targets, [(str(i), role) for i, role in enumerate(roles)])
                for field in layout.fields:
                    _, shape, uniform = field.split(':')
                    self.assertEqual(text.count(f'uniform {materials.TYPES[shape]} {uniform};'), 1)

    def test_viewer_table(self):
        table = materials.program_table()
        self.assertEqual(table, (build.VIEW / 'llslanggbuffer.inl').read_text(encoding='utf-8'))
        rows = re.findall(r'"slang/gbuffer/(\w+)\.glsl", \{[^}]*\}, (\d+)u', table)
        self.assertCountEqual([name for name, _ in rows], LAYOUTS.keys())
        self.assertEqual(table.count('{}, // Forward blend'), 4)
        for name, mask in rows:
            samplers = LAYOUTS[name].samplers
            expected = 0 if samplers[0][1] == 'tex0' else sum(1 << slot for slot, _ in samplers)
            self.assertEqual(int(mask), expected, name)

    def test_table_rejects_mixed_maps_and_mispaired_layouts(self):
        for change in (
                dict(samplers=((0, 'diffuseMap'), (1, 'tex1'))),
                dict(samplers=((0, 'diffuseMap'), (2, 'bumpMap'))),
                dict(samplers=((0, 'diffuseMap'), (0, 'diffuseMap'))),
                dict(samplers=((1, 'bumpMap'),)),
                dict(name='simple2_4')):
            entries = tuple(replace(x, **change) if x.name == 'simple3_4' else x
                            for x in materials.LAYOUTS)
            with self.subTest(change=change), patch.object(materials, 'layouts') as layouts:
                layouts.side_effect = lambda n: (x for x in entries if x.targets == n)
                with self.assertRaises(ValueError):
                    materials.program_table()


TOOLS = ('slangc', 'glslangValidator', 'spirv-val', 'spirv-dis')


@unittest.skipUnless(all(shutil.which(x) for x in TOOLS), 'requires shader build tools')
class AdapterTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = ROOT / '.fixture-tmp'
        temp.mkdir(exist_ok=True)
        folder = tempfile.TemporaryDirectory(dir=temp)
        cls.addClassCleanup(folder.cleanup)
        cls.work = Path(folder.name)
        cls.sources = {name: build.compile_stage(cls.work, LAYOUTS[name].stage())
                       for name in ('legacy14_4', 'pbr4', 'simple5_3')}

    def test_rebuild_viewer_files(self):
        for name, raw in self.sources.items():
            with self.subTest(layout=name):
                expected = (CHECKOUT / (name + '.glsl')).read_text(encoding='utf-8')
                self.assertEqual(materials.viewer_source(LAYOUTS[name], raw), expected)

    def test_blend_does_not_compile_as_deferred(self):
        stage = LAYOUTS['legacy14_4'].stage()
        flags = ['-D' + x.replace('GBUFFER_MODE=2', 'GBUFFER_MODE=1') for x in stage.defines]
        result = subprocess.run(['slangc', build.SOURCE / stage.source, '-I', build.SOURCE,
                                 '-entry', stage.function, '-target', 'glsl', '-profile', 'glsl_460',
                                 *flags, '-o', self.work / 'blend.frag'],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('Unsupported legacy G-buffer diffuse mode', result.stdout)

    def test_reject_mismatched_programs(self):
        raw = self.sources['legacy14_4']
        for name in ('legacy14_3', 'legacy12_4', 'pbr4', 'simple5_3'):
            with self.subTest(layout=name), self.assertRaises(ValueError):
                materials.viewer_source(LAYOUTS[name], raw)

    def test_reject_misassigned_roles(self):
        for name, before, after in (
                ('simple5_3', 'sampler2D tex3;', 'sampler2D tex4;'),
                ('simple5_3', 'flat layout(location = 4)', 'layout(location = 4)'),
                ('pbr4', 'sampler2D bumpMap;', 'sampler2D diffuseMap;'),
                ('pbr4', 'vec2 normal_texcoord_0;', 'vec2 base_color_texcoord_0;'),
                ('legacy14_4', 'centroid layout(location = 0)', 'layout(location = 0)'),
                ('legacy14_4', 'float mirror_flag_0;', ''),
                ('legacy14_4', 'float minimum_alpha_0;', ''),
                ('legacy14_4', 'float minimum_alpha_0;', 'float minimum_alpha_0; float orphan;'),
                ('legacy14_4', 'void main()', 'layout(location = 8)\nin vec2 orphan;\nvoid main()'),
                ('legacy14_4', 'void main()', 'layout(binding = 7)\nuniform sampler2D orphan;\nvoid main()')):
            with self.subTest(layout=name, change=(before, after)):
                raw = self.sources[name]
                self.assertIn(before, raw)
                with self.assertRaises(ValueError):
                    materials.viewer_source(LAYOUTS[name], raw.replace(before, after))

    def test_reject_mrt_swap(self):
        # All four outputs have the same type. A slot swap still links.
        for name, raw in self.sources.items():
            with self.subTest(layout=name):
                swapped = raw.replace('Surface_diffuse_', 'Surface_temp_')
                swapped = swapped.replace('Surface_normal_', 'Surface_diffuse_')
                swapped = swapped.replace('Surface_temp_', 'Surface_normal_')
                self.assertNotEqual(swapped, raw)
                with self.assertRaises(ValueError):
                    materials.viewer_source(LAYOUTS[name], swapped)

    def test_reject_coverage_changes(self):
        # Compile legal variants so a parse or validation failure cannot
        # accidentally satisfy a negative interface test.
        stage = LAYOUTS['legacy14_4'].stage()
        raw = self.sources[stage.entry]
        source = self.work / 'changed.frag'
        binary = self.work / 'changed.spv'
        for before, after, reason in (
                ('#version 460', '#version 460\nlayout(early_fragment_tests) in;', 'early depth'),
                ('centroid layout(location = 0)', 'sample layout(location = 0)', 'interpolation'),
                ('void main()\n{', 'void main()\n{\n    gl_SampleMask[0] = 1;', 'SampleMask'),
                ('void main()\n{', 'void main()\n{\n    gl_FragDepth = 0.1;', 'depth expected'),
                ('discard;', 'return;', 'lost discard')):
            with self.subTest(change=after):
                self.assertIn(before, raw)
                source.write_text(raw.replace(before, after), encoding='utf-8')
                subprocess.run(['glslangValidator', '-G', source, '-o', binary],
                               check=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                with self.assertRaisesRegex(ValueError, reason):
                    build.validate(binary, 'opengl4.5', stage)


if __name__ == '__main__':
    unittest.main()
