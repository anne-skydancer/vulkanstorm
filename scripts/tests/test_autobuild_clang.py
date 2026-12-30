#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise Autobuild's compiler selection without running a viewer build."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]


def get_map(node, key):
    children = list(node)
    return next(children[i + 1] for i in range(0, len(children), 2)
                if children[i].text == key)


class CompilerSelection(unittest.TestCase):
    def test_pinned_ci_toolchain(self):
        config = json.loads((ROOT / '.github/build-platforms.json').read_text(encoding='utf-8'))
        version = config['_llvm']['version']
        self.assertRegex(version, r'^\d+\.\d+\.\d+$')
        for platform in ('linux', 'windows'):
            self.assertRegex(config['_llvm'][platform + '_sha256'], r'^[0-9a-f]{64}$')
        policy = ROOT / 'indra/cmake/ViewerCompiler.cmake'
        root = ROOT.as_posix()
        env = dict(os.environ, VKSTORM_LLVM_ROOT=root, VKSTORM_LLVM_VERSION=version)
        definitions = {'CMAKE_SYSTEM_NAME': 'Linux', 'CMAKE_LINKER': f'{root}/bin/ld.lld',
                       'CMAKE_AR': f'{root}/bin/llvm-ar'}
        for lang, driver in (('C', 'clang'), ('CXX', 'clang++')):
            key = f'CMAKE_{lang}_COMPILER'
            definitions.update({key: f'{root}/bin/{driver}', key + '_ID': 'Clang',
                                key + '_FRONTEND_VARIANT': 'GNU', key + '_VERSION': version})
        for key in (None, 'CMAKE_C_COMPILER_VERSION', 'CMAKE_CXX_COMPILER_VERSION',
                    'CMAKE_LINKER', 'CMAKE_AR', 'CMAKE_C_COMPILER', 'CMAKE_CXX_COMPILER'):
            with self.subTest(key=key):
                settings = definitions.copy()
                if key:
                    settings[key] = '0.0.0' if key.endswith('_VERSION') else '/usr/bin/other'
                args = [f'-D{k}={v}' for k, v in settings.items()]
                run = subprocess.run(['cmake', *args, '-P', str(policy)], env=env,
                                     capture_output=True, text=True)
                if key:
                    self.assertNotEqual(run.returncode, 0)
                    self.assertIn('Expected Clang' if key.endswith('_VERSION') else key, run.stderr)
                else:
                    self.assertEqual(run.returncode, 0, run.stderr)

    def test_viewer_compiler_policy(self):
        policy = ROOT / 'indra/cmake/ViewerCompiler.cmake'
        for system, frontend, retired in (('Windows', 'MSVC', 'MSVC'),
                                          ('Linux', 'GNU', 'GNU')):
            other = 'GNU' if frontend == 'MSVC' else 'MSVC'
            for lang in ('C', 'CXX'):
                for compiler, driver, accepted in (('Clang', frontend, True),
                                                   (retired, frontend, False),
                                                   ('Clang', other, False)):
                    with self.subTest(system=system, lang=lang, compiler=compiler, driver=driver):
                        args = ['cmake', f'-DCMAKE_SYSTEM_NAME={system}']
                        for key in ('C', 'CXX'):
                            prefix = f'-DCMAKE_{key}_COMPILER'
                            args.append(f'{prefix}_ID={compiler if key == lang else "Clang"}')
                            args.append(f'{prefix}_FRONTEND_VARIANT={driver if key == lang else frontend}')
                        run = subprocess.run([*args, '-P', str(policy)], capture_output=True, text=True)
                        if accepted:
                            self.assertEqual(run.returncode, 0, run.stderr)
                        else:
                            self.assertNotEqual(run.returncode, 0)
                            self.assertIn(f'{system} requires Clang', run.stderr)

    def test_direct_autobuild_configurations(self):
        root = ET.parse(ROOT / 'autobuild.xml').getroot().find('map')
        platforms = get_map(get_map(root, 'package_description'), 'platforms')
        for platform, names in {
            'linux64': ('Release', 'ReleaseOS', 'RelWithDebInfo', 'RelWithDebInfoOS'),
            'windows64': ('Release', 'ReleaseOS', 'RelWithDebInfo', 'RelWithDebInfoOS'),
        }.items():
            configs = get_map(get_map(platforms, platform), 'configurations')
            for name in names:
                with self.subTest(platform=platform, configuration=name):
                    configure = get_map(get_map(configs, name), 'configure')
                    options = [element.text for element in get_map(configure, 'options')]
                    if platform == 'linux64':
                        self.assertIn('-DCMAKE_C_COMPILER=clang-18', options)
                        self.assertIn('-DCMAKE_CXX_COMPILER=clang++-18', options)
                        self.assertIn('-DCMAKE_C_STANDARD_LIBRARIES=-fuse-ld=lld-18', options)
                        self.assertIn('-DCMAKE_CXX_STANDARD_LIBRARIES=-fuse-ld=lld-18', options)
                    else:
                        self.assertIn('ClangCL', options)
                        self.assertEqual(options[options.index('ClangCL') - 1], '-T')

    def run_configure(self, platform, *extra):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build = root / 'build'
            (root / 'indra/newview').mkdir(parents=True)
            (root / 'indra/newview/VIEWER_VERSION_FS.txt').write_text('1.0.0\n')
            build.mkdir()
            tools = root / 'bin'
            tools.mkdir()
            capture = root / 'cmake-args'
            mocks = {
                'git': '#!/bin/sh\ncase "$1" in rev-parse) exit 0;; rev-list) echo 1;; describe) echo abc123;; esac\n',
                'cmake': '#!/bin/sh\nprintf "%s\\n" "$@" >> "$VKSTORM_CMAKE_CAPTURE"\n',
                'autobuild': '#!/bin/sh\nprintf "load_vsvars() { :; }\\n"\n',
            }
            for name, contents in mocks.items():
                path = tools / name
                path.write_text(contents)
                path.chmod(0o755)
            env = os.environ.copy()
            env.update(PATH=f'{tools}{os.pathsep}{env["PATH"]}',
                       AUTOBUILD_EXEC=str(tools / 'autobuild'),
                       AUTOBUILD_VARIABLES_FILE=str(root / 'variables'),
                       AUTOBUILD_ADDRSIZE='64', AUTOBUILD_VSVER='180',
                       AUTOBUILD_WIN_CMAKE_GEN='Visual Studio 18 2026',
                       AUTOBUILD_WIN_VSPLATFORM='x64', VKSTORM_CMAKE_CAPTURE=str(capture))
            subprocess.run(['bash', str(ROOT / 'scripts/configure_firestorm.sh'),
                            '--config', '--platform', platform, *extra],
                           cwd=build, env=env, check=True, capture_output=True, text=True)
            return capture.read_text().splitlines()

    def test_firestorm_linux(self):
        args = self.run_configure('linux')
        self.assertIn('-DCMAKE_C_COMPILER=clang-18', args)
        self.assertIn('-DCMAKE_CXX_COMPILER=clang++-18', args)
        self.assertIn('-DCMAKE_CXX_STANDARD_LIBRARIES=-fuse-ld=lld-18', args)

    def test_firestorm_windows_visual_studio(self):
        args = self.run_configure('windows', '--package')
        self.assertEqual(args[args.index('-T') + 1], 'ClangCL')
        self.assertIn('-DPACKAGE:BOOL=ON', args)
        self.assertIn('-DUSE_INNOSETUP:BOOL=ON', args)
        self.assertEqual(args[args.index('-A') + 1], 'x64')

    def test_firestorm_windows_ninja(self):
        args = self.run_configure('windows', '--ninja', '--build')
        self.assertEqual(args[args.index('-G') + 1], 'Ninja')
        self.assertNotIn('-A', args)
        self.assertIn('-DCMAKE_CXX_COMPILER=clang-cl', args)
        self.assertIn('-DCMAKE_LINKER_TYPE=LLD', args)
        self.assertIn('--build', args)


if __name__ == '__main__':
    unittest.main()
