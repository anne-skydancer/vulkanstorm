#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Install the pinned LLVM tools in the runner's temp directory, without changing its SDK."""
from compression import zstd
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
from urllib.parse import quote


def install(platform, compiler):
    pin = json.loads(Path('.github/build-platforms.json').read_text(encoding='utf-8'))['_llvm']
    version = pin['version']
    if not re.fullmatch(r'\d+\.\d+\.\d+', version):
        sys.exit(f'Invalid LLVM version {version!r}')
    major = version.split('.')[0]
    if (platform, compiler) == ('windows', 'ClangCL'):
        name = f'clang+llvm-{version}-x86_64-pc-windows-msvc'
        tools = {'clang-cl.exe', 'lld-link.exe', 'llvm-lib.exe', 'llvm-mt.exe',
                 'llvm-ar.exe', 'llvm-ranlib.exe', 'llvm-rc.exe', 'llvm-bcanalyzer.exe'}
        drivers = ('clang-cl.exe', 'lld-link.exe')
    elif (platform, compiler) == ('linux', 'clang'):
        name = f'LLVM-{version}-Linux-X64'
        tools = {'clang', f'clang-{major}', 'clang++', 'ld.lld', 'lld', 'llvm-ar', 'llvm-ranlib',
                 'llvm-bcanalyzer'}
        drivers = ('clang', 'clang++', 'ld.lld', 'llvm-ar', 'llvm-ranlib')
    else:
        sys.exit(f'Unsupported platform/compiler: {platform}/{compiler}')

    temp = Path(os.environ['RUNNER_TEMP'])
    root = temp / name
    archive = temp / f'{name}.tar.zst'
    url = f'https://github.com/llvm/llvm-project/releases/download/llvmorg-{version}/{quote(archive.name)}'
    if not archive.is_file():
        subprocess.run(['curl', '-fsSL', '--retry', '4', '--retry-all-errors', '-o', archive, url], check=True)
    with archive.open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != pin[f'{platform}_sha256']:
            sys.exit(f'Wrong SHA-256 for {archive.name}')

    # LLVM uses a larger Zstd window than the default. Extract just the drivers,
    # their symlink targets and Clang resource files, leaving target runtimes to the sysroot.
    members = {f'{name}/bin/{tool}' for tool in tools}
    options = {zstd.DecompressionParameter.window_log_max: 31}
    with zstd.ZstdFile(archive, options=options) as stream, \
            tarfile.open(fileobj=stream, mode='r|', bufsize=1024**2) as package:
        for item in package:
            if item.name in members or item.name.startswith(f'{name}/lib/clang/{major}/'):
                package.extract(item, temp, filter='data')
    archive.unlink()
    for tool in tools:
        if not (root / 'bin' / tool).is_file():
            sys.exit(f'Missing LLVM tool: {tool}')
    for tool in drivers:
        output = subprocess.check_output([root / 'bin' / tool, '--version'], text=True)
        if not re.search(rf'\b{re.escape(version)}(?![.\w-])', output):
            sys.exit(f'Expected {tool} {version}, got {output}')
        print(tool, output.splitlines()[0])

    env = {'VKSTORM_LLVM_ROOT': root, 'VKSTORM_LLVM_VERSION': version}
    if platform == 'windows':
        env.update(LLVMInstallDir=root, LLVMToolsVersion=version)
    else:
        env.update(CC=root / 'bin/clang', CXX=root / 'bin/clang++')
    with open(os.environ['GITHUB_ENV'], 'a', encoding='utf-8') as f:
        for key, value in env.items():
            print(f'{key}={value}', file=f)
    with open(os.environ['GITHUB_PATH'], 'a', encoding='utf-8') as f:
        print(root / 'bin', file=f)
    with open(os.environ['GITHUB_STEP_SUMMARY'], 'a', encoding='utf-8') as f:
        print(f'{platform}: {compiler} and LLD {version} from {archive.name} (SHA-256 verified)', file=f)


if __name__ == '__main__':
    install(*sys.argv[1:])
