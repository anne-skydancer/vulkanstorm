# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the exact reference distribution without installing or starting the viewer.

Only names, counts and identities leave this process. No extracted shaders or
programs are written to disk. Run from the checkout root with a local package.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

from inventory import ORACLE, ROOT, TAG, git

PACKAGE = 'faac17c3507e14f9a26f6cec2568df00b7e93a8af792522f72b4a4421236b0f0'
VIEWER = 'c3a3b5483b9778aa64b2cb48f7e61e5aafa1c2550a04b14a9740e97c4a2bfb6e'
VERSION = '7.2.5.81788'
PREFIX = 'app_settings/shaders/'


def file_hash(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024*1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def blob(data):
    return hashlib.sha1(f'blob {len(data)}\0'.encode('ascii') + data, usedforsecurity=False).hexdigest()


def check_package(path, archive_tool):
    if file_hash(path) != PACKAGE:
        raise ValueError('package differs from the signed reference')
    if git('rev-parse', TAG+'^{commit}') != [ORACLE]:
        raise ValueError('reference tag drift')
    expected = {}
    for entry in git('ls-tree', '-r', ORACLE+':indra/newview/app_settings/shaders'):
        meta, name = entry.split('\t', 1)
        expected[name] = meta.split()[2]

    def archive(mode, *selection):
        return subprocess.check_output(
            [archive_tool, mode, '-ba', '-slt' if mode=='l' else '-so',
             str(path.resolve()), *selection], timeout=120)

    info = json.loads(archive('x', 'build_data.json'))
    if (info['Channel Base'], info['Platform'], info['Address Size'], info['Version']) != (
            'Firestorm', 'win', 64, VERSION):
        raise ValueError('wrong distribution')
    if hashlib.sha256(archive('x', info['Executable'])).hexdigest() != VIEWER:
        raise ValueError('executable mismatch')

    selection = ('app_settings/shaders/*', '-r')
    records = archive('l', *selection).decode('utf8').replace('\r\n','\n').strip().split('\n\n')
    contents = archive('x', *selection)
    seen = set()
    offset = exact = normalized = 0
    for record in records:
        meta = dict(line.split(' = ', 1) for line in record.splitlines() if ' = ' in line)
        path_in_package = meta['Path'].replace('\\','/')
        name = path_in_package.removeprefix(PREFIX)
        if name == path_in_package or name in seen or name not in expected:
            raise ValueError('unexpected or duplicate shader path '+name)
        seen.add(name)
        size = int(meta['Size'])
        data = contents[offset:offset+size]
        offset += size
        if blob(data) == expected[name]:
            exact += 1
        elif blob(data.replace(b'\r\n', b'\n')) == expected[name]:
            normalized += 1
        else:
            raise ValueError('non-EOL shader mismatch or archive stream order changed at '+name)
    if offset != len(contents) or seen != set(expected) or len(seen) != 224:
        raise ValueError('reference coverage mismatch')
    return dict(spdx='GPL-3.0-or-later', source=ORACLE, tag=TAG, version=VERSION,
                channel=info['Channel'], installer_sha256=PACKAGE, binary_sha256=VIEWER,
                shader_paths=len(seen), byte_identical=exact, only_crlf_difference=normalized)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package', type=Path)
    parser.add_argument('--seven-zip', default='7z')
    args = parser.parse_args()
    result = check_package(args.package, args.seven_zip)
    if result != json.loads((ROOT/'evidence'/'firestorm-windows.json').read_text(encoding='utf-8')):
        raise ValueError('reference distribution differs from the recorded evidence')
    print(json.dumps(result, indent=2))
