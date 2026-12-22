# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject compilable changes that violate the renderer's Slang contracts."""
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
from shaders import build, programs
from shaders.interface import Interface

TEMP = ROOT / '.fixture-tmp'


class RegistryTest(unittest.TestCase):
    def test_inventory(self):
        build.check_registry()
        with patch.dict(build.FAMILIES, extra=programs.WORLD_STAGES):
            with self.assertRaisesRegex(ValueError, 'duplicate stage'):
                build.check_registry()
        with patch.dict(build.PAIRS, world=()):
            with self.assertRaisesRegex(ValueError, 'each shader'):
                build.check_registry()
        with patch.dict(build.PAIRS, world=(('worldCoverage', 'worldVertex'),)):
            with self.assertRaisesRegex(ValueError, 'invalid stage pair'):
                build.check_registry()

    def test_licence(self):
        build.check_licence('upstream', '// $LicenseInfo')
        build.check_licence('own', build.LICENSE)
        with self.assertRaisesRegex(ValueError, 'licence'):
            build.check_licence('unmarked', 'module position;')

    def test_uniform_roles(self):
        stages = {s.entry: (build.OUTPUT / (s.entry + '.glsl')).read_text(encoding='utf-8')
                  for s in programs.SCREEN_STAGES}
        build.screen_outputs(stages)
        stages['glowCombine'] = stages['glowCombine'].replace('diffuseRect', 'diffuseMap')
        with self.assertRaisesRegex(ValueError, 'sampler names'):
            build.screen_outputs(stages)

    def test_measurement_roles(self):
        path = build.VIEW / 'llslangmeasure.inl'
        header = path.read_text(encoding='utf-8')
        shaders = dict(re.findall(r'char (\w+)\[\] = R"GLSL\((.*?)\)GLSL";', header, re.S))
        stages = {'screen': shaders['triangle'], 'current': shaders['current']}
        self.assertEqual(build.measure_outputs(stages), {path: header})
        for entry, token, change, reason in (
                ('screen', 'gl_VertexID', 'gl_VertexIndex', 'procedural triangle'),
                ('current', 'accumulation_0', 'transmission_0', 'sampler role'),
                ('current', 'current_mask_0', 'current_auxiliary_0', 'output role'),
                ('current', '< 8)', '< 4)', 'lane count'),
                ('current', '2147483647U', '2147483646U', 'non-finite')):
            with self.subTest(token=token), self.assertRaisesRegex(ValueError, reason):
                build.measure_outputs({**stages, entry: stages[entry].replace(token, change)})

    def test_no_repair_in_check_mode(self):
        TEMP.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=TEMP) as directory:
            present = Path(directory) / 'old'
            missing = Path(directory) / 'missing'
            present.write_bytes(b'old')
            with self.assertRaisesRegex(ValueError, 'Stale generated files'):
                build.publish({present: 'new', missing: 'missing'}, True)
            self.assertEqual(present.read_bytes(), b'old')
            self.assertFalse(missing.exists())


TOOLS = ('slangc', 'glslangValidator', 'spirv-val', 'spirv-dis')


@unittest.skipUnless(all(shutil.which(x) for x in TOOLS), 'requires shader build tools')
class MaterializedTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        TEMP.mkdir(exist_ok=True)
        folder = tempfile.TemporaryDirectory(dir=TEMP)
        cls.addClassCleanup(folder.cleanup)
        cls.work = Path(folder.name)
        cls.world = programs.WORLD_STAGES[0]
        cls.lamp = next(s for s in programs.LAMP_STAGES if s.entry == 'localShadow')
        cls.depth = next(s for s in programs.SCREEN_STAGES if s.entry == 'copyDepth')
        cls.measure = programs.MEASURE_STAGES[1]
        cls.assembly = {}
        for stage in (cls.world, cls.depth, cls.lamp, cls.measure):
            build.compile_stage(cls.work, stage)
            for backend in ('gl', 'vk'):
                path = cls.work / f'{stage.entry}.{backend}.spv'
                cls.assembly[stage, backend] = subprocess.check_output(
                    ['spirv-dis', '--raw-id', path], text=True, encoding='utf-8')

    def test_measurement_precision(self):
        for backend in ('gl', 'vk'):
            original = self.assembly[self.measure, backend]
            for token, change, reason in (
                    (' Sample ', ' Lod ', 'per-sample'),
                    ('OpBitcast', 'OpConvertFToU', 'non-finite'),
                    (' Sqrt ', ' InverseSqrt ', 'grain'),
                    ('BuiltIn FragCoord', 'BuiltIn FrontFacing', 'every covered pixel')):
                with self.subTest(backend=backend, token=token):
                    self.assertIn(token, original)
                    with self.assertRaisesRegex(ValueError, reason):
                        Interface(original.replace(token, change)).validate(self.measure)
            with self.subTest(backend=backend, token='RelaxedPrecision'):
                with self.assertRaisesRegex(ValueError, 'full-precision'):
                    Interface(original + '\nOpDecorate %1 RelaxedPrecision\n').validate(self.measure)

    def test_world_precision(self):
        vertex = (self.work / self.world.filename).read_text(encoding='utf-8')
        with self.assertRaisesRegex(ValueError, 'precise'):
            build.adapt_gl(self.world, vertex.replace('precise vec4', 'vec4'))

    def test_precision_must_be_local_to_the_matrix_product(self):
        vertex = (self.work / self.lamp.filename).read_text(encoding='utf-8')
        self.assertIn('\nvec4 Columns_apply_0(', vertex)
        self.assertIn('precise vec4 projected', vertex)
        for invalid in (vertex.replace('\nvec4 Columns_apply_0(', '\nprecise vec4 Columns_apply_0('),
                        vertex.replace('precise vec4 projected', 'vec4 projected')):
            with self.assertRaisesRegex(ValueError, 'precise matrix product'):
                build.adapt_gl(self.lamp, invalid)

    def test_static_lamp_contracts(self):
        for backend in ('gl', 'vk'):
            original = self.assembly[self.lamp, backend]
            for token, change, reason in (
                    (' NoContraction', ' RelaxedPrecision', 'NoContraction'),
                    (' Invariant', ' RelaxedPrecision', 'Invariant'),
                    ('OpMatrixTimesVector', 'OpMatrixTimesMatrix', 'OpMatrixTimesVector'),
                    ('Offset 64', 'Offset 80', 'descriptors')):
                with self.subTest(backend=backend, token=token):
                    self.assertIn(token, original)
                    with self.assertRaisesRegex(ValueError, reason):
                        Interface(original.replace(token, change, 1)).validate(self.lamp)

    def test_local_viewer_layouts(self):
        vertex = (self.work / self.lamp.filename).read_text(encoding='utf-8')
        outputs = build.lamps.local_outputs(self.work, vertex)
        self.assertEqual(len(outputs), 4)
        for path, source in outputs.items():
            self.assertEqual(path.read_text(encoding='utf-8'), source)
            self.assertNotIn('modelview_projection_matrix', source)
            self.assertEqual('passTextureIndex();' in source, path.stem in ('localMask', 'localPBR'))
            self.assertEqual('texture_transform(' in source, path.stem == 'localPBR')
            self.assertEqual('in vec2 texcoord0;' in source, path.stem != 'localSolid')
        with self.assertRaisesRegex(ValueError, 'diverged from the shared position producer'):
            build.lamps.local_outputs(self.work, vertex.replace('precise vec4 projected', 'vec4 projected'))

    def test_world_contracts(self):
        for backend in ('gl', 'vk'):
            original = self.assembly[self.world, backend]
            for token, change, reason in (
                    (' Invariant', ' RelaxedPrecision', 'Invariant'),
                    ('BuiltIn BaseInstance', 'BuiltIn InstanceIndex', 'firstInstance'),
                    ('ArrayStride 80', 'ArrayStride 64', 'descriptors'),
                    ('Offset 64', 'Offset 68', 'descriptors'),
                    ('Binding 5', 'Binding 4', 'aliased binding'),
                    ('DescriptorSet 0', 'DescriptorSet 1', 'wrong set'),
                    (' NonWritable', ' NonReadable', 'writable buffer'),
                    (' Flat', ' NoPerspective', 'interpolation'),
                    ('OpMatrixTimesVector', 'OpMatrixTimesMatrix', 'OpMatrixTimesVector')):
                with self.subTest(backend=backend, token=token):
                    self.assertIn(token, original)
                    with self.assertRaisesRegex(ValueError, reason):
                        Interface(original.replace(token, change)).validate(self.world)

    def test_depth_needs_store(self):
        for backend in ('gl', 'vk'):
            assembly = self.assembly[self.depth, backend]
            with self.subTest(backend=backend), self.assertRaisesRegex(ValueError, 'unrestricted depth'):
                Interface(assembly.replace('DepthReplacing', 'EarlyFragmentTests')).validate(self.depth)
            depth = re.search(r'OpDecorate (%\d+) BuiltIn FragDepth', assembly).group(1)
            with self.subTest(backend=backend), self.assertRaisesRegex(ValueError, 'depth write'):
                Interface(assembly.replace('OpStore ' + depth + ' ', 'OpNop ')).validate(self.depth)

    def test_valid_but_wrong_geometry(self):
        # These errors compile and satisfy the descriptor/stride checks.
        # Mutate the Slang before compilation to exercise the actual optimizer.
        source = self.work / 'changed'
        shutil.copytree(build.SOURCE / 'world', source / 'world')
        path = source / self.world.source
        original = path.read_text(encoding='utf-8')
        for token, change, reason in (
                ('draws[first]', 'draws[first + 1]', 'OpLoad|firstInstance'),
                ('draw.keys.x', 'draw.keys.y', 'draw key'),
                ('float4(position, 1)', 'float4(position, 0)', 'world input'),
                ('result.clip = projectWorld(frame.projection, draw, point);',
                 'StaticDraw swapped = draw; swapped.modelView = frame.projection; '
                 'result.clip = projectWorld(draw.modelView, swapped, point);', 'binding 5')):
            self.assertIn(token, original)
            path.write_text(original.replace(token, change), encoding='utf-8')
            with self.subTest(change=change), patch.object(build, 'SOURCE', source):
                with tempfile.TemporaryDirectory(dir=self.work) as dest:
                    with self.assertRaisesRegex(ValueError, reason):
                        build.compile_stage(Path(dest), self.world)


if __name__ == '__main__':
    unittest.main()
