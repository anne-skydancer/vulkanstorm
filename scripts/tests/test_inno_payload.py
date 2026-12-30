# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026, Anne Skydancer (Vulkanstorm)
"""Check the installer payload against staged files, including excluded artifacts."""
from pathlib import Path
import tarfile
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'indra/newview'))
from viewer_manifest import Linux_x86_64_Manifest, Windows_x86_64_Manifest

class InnoPayloadTest(unittest.TestCase):
    def test_development_installer_name(self):
        manifest = object.__new__(Windows_x86_64_Manifest)
        manifest.args = dict(channel='Vulkanstorm-Development', version=['1', '0', '1', '123'],
                             viewer_flavor='hvk', avx2='ON')
        self.assertEqual(manifest.fs_installer_basename(), 'Vulkanstorm-Development_AVX2-1-0-1-123')
        self.assertEqual(manifest.final_exe(), 'Vulkanstorm-Development.exe')

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux archive requires GNU tar and find')
    def test_development_linux_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            stage = root / 'packaged'
            noise = stage / 'app_settings/clouds/cloud_noise.vkcn'
            noise.parent.mkdir(parents=True)
            noise.write_bytes(b'noise')
            manifest = Linux_x86_64_Manifest(dict(
                source=directory, artwork=directory, build=directory, dest=str(stage),
                channel='Vulkanstorm-Development', version=['1', '0', '1', '123'],
                architecture='x86_64', arch='x86_64', viewer_flavor='hvk', avx2='ON',
                buildtype='RelWithDebInfo', configuration='RelWithDebInfo'))
            manifest.actions = ['package']
            manifest.fs_save_breakpad_symbols = lambda _platform: None
            manifest.package_finish()
            name = 'Vulkanstorm-Development_AVX2-1-0-1-123'
            with tarfile.open(root / (name + '.tar.xz')) as archive:
                self.assertEqual(archive.getmember(name + '/app_settings/clouds/cloud_noise.vkcn').size, 5)
            self.assertTrue(noise.exists())

    def test_release_channel_without_qualifier(self):
        manifest = object.__new__(Windows_x86_64_Manifest)
        for channel, expected in [('Vulkanstorm', 'release'),
                                  ('Vulkanstorm-Release', 'release'),
                                  ('Vulkanstorm Beta', 'beta'),
                                  ('Vulkanstorm-Private', 'private')]:
            with self.subTest(channel=channel):
                manifest.args = {'channel': channel}
                self.assertEqual(manifest.channel_type(), expected)

    def test_only_manifest_files_ship_with_correct_nested_destinations(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'skins/ansastorm_modern').mkdir(parents=True)
            shipped = ['Vulkanstorm-Release.exe', 'skins/ansastorm_modern/colors.xml']
            for name in shipped + ['vulkanstorm-bin.pdb', 'stray-Setup.exe']:
                (root / name).write_bytes(b'fixture')
            manifest = object.__new__(Windows_x86_64_Manifest)
            manifest.get_dst_prefix = lambda: str(root)
            manifest.file_list = [('source', str(root / name)) for name in shipped + ['vulkanstorm-bin.pdb']]
            manifest.file_list += [('', str(root / 'stray-Setup.exe'))]
            commands = manifest.inno_file_commands()
            self.assertEqual(len(commands.splitlines()), 2)
            self.assertIn('DestDir: "{app}"', commands)
            self.assertIn('DestDir: "{app}\\skins\\ansastorm_modern"', commands)
            self.assertNotIn('.pdb', commands)
            self.assertNotIn('stray-Setup.exe', commands)

    def test_cloud_noise_file_is_read_only_and_replaceable(self):
        # the cloud noise file is read-only: Inno needs overwritereadonly (upgrades) and uninsremovereadonly
        # (uninstall); no other file gets these
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            names = ['app_settings/clouds/cloud_noise.vkcn', 'app_settings/other.xml']
            for name in names:
                (root / name).parent.mkdir(parents=True, exist_ok=True)
                (root / name).write_bytes(b'fixture')
            manifest = object.__new__(Windows_x86_64_Manifest)
            manifest.get_dst_prefix = lambda: str(root)
            manifest.file_list = [('source', str(root / name)) for name in names]
            lines = manifest.inno_file_commands().splitlines()
            self.assertEqual(len(lines), 2)
            noise = [line for line in lines if 'cloud_noise.vkcn' in line]
            other = [line for line in lines if 'cloud_noise.vkcn' not in line]
            self.assertEqual(len(noise), 1)
            self.assertIn('Flags: ignoreversion overwritereadonly uninsremovereadonly', noise[0])
            self.assertIn('Attribs: readonly', noise[0])
            self.assertIn(r'DestDir: "{app}\app_settings\clouds"', noise[0])
            self.assertTrue(other[0].endswith('Flags: ignoreversion'), other[0])

    def test_licence_texts_copy_beside_the_viewer(self):
        newview = Path(__file__).resolve().parents[2] / 'indra/newview'
        with tempfile.TemporaryDirectory() as directory:
            manifest = object.__new__(Windows_x86_64_Manifest)
            Windows_x86_64_Manifest.__init__(manifest, {
                'source': str(newview), 'artwork': str(newview),
                'build': str(newview), 'dest': directory})
            manifest.actions = ['copy']
            manifest.path_licence_texts()
            self.assertEqual(manifest.missing, [])
            root = Path(directory)
            self.assertEqual(sorted(p.name for p in root.iterdir()),
                             ['LGPL-2.1-license.txt', 'LICENSE.txt', 'NOTICE.md'])
            self.assertIn('Version 3, 29 June 2007', (root / 'LICENSE.txt').read_text())
            self.assertIn('Version 2.1, February 1999', (root / 'LGPL-2.1-license.txt').read_text())
            self.assertIn('GPL-3.0-or-later', (root / 'NOTICE.md').read_text(encoding='utf-8'))

if __name__ == '__main__':
    unittest.main()
