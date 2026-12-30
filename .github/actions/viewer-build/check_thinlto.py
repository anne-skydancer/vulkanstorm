#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify the actual CMake objects contain ThinLTO summaries on both platforms."""
import os
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET


def verify(build, target, source):
    name = Path(source).stem + '.obj' if os.name == 'nt' else source + '.o'
    objects = [p for p in build.rglob(name) if target + '.dir' in p.parts]
    if len(objects) != 1:
        sys.exit(f'Expected one {name} for {target}, found {objects}')
    # Full LTO has the same bitcode magic, but a FULL_LTO_GLOBALVAL_SUMMARY_BLOCK.
    analyzer = 'llvm-bcanalyzer.exe' if os.name == 'nt' else 'llvm-bcanalyzer'
    tool = Path(os.environ['VKSTORM_LLVM_ROOT']) / 'bin' / analyzer
    blocks = subprocess.check_output([tool, objects[0]], text=True)
    if '(GLOBALVAL_SUMMARY_BLOCK)' not in blocks:
        sys.exit(f'Missing ThinLTO summary in {objects[0]}')
    print(f'ThinLTO verified: {objects[0]}')


def check_windows_rounding(project):
    # Check the viewer itself in addition to the standalone numeric probe.
    groups = ET.parse(project).findall('.//{*}ItemDefinitionGroup/{*}ClCompile')
    if not groups:
        sys.exit(f'No compiler settings in {project}')
    for group in groups:
        flags = group.findtext('{*}AdditionalOptions', '').split()
        if '/clang:-ffp-contract=off' not in flags:
            sys.exit(f'Missing explicit -ffp-contract=off in {project}')
    print(f'Floating-point contraction disabled in {len(groups)} viewer configurations')


if __name__ == '__main__':
    directory = Path(sys.argv[2])
    if sys.argv[1] == 'probe':
        verify(directory, 'probe_library', 'library.cpp')
        verify(directory, 'probe_c', 'main.c')
    elif sys.argv[1] == 'viewer':
        verify(directory / 'newview', 'vulkanstorm-bin', 'llappviewer.cpp')
        if os.name == 'nt':
            check_windows_rounding(directory / 'newview/vulkanstorm-bin.vcxproj')
    else:
        sys.exit('Expected probe or viewer')
