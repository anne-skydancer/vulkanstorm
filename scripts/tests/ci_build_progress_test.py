#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Regression tests for the CI build log, without a compiler or a viewer build."""
from contextlib import redirect_stdout
import importlib.util
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location('viewer_build', ROOT / '.github/actions/viewer-build/build.py')
build = importlib.util.module_from_spec(SPEC)
sys.dont_write_bytecode = True
SPEC.loader.exec_module(build)


def record(path, driver='clang-cl.exe'):
    return f'{driver}: output={path}, total=31.250 ms, user=15.625 ms, mem=17584 Kb'


class BuildProgress(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.directory = self.root / 'newview/CMakeFiles/viewer.dir'
        self.directory.mkdir(parents=True)
        index = self.root / 'CMakeFiles/TargetDirectories.txt'
        index.parent.mkdir()
        index.write_text(str(self.directory) + '\n', encoding='utf-8')
        (self.root / 'newview/viewer.vcxproj').write_text(r"""
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003"><ItemGroup>
  <ClCompile Include="src\first.cpp"/>
  <ClCompile Include="src\llwindebug.cpp"/>
  <ClCompile Include="src\debug.cpp">
    <ExcludedFromBuild Condition="'$(Configuration)|$(Platform)'=='Release|x64'">true</ExcludedFromBuild>
  </ClCompile>
</ItemGroup></Project>""", encoding='utf-8')
        self.obj = self.root / 'newview/viewer.dir/Release'
        self.obj.mkdir(parents=True)

    def test_batch_is_not_progress_and_completion_order_can_differ(self):
        progress = build.Progress(self.root, 'Release')
        command = r'  2>"C:\Program Files\LLVM\clang-cl.exe" /c /O2 '
        batch = command + ' '.join(f'source{i}.cpp' for i in range(833)) + ' llwindebug.cpp'
        self.assertEqual(progress.message(batch), 'Scheduled batch of 834 sources')
        self.assertEqual(progress.message(command + 'first.cpp'), 'Scheduled first.cpp')
        self.assertEqual(progress.completed, 0)
        for i, name in enumerate(('llwindebug', 'first'), 1):
            (self.obj / (name + '.obj')).write_bytes(b'bitcode')
            message = '  2>' + record('viewer.dir\\Release\\' + name + '.obj')
            self.assertEqual(progress.message(message), f'viewer [{i}/2 {50*i:.1f}%] Completed {name}.cpp')
            progress.message(message)
            self.assertEqual(progress.completed, i)

    def test_make_uses_source_name_and_waits_for_output(self):
        (self.root / 'newview/viewer.vcxproj').unlink()
        output = 'newview/CMakeFiles/viewer.dir/a_file.cpp.o'
        (self.directory / 'build.make').write_text(
            f'echo "Building CXX object {output}"\n\tclang++ -o a_file.cpp.o -c "/src/a file.cpp"\n')
        progress = build.Progress(self.root, 'Release')
        self.assertEqual(progress.message('[ 99%] Building CXX object ' + output), 'Scheduled a file.cpp')
        self.assertEqual(progress.completed, 0)
        (self.root / output).write_bytes(b'bitcode')
        self.assertEqual(progress.message(record('CMakeFiles/viewer.dir/a_file.cpp.o', 'clang-23')),
                         'viewer [1/1 100.0%] Completed a file.cpp')

    def test_missing_empty_and_stale_outputs_do_not_count(self):
        old = self.obj / 'first.obj'
        old.write_bytes(b'old')
        progress = build.Progress(self.root, 'Release')
        progress.message(record(old))
        progress.message(record(self.obj / 'llwindebug.obj'))
        old.write_bytes(b'')
        progress.message(record(old))
        self.assertEqual(progress.completed, 0)
        old.write_bytes(b'new output')
        self.assertEqual(progress.message(record(old)), 'viewer [1 rebuilt] Completed first.cpp')

    def test_link_and_heartbeat_do_not_claim_a_source_is_active(self):
        progress = build.Progress(self.root, 'Release')
        self.assertEqual(progress.message(r'C:\LLVM\lld-link.exe /OUT:bin\viewer.exe'), 'Linking viewer.exe')
        self.assertEqual(progress.message('[ 85%] Linking CXX executable bin/viewer'), 'Linking viewer')
        self.assertEqual(progress.message('[ 86%] Built target viewer'), 'Built target viewer')
        with patch.object(build, 'runner_activity', return_value='tools [lld-link=1]'):
            self.assertEqual(progress.heartbeat(120, 60), 'No build output for 60s | 0 objects completed | tools [lld-link=1]')

    def test_failure_is_visible_and_propagated(self):
        script = "import sys; print('example.cpp: error: failed', file=sys.stderr); sys.exit(9)"
        output = io.StringIO()
        with redirect_stdout(output):
            result = build.stream([sys.executable, '-c', script], build.Progress(self.root, 'Release'))
        self.assertEqual(result, 9)
        self.assertIn('example.cpp: error: failed', output.getvalue())
        self.assertIn('Objects completed: 0', output.getvalue())


if __name__ == '__main__':
    unittest.main()
