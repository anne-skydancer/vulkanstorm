#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the viewer compiler definitions generated for the requested edition."""
from pathlib import Path, PureWindowsPath
import re
import sys
import xml.etree.ElementTree as ET


def windows_flags(project, config):
    root = ET.parse(project)
    groups = [g.find('{*}ClCompile') for g in root.findall('{*}ItemDefinitionGroup')
              if f"'{config}|" in g.get('Condition', '')]
    if len(groups) != 1 or groups[0] is None:
        raise SystemExit(f'Expected one {config} compiler configuration in {project}')
    sources = [item for item in root.findall('.//{*}ClCompile[@Include]')
               if PureWindowsPath(item.get('Include')).name.lower() == 'llwindebug.cpp']
    enabled = any(not any(ex.text.lower() == 'true' and
                          (not ex.get('Condition') or f"'{config}|" in ex.get('Condition'))
                          for ex in item.findall('{*}ExcludedFromBuild')) for item in sources)
    if enabled != (config == 'RelWithDebInfo'):
        raise SystemExit(f'{config}: unexpected llwindebug.cpp inclusion ({enabled})')
    return ' '.join(groups[0].findtext('{*}' + key, '') for key in ('PreprocessorDefinitions', 'AdditionalOptions'))


def verify(directory, platform, config):
    if config not in ('Release', 'RelWithDebInfo'):
        raise SystemExit(f'Unknown build configuration: {config}')
    root = directory / 'newview'
    if platform == 'Windows':
        flags = windows_flags(root / 'vulkanstorm-bin.vcxproj', config)
    elif platform == 'Linux':
        make = (root / 'CMakeFiles/vulkanstorm-bin.dir/flags.make').read_text(encoding='utf-8')
        flags = ' '.join(line for line in make.splitlines() if line.startswith(('CXX_DEFINES =', 'CXX_FLAGS =')))
    else:
        raise SystemExit(f'Unknown platform: {platform}')
    definitions = re.findall(r'(?:^|[;\s])(?:[-/]D)?(LL_RELEASE(?:_WITH_DEBUG_INFO|_FOR_DOWNLOAD)?)(?:=([^;\s]+))?(?=[;\s]|$)', flags)
    expected = {'LL_RELEASE', 'LL_RELEASE_FOR_DOWNLOAD' if config == 'Release' else 'LL_RELEASE_WITH_DEBUG_INFO'}
    # MSBuild emits a bare name for some /DNAME=1 definitions.
    if {key for key, _ in definitions} != expected or any(value not in ('', '1') for _, value in definitions):
        raise SystemExit(f'{platform} {config}: expected {sorted(expected)}, got {definitions}')
    print(f'{platform} {config} verified: ' + ' '.join(key + '=1' for key in sorted(expected)))


if __name__ == '__main__':
    verify(Path(sys.argv[1]), sys.argv[2], sys.argv[3])
