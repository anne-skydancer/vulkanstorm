#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check ClangCL's ThinLTO flag follows each target's CMake IPO settings."""
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
HELPER = ROOT / 'indra/cmake/ClangCLLTO.cmake'


class ClangCLLTOTest(unittest.TestCase):
    def test_target_and_configuration_overrides(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp)
            (source / 'CMakeLists.txt').write_text('''
cmake_minimum_required(VERSION 3.20)
project(ipo_flags CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION "${GLOBAL_IPO}")
# Exercise the Visual Studio-only option on a CI host without Visual Studio.
set(saved_generator "${CMAKE_GENERATOR}")
set(saved_id "${CMAKE_CXX_COMPILER_ID}")
set(saved_msvc "${MSVC}")
set(CMAKE_GENERATOR "Visual Studio 18 2026")
set(CMAKE_CXX_COMPILER_ID Clang)
set(MSVC TRUE)
include("${HELPER}")
set(CMAKE_GENERATOR "${saved_generator}")
set(CMAKE_CXX_COMPILER_ID "${saved_id}")
set(MSVC "${saved_msvc}")
foreach(name enabled disabled config_off config_on)
  add_library(${name} OBJECT ${name}.cpp)
endforeach()
set_property(TARGET disabled PROPERTY INTERPROCEDURAL_OPTIMIZATION OFF)
set_property(TARGET config_off PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE OFF)
set_property(TARGET config_on PROPERTY INTERPROCEDURAL_OPTIMIZATION OFF)
set_property(TARGET config_on PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
''')
            for name in ('enabled', 'disabled', 'config_off', 'config_on'):
                (source / f'{name}.cpp').write_text('')
            for global_ipo in (True, False):
                with self.subTest(global_ipo=global_ipo):
                    build = source / ('on' if global_ipo else 'off')
                    subprocess.run(['cmake', '-G', 'Unix Makefiles', '-S', str(source),
                                    '-B', str(build), '-DCMAKE_BUILD_TYPE=Release',
                                    f'-DGLOBAL_IPO={"ON" if global_ipo else "OFF"}',
                                    f'-DHELPER={HELPER}'], check=True, capture_output=True, text=True)
                    commands = json.loads((build / 'compile_commands.json').read_text())
                    for command in commands:
                        self.assertNotIn('/clang:-flto=full', command['command'])
                    actual = {Path(c['file']).stem: '/clang:-flto=thin' in c['command'] for c in commands}
                    self.assertEqual(actual, {'enabled': global_ipo, 'disabled': False,
                                              'config_off': False, 'config_on': True})


if __name__ == '__main__':
    unittest.main()
