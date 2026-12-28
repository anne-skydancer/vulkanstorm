# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Check that every bundled third-party library ships its notice and no unshipped one does.

With no arguments, run the source checks. Pass a staged viewer directory to
also check licenses/ and licenses.txt against its build's CMakeCache.txt.
For a detached package use <staged dir> --neoj2k=off|on|static.
"""
from pathlib import Path
import argparse
import os
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
NEWVIEW = ROOT / 'indra/newview'
sys.path.insert(0, str(NEWVIEW))
from licence_texts import (PACKAGE_LICENCES_NOT_SHIPPED, PACKAGE_ROOT_LICENCES,
                           package_licence_files)

# Leave unittest's own arguments alone, including discovery and test selectors.
STAGED = None
NEOJ2K = None
if len(sys.argv) > 1 and not sys.argv[1].startswith('-') and Path(sys.argv[1]).is_dir():
    STAGED = Path(sys.argv.pop(1)).resolve()
    parser = argparse.ArgumentParser(add_help=False, allow_abbrev=False)
    parser.add_argument('--neoj2k', choices=('off', 'on', 'static'))
    options, remaining = parser.parse_known_args()
    sys.argv[1:] = remaining
    NEOJ2K = options.neoj2k

# Texts of components Vulkanstorm never ships (doc/licensing.md, "Off in our builds").
UNSHIPPED_WORDS = ('Kakadu', 'KDU', 'Vivox', 'FMOD', 'Havok', 'BugSplat', 'Discord',
                   'Logitech', 'FontShop', 'SSLeay', 'JPEG Library 6b', 'JPEG2000 License',
                   'xmlrpc-epi', 'ELFIO')
# Licence field values of autobuild.xml packages that are not free software.
PROPRIETARY = {'Proprietary', 'internal', 'havok', 'fmod', 'Kakadu', 'discord_sdk'}


def neoj2k_enabled(stage, mode=None):
    """Match CMake's USE_NEOJ2K independently of what the manifest staged."""
    # Windows and Linux stage under <build>/newview[/<configuration>].
    for folder in (stage, stage.parent, stage.parent.parent):
        cache = folder / 'CMakeCache.txt'
        if not cache.is_file():
            continue
        for line in cache.read_text(encoding='utf-8').splitlines():
            if line.startswith('USE_NEOJ2K:BOOL='):
                value = line.partition('=')[2].strip().upper()
                if value in {'ON', 'YES', 'TRUE', 'Y', '1'}:
                    enabled = True
                elif value in {'OFF', 'NO', 'FALSE', 'N', '0'}:
                    enabled = False
                else:
                    raise ValueError(f'Invalid USE_NEOJ2K value in {cache}: {value!r}')
                if mode is not None and enabled != (mode != 'off'):
                    raise ValueError(f'--neoj2k={mode} disagrees with USE_NEOJ2K in {cache}')
                return enabled
        raise ValueError(f'Missing USE_NEOJ2K in {cache}')
    if mode is None:
        raise ValueError('No CMakeCache.txt for this stage. Supply --neoj2k=off, on or static.')
    return mode != 'off'


def check_neoj2k_notice(stage, mode=None):
    notice = stage / 'licenses' / 'neoj2k.txt'
    if neoj2k_enabled(stage, mode):
        if not notice.is_file() or not notice.stat().st_size:
            raise AssertionError(f'neo-j2k enabled but notice missing or empty: {notice}')
    elif notice.exists():
        raise AssertionError(f'neo-j2k disabled but stale notice present: {notice}')


def installables():
    """{package: (licence, licence file path)} from autobuild.xml."""
    def to_dict(element):
        kids = list(element)
        return {kids[i].text: kids[i + 1] for i in range(0, len(kids), 2)}
    top = to_dict(ET.parse(ROOT / 'autobuild.xml').getroot().find('map'))
    out = {}
    for name, value in to_dict(top['installables']).items():
        fields = to_dict(value)
        licence = fields.get('license')
        licence_file = fields.get('license_file')
        out[name] = (licence.text if licence is not None else None,
                     licence_file.text if licence_file is not None else None)
    return out


class NoticeTextTest(unittest.TestCase):
    def read(self, name):
        return (NEWVIEW / name).read_text(encoding='utf-8')

    def test_no_text_of_an_unshipped_component(self):
        for name in ('licenses-win32.txt', 'licenses-linux.txt'):
            text = self.read(name)
            for word in UNSHIPPED_WORDS:
                with self.subTest(file=name, word=word):
                    self.assertNotIn(word, text)

    def test_openjpeg_bsd2_notice_with_clause_2(self):
        for name in ('licenses-win32.txt', 'licenses-linux.txt'):
            text = self.read(name)
            with self.subTest(file=name):
                self.assertIn('OpenJPEG License', text)
                self.assertIn('Universite catholique de Louvain', text)
                self.assertIn('2. Redistributions in binary form must reproduce the above copyright', text)

    def test_libjpeg_turbo_replaces_libjpeg_6b(self):
        for name in ('licenses-win32.txt', 'licenses-linux.txt'):
            text = self.read(name)
            with self.subTest(file=name):
                self.assertIn('libjpeg-turbo', text)
                self.assertIn('Independent JPEG Group', text)

    def test_openssl_is_apache_not_the_1x_licence(self):
        for name in ('licenses-win32.txt', 'licenses-linux.txt'):
            text = self.read(name)
            with self.subTest(file=name):
                self.assertIn('Apache License, Version 2.0', text)
                self.assertNotIn('This product includes cryptographic software written by Eric Young', text)


class ManifestListTest(unittest.TestCase):
    def test_every_installed_notice_is_copied_except_the_unshipped(self):
        with tempfile.TemporaryDirectory() as d:
            names = ['openjpeg.txt', 'libjpeg-turbo.txt', 'kdu.txt', 'havok.txt', 'soloud.txt', 'neoj2k.txt',
                     'fmodstudio.txt', 'BUGSPLAT_LICENSE.txt', 'curl-buildinfo.json', 'zlib-ng.txt']
            for name in names:
                Path(d, name).write_text('x')
            os.mkdir(os.path.join(d, 'sub.txt'))
            self.assertEqual(package_licence_files(d),
                             ['libjpeg-turbo.txt', 'openjpeg.txt', 'zlib-ng.txt'])

    def test_neoj2k_notice_follows_build_configuration(self):
        with tempfile.TemporaryDirectory() as directory:
            build = Path(directory)
            stage = build / 'newview' / 'Release'
            notice = stage / 'licenses' / 'neoj2k.txt'
            notice.parent.mkdir(parents=True)
            cache = build / 'CMakeCache.txt'
            for enabled, static in (('ON', 'ON'), ('ON', 'OFF'), ('OFF', 'ON')):
                with self.subTest(enabled=enabled, static=static):
                    cache.write_text(f'USE_NEOJ2K:BOOL={enabled}\nNEOJ2K_STATIC:BOOL={static}\n')
                    notice.write_text('neo-j2k')
                    if enabled == 'ON':
                        check_neoj2k_notice(stage)
                        notice.unlink()
                        with self.assertRaisesRegex(AssertionError, 'missing'):
                            check_neoj2k_notice(stage)
                    else:
                        with self.assertRaisesRegex(AssertionError, 'stale'):
                            check_neoj2k_notice(stage)
                        notice.unlink()
                        check_neoj2k_notice(stage)

    def test_detached_stage_needs_an_explicit_codec(self):
        with tempfile.TemporaryDirectory() as directory:
            stage = Path(directory) / 'newview' / 'Release'
            with self.assertRaisesRegex(ValueError, 'CMakeCache'):
                neoj2k_enabled(stage)
            self.assertTrue(neoj2k_enabled(stage, 'static'))
            self.assertTrue(neoj2k_enabled(stage, 'on'))
            self.assertFalse(neoj2k_enabled(stage, 'off'))

    def test_manifest_stages_the_package_notices_on_every_platform(self):
        manifest = (NEWVIEW / 'viewer_manifest.py').read_text(encoding='utf-8')
        # Text check: the loop is called once, in ViewerManifest.construct (common to all platforms).
        self.assertEqual(manifest.count('package_licence_files('), 1)
        self.assertIn('PACKAGE_ROOT_LICENCES', manifest)

    def test_autobuild_licence_files_are_all_covered(self):
        root_names = set(PACKAGE_ROOT_LICENCES)
        for name, (licence, path) in installables().items():
            if path is None:
                continue
            base = path.split('/')[-1]
            with self.subTest(package=name):
                if licence in PROPRIETARY:
                    # A proprietary notice is never staged.
                    self.assertTrue(base in PACKAGE_LICENCES_NOT_SHIPPED or not base.endswith('.txt'),
                                    f'{name}: proprietary {base} would be shipped')
                elif base in PACKAGE_LICENCES_NOT_SHIPPED:
                    pass  # an off-by-default option: explicit in licence_texts.py
                else:
                    # staged by the *.txt rule, the root list, or the LGPL text (viewer-manager)
                    self.assertTrue(base.endswith('.txt') and (path.startswith('LICENSES/') or base in root_names)
                                    or name == 'viewer-manager',
                                    f'{name}: {path} is not staged by the manifest')

    def test_unshipped_names_are_not_listed_as_shipped(self):
        self.assertFalse(set(PACKAGE_ROOT_LICENCES) & PACKAGE_LICENCES_NOT_SHIPPED)


@unittest.skipUnless(STAGED, 'no staged folder given')
class StagedTest(unittest.TestCase):
    def test_staged_licenses(self):
        lic = STAGED / 'licenses'
        have = {p.name for p in lic.iterdir()}
        # The generic copy exclusions include notices staged by separate manifest rules.
        check_neoj2k_notice(STAGED, NEOJ2K)
        separate = {'neoj2k.txt', 'soloud.txt', 'soloud-miniaudio.txt', 'ru_ru-dictionary-license.txt'}
        for banned in PACKAGE_LICENCES_NOT_SHIPPED - separate:
            self.assertNotIn(banned, have)
        for needed in ('openjpeg.txt', 'libjpeg-turbo.txt', 'openssl.txt', 'zlib-ng.txt', 'curl.txt',
                       'mikktspace.txt', 'vulkan_gltf.txt'):
            self.assertIn(needed, have)
        text = (STAGED / 'licenses.txt').read_text(encoding='utf-8')
        for word in UNSHIPPED_WORDS:
            self.assertNotIn(word, text)
        self.assertIn('OpenJPEG License', text)


if __name__ == '__main__':
    unittest.main()
