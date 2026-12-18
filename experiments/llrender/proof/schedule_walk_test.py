# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic phased M1WA walks. Exercise real packet readers, no viewer or meshes."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from light_layouts import FACE, HEADER
from schedule_walk import analyse
from whole_events_test import clocks, scene
from whole_report_test import MAGIC


class Walk(unittest.TestCase):
    def setUp(self):
        private = tempfile.TemporaryDirectory()
        self.addCleanup(private.cleanup)
        self.folder = Path(private.name)
        self.packets = self.folder/'packets'
        self.packets.mkdir()

    def prepare(self,modes,payload,steps=None,times=None,overrides=None,samples=()):
        times = times or [40*i for i in range(len(modes))]
        self.assertEqual(len(times),len(modes))
        angles = clocks(times,steps=steps)
        layouts = bytearray(b'M1LT\x01\0\0\0')
        lines = ['display,frame,mode,lamps,faces,selected,fallback,restored,draws,cpu_ms,stale,gpu_ms,extra']
        for d,(mode,t) in enumerate(zip(modes,times),1):
            struct.pack_into('<I',angles,12+944*d-24,1)
            if d in samples:
                struct.pack_into('<I',angles,12+944*(d-1)+40,1)
            layouts += HEADER.pack(d,1000+t,t,t+1,1,0)+FACE.pack(77,0,512,1.,1.)
            values = [d,d+30,mode,1,1,1,0,1,3,1.25,0,.625,'private-value']
            for idx,n in (overrides or {}).get(d,{}).items():
                values[idx] = n
            lines.append(','.join(map(str,values)))
        (self.packets/'angles.bin').write_bytes(angles)
        (self.packets/'layouts.bin').write_bytes(layouts)
        (self.packets/'whole.bin').write_bytes(MAGIC+b''.join(payload))
        (self.packets/'schedule.csv').write_text('\n'.join(lines)+'\n',encoding='utf-8')

    def test_multiple_phase_warmups_and_motion(self):
        modes = ['missing']+['measure']*3+['timing']*9+['measure']*3+['timing']*7
        # 10->11, 11->12, 12->13 and 22->23 are the only timing intervals.
        self.prepare(modes,[scene(d) for d in (2,3,4,14,15,16)],
                     steps={11:.012,12:.012,13:.012,23:.024},
                     times=[40*i for i in range(22)]+[22*40+10],
                     overrides={10:{11:-1},11:{11:0},22:{9:2.75,11:2},3:{11:-1}})
        result = analyse(self.folder)
        self.assertNotIn('private-value',json.dumps(result,allow_nan=False))
        self.assertEqual(result['phases']['missing']['displays'],1)
        self.assertEqual(result['phases']['measure']['cost']['gpu_unavailable'],1)
        self.assertEqual(result['measurement']['missing'],0)
        self.assertEqual(result['measurement']['gaps'],1)
        self.assertEqual(result['whole']['triplets']['eligible'],2)
        self.assertEqual(result['whole']['temporal']['excluded'],{'display_gap':1})
        t = result['timing']
        self.assertEqual(t['excluded'],dict(warmup=10,mode_change=1,terminal=1))
        self.assertEqual(t['all']['intervals'],4)
        self.assertEqual(t['all']['median_p95_scene']['projectors'],[1,1])
        self.assertEqual(t['all']['gpu_samples'],3)
        self.assertEqual(t['moving']['gpu_unavailable'],1)
        self.assertEqual(t['moving']['median_p95_gpu_ms'],[2,2])
        self.assertEqual(t['slower']['intervals'],2)
        self.assertEqual(t['moving']['median_p95_cpu_ms'],[2,2.675])
        self.assertEqual(t['moving']['aggregate_fps'],22.222)
        self.assertEqual(t['moving']['median_p95_ms'],[45,49.5])
        self.assertEqual(t['moving']['over_budget'],{'25':1,'30':2,'35':2})

    def test_planned_window_keeps_complete_intervals(self):
        self.prepare(['measure']+['timing']*9,[scene(1)],steps={8:.03,9:.06,10:.09},
                     times=[0]+[180000-40*i for i in range(6,-3,-1)])
        t = analyse(self.folder)['timing']
        self.assertEqual(t['moving']['intervals'],3)
        self.assertEqual(t['planned_moving']['intervals'],1)
        self.assertEqual(t['planned_all']['elapsed_ms'],40)

    def test_dense_flash_exact_half_deltas_and_no_omissions(self):
        self.prepare(['measure']*3,[scene(1,refreshed=0),scene(2,.125,refreshed=0,flags=3),
                                    scene(3,.249,refreshed=0)])
        r = analyse(self.folder)
        for zone,area in [('whole',400),('back_projection',180)]:
            s = r[zone]
            self.assertEqual(s['no_omission']['paired_pixels'],3*area)
            self.assertEqual(s['paired']['unequal_pixels'],2*area)
            self.assertEqual(s['paired']['brighter'],area)
            self.assertEqual(s['paired']['affected_overlap_pixels'],area)
            self.assertEqual(s['paired']['darker'],0)
            self.assertEqual(s['triplets']['cuts']['0.01']['live'],1)
            self.assertEqual(s['triplets']['cuts']['0.01']['estimated'],0)
            self.assertEqual(s['stable_mask_triplets']['eligible'],0)
        self.assertIsNone(r['timing'])

    def test_motion_cut_counts_full_visible_regions(self):
        self.prepare(['measure']*4,[scene(1),scene(2,.125),scene(3,.125),scene(4)],
                     steps={2:.012,3:.012,4:.013})
        result = analyse(self.folder)
        for key,pixels in [('whole',400),('back_projection',180)]:
            moving=result[key]['moving_without_skips']
            self.assertEqual(moving['paired_pixels'],pixels)
            self.assertEqual(moving['brighter'],pixels)
            self.assertEqual(result[key]['without_skips']['paired_pixels'],pixels*4)

    def test_baseline_without_schedule_positive_control(self):
        self.prepare(['measure']*4,[scene(1,refreshed=0),scene(2,.5),scene(3),scene(4,.25,view=-1)])
        (self.packets/'schedule.csv').unlink()
        r = analyse(self.folder)
        self.assertTrue(r['measurement_only_baseline'])
        self.assertIsNone(r['stale_tiles'])
        self.assertIsNone(r['timing'])
        self.assertEqual(r['measurement']['control_drift'],0)
        self.assertEqual(r['whole']['no_refresh']['paired_pixels'],400)
        self.assertEqual(r['whole']['paired']['darker'],400)
        self.assertEqual(r['back_projection']['view_displays'],3)
        self.assertEqual(r['back_projection']['stable_mask_triplets']['cuts']['0.01']['live'],1)
        self.assertEqual(r['back_projection']['stable_mask_triplets']['cuts']['0.01']['estimated'],0)

    def test_measurement_hole_skip_alpha_only_and_stale(self):
        self.prepare(['measure']*7,[scene(1,skip=2,level=.125),scene(2),scene(3),scene(5,coords=[]),
                                    scene(6,flags=2),scene(7,lamps=0)],overrides={4:{10:3}})
        r = analyse(self.folder)
        self.assertEqual(r['stale_tiles'],3)
        self.assertEqual(r['stale_displays'],1)
        self.assertEqual(r['measurement']['missing'],1)
        self.assertEqual(r['measurement']['skipped_lamps'],2)
        self.assertEqual(r['whole']['paired']['paired_displays'],3)
        self.assertEqual(r['whole']['without_skips']['paired_displays'],2)
        self.assertEqual(r['whole']['triplets']['eligible'],0)
        self.assertEqual(r['whole']['visible_displays'],5)

    def test_geometry_only_without_pool_pass(self):
        self.prepare(['missing','measure'],[scene(1,lamps=0),scene(2)])
        r = analyse(self.folder)
        self.assertEqual(r['measurement']['ignored_missing_mode_rows'],1)
        self.assertEqual(r['measurement']['missing'],0)
        self.assertEqual(r['whole']['view_displays'],1)
        self.prepare(['missing','measure'],[scene(1),scene(2)])
        with self.assertRaisesRegex(ValueError,'non-measurement'):
            analyse(self.folder)

    def test_detailed_admission_ledger(self):
        self.prepare(['measure'],[scene(1)])
        path = self.packets/'schedule.csv'
        header = 'display,frame,mode,lamps,faces,selected,fallback,restored,draws,cpu_ms,stale,' \
                 'gpu_ms,groups,invalid,rollbacks,by_time,by_count,churn\n'
        # Header from scene() has ran=24, waiting=59, capped=1.
        path.write_text(header+'1,31,measure,42,83,24,59,3,48,1.25,0,1.0,12,2,1,31,24,15\n')
        totals = analyse(self.folder)['phases']['measure']['totals']
        self.assertEqual(totals['by_time'],31)
        self.assertEqual(totals['rollbacks'],1)
        path.write_text(header+'1,31,measure,42,83,24,59,3,48,1.25,0,1.0,12,2,0,31,24,15\n')
        with self.assertRaisesRegex(ValueError,'admission totals'):
            analyse(self.folder)
        path.write_text(header+'1,31,measure,42,83,24,59,3,48,2.50,0,1.0,12,2,1,31,24,15\n')
        with self.assertRaisesRegex(ValueError,'diagnostic header'):
            analyse(self.folder)

    def test_exclude_mesh_sample_and_viewer_gaps_keep_stalls(self):
        self.prepare(['timing']*9,[],samples=(6,),times=[40*i for i in range(8)]+[900],
                     overrides={8:{1:39},9:{1:40}})
        t = analyse(self.folder)['timing']
        self.assertEqual(t['excluded'],dict(warmup=5,mesh_sample=1,viewer_frame_gap=1,terminal=1))
        self.assertEqual(t['all']['max_ms'],620)
        self.assertIsNone(t['moving']['aggregate_fps'])
        self.assertEqual(t['all']['over_budget']['25'],1)

    def test_reject_inconsistent_schedule(self):
        for idx,value in ((0,2),(1,499),(2,'timing'),(2,'unknown'),(8,145),(9,'inf'),(10,-1),(11,'nan')):
            with self.subTest(field=idx,value=value):
                self.prepare(['measure'],[scene(1)],overrides={1:{idx:value}})
                with self.assertRaises(ValueError):
                    analyse(self.folder)

    def test_candidate_cli_requires_clean_scheduler_and_complete_pair(self):
        script = Path(__file__).with_name('schedule_walk.py')
        output = self.folder/'summary.json'
        def verify():
            return subprocess.run([sys.executable,'-B',str(script),str(self.folder),'--output',str(output)],
                                  text=True,capture_output=True)
        self.prepare(['measure'],[scene(1)],overrides={1:{8:144}})
        result = verify()
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(json.loads(output.read_bytes())['phases']['measure']['totals']['draws'],144)
        self.prepare(['measure'],[scene(1)],overrides={1:{10:1}})
        self.assertIn('stale dynamic tiles',verify().stderr)
        self.prepare(['measure'],[scene(1,skip=1)])
        self.assertIn('no complete paired',verify().stderr)
        self.prepare(['timing'],[])
        self.assertEqual(analyse(self.folder)['measurement']['displays'],0)
        (self.packets/'whole.bin').unlink()
        self.assertIsNone(analyse(self.folder)['whole_sha256'])
        self.assertIn('no complete paired',verify().stderr)

    def test_reject_truncated_raw_and_mismatched_clocks(self):
        for name in ('whole.bin','angles.bin','layouts.bin'):
            with self.subTest(file=name):
                self.prepare(['measure'],[scene(1)])
                path = self.packets/name
                path.write_bytes(path.read_bytes()[:-1])
                with self.assertRaises(ValueError):
                    analyse(self.folder)


if __name__=='__main__':
    unittest.main()
