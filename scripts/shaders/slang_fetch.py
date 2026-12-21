# SPDX-License-Identifier: GPL-3.0-or-later
"""Install the pinned shader compiler in .fixture-tmp and print its bin directory.

The viewer never needs the compiler. To work offline, pass --archive PATH to
the release archive for this platform. The same SHA-256 check applies.
"""
import argparse
import hashlib
import json
from pathlib import Path
import platform
import shutil
import subprocess
import tarfile
import tempfile
import time
import urllib.request
import zipfile


ROOT = Path(__file__).resolve().parents[2]
PIN = Path(__file__).with_name('slang_pin.json')


def download(url, archive):
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=60) as response, archive.open('wb') as out:
                shutil.copyfileobj(response, out)
            return
        except OSError:
            if attempt == 2:
                raise
            time.sleep(2 ** attempt)


def unpack(archive, dest, windows):
    # Omit the thousands of documentation files. Retain the compiler, its
    # runtime modules and all licence files on both platforms.
    if windows:
        with zipfile.ZipFile(archive) as z:
            members = [name for name in z.namelist() if not name.startswith('share/')]
            for name in members:
                if not (dest / name).resolve().is_relative_to(dest.resolve()):
                    raise ValueError(f'Archive path escapes the compiler directory: {name}')
            z.extractall(dest, members=members)
    else:
        with tarfile.open(archive, 'r:gz') as tar:
            members = (item for item in tar if item.name.partition('/')[0] != 'share')
            tar.extractall(dest, members=members, filter='data')


def check_version(folder, version, windows):
    exe = folder / 'bin' / ('slangc.exe' if windows else 'slangc')
    result = subprocess.check_output([exe, '-version'], stderr=subprocess.STDOUT, text=True, timeout=30)
    if result.strip() != version:
        raise ValueError(f'Expected Slang {version}, got {result.strip()} from {exe}')


def fetch(archive=None):
    pin = json.loads(PIN.read_text(encoding='utf-8'))
    arch = platform.machine().lower()
    key = platform.system().lower() + '-' + ('x86_64' if arch == 'amd64' else arch)
    if key not in pin['platforms']:
        raise SystemExit(f'No pinned release for {key}')
    entry = pin['platforms'][key]
    windows = key == 'windows-x86_64'
    parent = ROOT / '.fixture-tmp' / 'shader-tools'
    target = parent / (key + '-' + entry['sha256'])
    parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent) as temp:
        if archive is None and not target.exists():
            archive = Path(temp) / 'release'
            download(entry['url'], archive)
        if archive is not None:
            with archive.open('rb') as src:
                if hashlib.file_digest(src, 'sha256').hexdigest() != entry['sha256']:
                    raise SystemExit(f'Wrong SHA-256 for {archive}')
        if not target.exists():
            staging = Path(temp) / 'unpacked'
            unpack(archive, staging, windows)
            check_version(staging, pin['version'], windows)
            staging.rename(target)
    check_version(target, pin['version'], windows)
    return target / 'bin'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive', type=Path, help='Use a local release archive instead of downloading')
    print(fetch(parser.parse_args().archive))
