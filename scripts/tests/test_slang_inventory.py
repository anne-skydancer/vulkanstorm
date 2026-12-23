# SPDX-License-Identifier: GPL-3.0-or-later
"""Coverage and negative controls for the viewer shader migration ledger."""
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'scripts'))
from shaders import coverage_inventory as inventory


class CoverageInventory(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.rows = inventory.read_ledger(inventory.LEDGER)
        cls.registered = inventory.registrations(ROOT)

    def test_asset_roles(self):
        def role(path):
            origin, route, _ = self.rows[path]
            return origin, inventory.ROUTES[route][0]

        c1 = inventory.GLSL + 'class1/'
        c3 = inventory.GLSL + 'class3/deferred/'
        self.assertEqual(role(c1 + 'slang/world/pbrRigged.glsl'), ('slang-output', 'active'))
        self.assertEqual(role(c1 + 'deferred/pbropaqueV.glsl'), ('glsl', 'fallback-only'))
        self.assertEqual(role(c1 + 'slang/geometry/deferred/pbropaqueV.glsl'), ('slang-output', 'active'))
        self.assertEqual(role(c1 + 'slang/unlit/pbropaqueF.glsl'), ('slang-output', 'active'))
        self.assertEqual(role(c1 + 'deferred/packetLampF.glsl'), ('slang-linked', 'active'))
        self.assertEqual(role(c3 + 'packetPointF.glsl'), ('slang-linked', 'active'))
        self.assertEqual(role(c1 + 'slang/motion/alphaMotionF.glsl'), ('slang-output', 'active'))
        self.assertEqual(role(c1 + 'slang/world/objectSkinRingV.glsl'), ('slang-linked', 'active'))
        self.assertEqual(role(c1 + 'slang/interface/uiV.glsl'), ('slang-output', 'active'))
        self.assertEqual(role(c1 + 'interface/uiV.glsl'), ('glsl', 'fallback-only'))
        self.assertEqual(role(c1 + 'slang/geometry/deferred/materialV.glsl'), ('slang-output', 'active'))
        self.assertEqual(role(c1 + 'interface/copyF.glsl'), ('glsl', 'fallback-only'))
        self.assertEqual(role(inventory.SLANG + 'world/geometry.slang'), ('slang', 'offline'))
        self.assertEqual(role(inventory.SLANG + 'lampCube.glsl'), ('glsl', 'reference'))
        for name in ('deferred/cloudsVolFuncsF', 'deferred/cloudsVolWeatherF', 'windlight/atmosphericsFuncs'):
            asset = 'scripts/tests/fixtures/llrender-m5/' + name + '.glsl'
            self.assertEqual(role(asset), ('glsl', 'reference'))
            status = 'fallback-only' if name == 'deferred/cloudsVolWeatherF' else 'preloaded'
            self.assertEqual(role(c1 + name + '.glsl'), ('glsl', status))
        self.assertEqual(role(inventory.VIEW + 'llwornslang.inl#wornDepth'), ('slang-output', 'active'))

    def test_unknown_files_and_stale_record(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            filenames = {'indra/newview/elsewhere.glsl', 'indra/newview/slang/world/new.slang',
                         'indra/newview/app_settings/shaders/class1/slang/gbuffer/extra.glsl',
                         'indra/llrender/shader.comp', 'scripts/tests/reference.glsl'}
            for name in filenames:
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'void main() {}')
            actual = inventory.discover(root)
            self.assertEqual(actual, filenames)
            errors = inventory.audit(ROOT, actual, {'removed.glsl': ('glsl', 'class-search', '')}, {})
            self.assertCountEqual(errors, ['missing: removed.glsl', *(f'unclassified: {f}' for f in filenames)])

    def test_extra_unit_in_existing_container(self):
        path = inventory.VIEW + 'llproxyslang.inl'
        original = (ROOT / path).read_bytes()
        self.assertEqual(inventory.embedded(path, original), {a for a in self.rows if a.startswith(path + '#')})
        extra = b'\nconst char fresh[] = R"NEW(#version 460\nvoid main() {})NEW";'
        actual = inventory.embedded(path, original + extra)
        self.assertEqual(actual - self.rows.keys(), {path + '#fresh'})

    def test_injected_fragments_comments_and_strings(self):
        path = 'indra/newview/future.cpp'
        self.assertFalse(inventory.embedded(path, b'// "void main() {}"\n/* "#version 460" */'))
        self.assertFalse(inventory.embedded(path, b'const char* route = "foo.glsl";'))
        self.assertEqual(inventory.embedded(path, b'line += "uniform vec4 colour;";'), {path})
        self.assertEqual(inventory.embedded(path, b'const char* v = "void main() { gl_Position = vec4(0); }";'),
                         {path + '#v'})

    def test_provenance_cannot_be_inferred_from_directory_or_notice(self):
        bridge = inventory.GLSL + 'class3/deferred/proxyPointV.glsl'
        source = inventory.SLANG + 'lamp.slang'
        for origin, expected in [('glsl', 'generated notice'), ('slang-output', 'complete GLSL 460'),
                                 ('glsl-output', 'primary input')]:
            with self.subTest(origin=origin):
                rows = {bridge: (origin, 'scalar-lamp', source), source: self.rows[source]}
                errors = inventory.audit(ROOT, set(rows), rows, self.registered)
                self.assertIn(expected, '\n'.join(errors))

    def test_reject_return_to_handwritten_runtime_code(self):
        path = inventory.GLSL + 'class1/interface/uiV.glsl'
        for origin, route, expected in [
                ('glsl', 'class-search', 'unmigrated shader route'),
                ('glsl', 'routed-stage', 'active shader requires Slang'),
                ('adapter', 'loader', 'active shader requires Slang'),
                ('mixed-bridge', 'routed-stage', 'non-Slang producer'),
                ('injected-glsl', 'clip-injection', 'non-Slang producer'),
                ('glsl-output', 'routed-original', 'non-Slang producer')]:
            with self.subTest(origin=origin, route=route):
                rows = {path: (origin, route, '')}
                errors = inventory.audit(ROOT, set(rows), rows, self.registered)
                self.assertIn(expected, '\n'.join(errors))

    def test_new_direct_reference_changes_fallback_claim(self):
        logical = 'interface/copyF.glsl'
        path = inventory.GLSL + 'class1/' + logical
        rows = {path: self.rows[path]}
        self.assertFalse(inventory.audit(ROOT, set(rows), rows, self.registered))
        refs = {logical: ['another.cpp:43']}
        self.assertIn('check fallback screen use', '\n'.join(inventory.audit(ROOT, set(rows), rows, refs)))

    def test_duplicate_and_invalid_role(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'ledger.csv'
            row = 'entry.glsl,glsl,class-search,\n'
            for suffix, message in [(row, 'duplicate'), ('other.glsl,glsl,maybe,\n', 'unknown')]:
                path.write_text('asset,origin,route,input\n' + row + suffix, encoding='utf-8')
                with self.assertRaisesRegex(ValueError, message):
                    inventory.read_ledger(path)


if __name__ == '__main__':
    unittest.main()
