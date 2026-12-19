# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline launch regression. Never starts the viewer or uses a saved profile."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import Mock, patch

import observe
from quality_work import FIELDS
import schedule_capture as capture
import receiver_check
from schedule_walk import COUNTERS


class QualityPolicy(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=observe.TEMP)
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.receipt = self.folder/'fixture.json'

    def test_environment(self):
        flags = ('VKSTORM_EXTRACT','VKSTORM_SCHEDULE','VKSTORM_WHOLE',
                 'VKSTORM_AVATAR_PROBE','VKSTORM_GEOMETRY')
        with patch.dict(os.environ,dict.fromkeys(flags,'1')), patch('subprocess.Popen') as popen:
            observe.launch(observe.QUALITY,self.folder/'direct')
            direct = popen.call_args.kwargs['env']
            self.assertTrue(all(k not in direct for k in flags))
            observe.launch(observe.QUALITY,self.folder/'capture',recording=self.folder/'packets',
                           avatar=True,world=True)
            recorded = popen.call_args.kwargs['env']
            self.assertEqual(recorded['VKSTORM_SCHEDULE'],'3')
            self.assertEqual(recorded['VKSTORM_WHOLE'],'1')
            self.assertNotEqual(direct['APPDATA'],recorded['APPDATA'])
        # Exercise the viewer's C++ admission code, including a historical
        # bounded diagnostic flag accidentally inherited by a regular start.
        for env in [direct,recorded,*(dict(direct,VKSTORM_SCHEDULE=v) for v in ('1','2','0','bad'))]:
            p = subprocess.run([observe.TEMP/'schedule_test.exe'],env=env,capture_output=True,
                               text=True,check=True)
            self.assertIn('324 faces, 20736 caster visits, 0 fallback',p.stdout)

    def test_reuse_upload_probe_isolation(self):
        test = 'VKSTORM_TEST_RIGGED_UPLOAD'
        with patch.dict(os.environ,{test:'1'}), patch('subprocess.Popen') as popen:
            for world in (False,True):
                for record in (False,True):
                    name = f'case-{int(world)}-{int(record)}'
                    observe.launch(observe.REUSE,self.folder/name,world=world,avatar=record,
                                   recording=self.folder/(name+'-packets') if record else None)
                    env = popen.call_args.kwargs['env']
                    self.assertEqual(env.get(test),'1' if record and not world else None)
                    self.assertEqual(env.get('VKSTORM_SCHEDULE'),'3' if record else None)

    def test_login_gate(self):
        pin = dict(binary_sha256='fixture',filter_sha256='filter',
                   previous_sha256='previous',world_vertex_sha256='vertex')
        base = dict(**pin,current_pose=True,frames=[{}]*6,goodbye=True,exit=0,
                    failed_binary_loads=0,cache_files=1)
        for i in range(2):
            run = self.folder/str(i)
            data = run/'packets'
            data.mkdir(parents=True)
            (data/'whole.bin').write_bytes(b'M1WA\x01\0\0\0')
            (data/'layouts.bin').write_bytes(b'')
            fields = ('display','frame','mode','cpu_ms','full',*COUNTERS,*FIELDS)
            (data/'schedule.csv').write_text(','.join(fields)+'\n',encoding='ascii')
            for n in range(5):
                (data/f'{n}.m1').write_bytes(bytes([n]))
            obs = dict(**base,capture='quality',recording=True,cache_metadata_read=bool(i))
            (run/'observation.json').write_text(json.dumps(obs))
        direct = self.folder/'direct/observation.json'
        direct.parent.mkdir()
        with patch.object(capture,'identity',return_value=pin), \
             patch.object(capture,'evidence',return_value=self.receipt):
            # Two successful recorded startups alone must never pass again.
            with self.assertRaises(FileNotFoundError):
                capture.qualify(self.folder,quality=True)
            regular = dict(base,capture='direct',recording=False)
            for bad in (dict(regular,current_pose=False),dict(regular,recording=True),
                        dict(regular,binary_sha256='other')):
                direct.write_text(json.dumps(bad))
                with self.assertRaises(ValueError):
                    capture.qualify(self.folder,quality=True)
            self.assertFalse(self.receipt.exists())
            direct.write_text(json.dumps(regular))
            capture.qualify(self.folder,quality=True)
            self.assertTrue(json.loads(self.receipt.read_bytes())['direct_current_pose'])

    def test_offline_preflight_does_not_launch(self):
        with patch.object(capture,'evidence',return_value=self.receipt), \
             patch.object(capture,'quality_build',return_value={'binary_sha256':'test'}), \
             patch('subprocess.Popen') as popen:
            capture.quality_preflight()
            popen.assert_not_called()

    def test_isolated_failed_start(self):
        proc = Mock()
        proc.poll.return_value = None
        log = self.folder/'APPDATA/test/logs/Vulkanstorm.log'
        log.parent.mkdir(parents=True)
        log.write_bytes(b'OSMessageBox: We are sorry, but Vulkanstorm has crashed')
        with self.assertRaises(RuntimeError):
            observe.finish_prelogin(proc,self.folder,None)
        proc.terminate.assert_called_once()
        proc.wait.assert_called_once()
        proc.reset_mock()
        log.write_bytes(b'STATE_LOGIN_WAIT --> STATE_LOGIN_CLEANUP')
        observe.finish_prelogin(proc,self.folder,None)
        proc.terminate.assert_not_called()

    def test_receiver_prelogin_environment(self):
        with patch('subprocess.Popen') as popen:
            for record in (False,True):
                observe.launch(observe.RECEIVER,self.folder/'private',avatar=record,
                               recording=self.folder/'record' if record else None)
                kwargs = popen.call_args.kwargs
                self.assertEqual(kwargs['env'].get('VKSTORM_SCHEDULE'),'3' if record else None)
                args = popen.call_args.args[0]
                self.assertNotIn('--loginuri',args)
                self.assertEqual(args[args.index('--loginpage')+1],'about:blank')
                self.assertEqual(args[args.index('AutoLogin')+1],'FALSE')

    def test_conflicting_layouts(self):
        layout = """class LLPipeline [sizeof = 78144] {
          data +0x12d6c [sizeof=1] bool mInitialized
          data +0x12d6d [sizeof=1] bool mShadersLoaded
          class LLProjectorShadows [sizeof = 648] {
        """
        self.assertEqual(receiver_check.layouts(layout)['mInitialized'],0x12d6c)
        for conflict in ('class LLProjectorShadows [sizeof = 1352]',
                         'data +0x1302c [sizeof=1] bool mInitialized'):
            with self.assertRaises(ValueError):
                receiver_check.layouts(layout+conflict)


if __name__=='__main__':
    unittest.main()
