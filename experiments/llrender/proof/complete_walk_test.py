# SPDX-License-Identifier: GPL-3.0-or-later
"""Packet-level tests for current-pose qualification. No viewer or sign-in required."""
import csv
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from complete_walk import analyse
from light_layouts import FACE, HEADER
from whole_events_test import clocks, scene
from whole_report_test import MAGIC


class ExhaustiveWalk(unittest.TestCase):
    def setUp(self):
        private = tempfile.TemporaryDirectory()
        self.addCleanup(private.cleanup)
        self.folder = Path(private.name)
        self.packet = self.folder/'packets'
        self.packet.mkdir()

    def walk(self,frames=None,ledger=None,missing=(),moving=True,n=4):
        times = [d*40 for d in range(n)]
        steps = {d:.02*d for d in range(1,n+1)} if moving else None
        angles = clocks(times,steps=steps)
        layout = bytearray(b'M1LT\x01\0\0\0')
        whole = bytearray(MAGIC)
        plan = []
        for d,t in enumerate(times,1):
            struct.pack_into('<I',angles,12+944*d-24,1)
            layout += HEADER.pack(d,1000+t,t,t+1,1,0)+FACE.pack(77,0,512,1.,1.)
            entry = dict(display=d,frame=d+30,mode='measure',lamps=1,faces=1,selected=1,
                         fallback=0,restored=0,draws=2,cpu_ms=1.25,stale=0,gpu_ms=.5,
                         groups=1,invalid=0,rollbacks=0,by_time=0,by_count=0,churn=0,
                         full=1,caster_visits=2,body_dispatches=1,body_draws=1)
            entry.update((ledger or {}).get(d,{}))
            plan.append(entry)
            if d in missing:
                continue
            settings = dict(refreshed=0)
            settings.update((frames or {}).get(d,{}))
            sample = scene(d,**settings)
            struct.pack_into('<I',sample,7*4,1)
            struct.pack_into('<3I',sample,11*4,entry['selected'],entry['fallback'],
                             int(bool(entry['by_time']+entry['by_count'])))
            whole += sample
        with (self.packet/'schedule.csv').open('w',newline='',encoding='utf-8') as stream:
            writer = csv.DictWriter(stream,fieldnames=plan[0].keys())
            writer.writeheader()
            writer.writerows(plan)
        (self.packet/'angles.bin').write_bytes(angles)
        (self.packet/'layouts.bin').write_bytes(layout)
        (self.packet/'whole.bin').write_bytes(whole)

    def test_terminal_display_without_update_stays_unverified(self):
        self.walk({4:dict(lamps=0)}, {4:dict(mode='missing',frame=33)})
        path=self.packet/'whole.bin'
        raw=bytearray(path.read_bytes())
        struct.pack_into('<I',raw,len(raw)-len(scene(4))+4,33)
        path.write_bytes(raw)
        r=analyse(self.folder)
        self.assertFalse(r['verified'])
        self.assertEqual(r['issues']['unpaired_visible_displays'],1)
        self.assertTrue(r['coverage']['terminal_repeat'])
        self.assertEqual(r['coverage']['opaque_pixels_without_update'],400)

    def test_crowd_caster_counts(self):
        self.walk(ledger={2:dict(draws=1728,caster_visits=1728)})
        self.assertTrue(analyse(self.folder)['verified'])
        self.walk(ledger={2:dict(draws=1728,caster_visits=144)})
        self.assertEqual(analyse(self.folder)['issues']['caster_count_mismatch'],1)

    def test_exact_drift_and_control_avatars(self):
        self.walk({2:dict(level=.249),3:dict(level=.251,flags=3)},
                  {2:dict(body_dispatches=0,body_draws=0),3:dict(body_draws=0)})
        r = analyse(self.folder)
        self.assertTrue(r['verified'],r['issues'])
        self.assertEqual(r['whole']['paired']['unequal_pixels'],800)
        self.assertEqual(r['whole']['paired']['affected_displays'],0)
        self.assertEqual(r['whole']['moving_without_skips']['paired_pixels'],1200)
        self.assertEqual(r['back_projection']['paired']['paired_pixels'],720)
        self.assertEqual(r['coverage']['visible_body_dispatches'],3)
        self.assertEqual(r['coverage']['visible_body_draws'],2)
        self.assertEqual(r['coverage']['visible_dispatch_without_draw'],1)
        self.assertEqual(r['exhaustive_totals']['body_draws'],2)
        self.assertEqual(r['coverage']['visible_caster_visits'],8)
        window, = r['measurement_windows_30s']
        self.assertEqual(window['visible'],4)
        self.assertEqual(window['moving_visible'],3)
        self.assertEqual(window['paired_pixels'],1600)
        self.assertEqual(window['rear_pixels'],720)
        self.assertEqual(window['above_cut'],0)
        self.assertEqual(r['coverage']['visible_without_body_dispatch'],1)
        json.dumps(r,allow_nan=False)

    def test_zero_coverage_startup_is_explicit(self):
        self.walk({1:dict(lamps=0,coords=[]),2:dict(coords=[],refreshed=1)},
                  {1:dict(mode='missing'),2:dict(groups=0,invalid=1,selected=0,fallback=1)})
        r = analyse(self.folder)
        self.assertTrue(r['verified'],r['issues'])
        self.assertEqual(r['coverage']['startup_empty'],2)
        self.assertEqual(r['coverage']['startup_omitted_faces'],1)
        self.assertEqual(r['coverage']['startup_invalid_faces'],1)
        self.assertEqual(r['coverage']['visible_displays'],2)

    def test_fails_independently_on_omissions_skips_drift_or_unpaired(self):
        for issue,opts in (('omitted_eligible_faces',dict(refreshed=1)),
                           ('skipped_lamps',dict(skip=1)),
                           ('above_threshold_pixels',dict(level=.125)),
                           ('above_threshold_pixels',dict(level=.375)),
                           ('unpaired_visible_displays',dict(lamps=0)),
                           ('unpaired_visible_displays',dict(flags=2))):
            with self.subTest(settings=opts):
                self.walk({2:opts})
                result = analyse(self.folder)
                self.assertFalse(result['verified'])
                self.assertIn(issue,result['issues'])

    def test_fails_visible_invalid_rollback_or_budget_loss(self):
        denied = dict(groups=0,selected=0,fallback=1)
        reasons = [('invalid_faces','invalid'),('rollbacks','rollbacks'),
                   ('count_drops','by_count'),('time_drops','by_time')]
        for reason,key in reasons:
            with self.subTest(reason=reason):
                self.walk(ledger={2:{**denied,key:1}})
                r = analyse(self.folder)
                self.assertIn(reason,r['issues'])
                self.assertIn('incomplete_groups',r['issues'])
        self.walk(ledger={2:dict(stale=1)})
        self.assertIn('stale_tiles',analyse(self.folder)['issues'])

    def test_gaps_at_both_ends_and_interior(self):
        self.walk(missing=(1,2,4,7),n=7)
        r = analyse(self.folder)
        self.assertEqual(r['issues']['missing_visibility'],4)
        self.assertEqual(r['coverage']['missing_first'],2)
        self.assertEqual(r['coverage']['missing_interior'],1)
        self.assertEqual(r['coverage']['missing_last'],1)
        self.walk(missing=(1,2,3,4))
        empty = analyse(self.folder)
        self.assertTrue(empty['coverage']['all_missing'])
        self.assertIn('no_complete_visible_comparison',empty['issues'])

    def test_requires_motion_and_actual_rear_coverage(self):
        self.walk(moving=False)
        self.assertIn('no_moving_comparison',analyse(self.folder)['issues'])
        self.walk({d:dict(view=-1.) for d in range(1,5)})
        self.assertIn('no_rear_comparison',analyse(self.folder)['issues'])
        self.walk({d:dict(spine=(-1,-1,-1,-1,-1)) for d in range(1,5)})
        self.assertIn('no_rear_comparison',analyse(self.folder)['issues'])

    def test_rejects_mixed_and_legacy_schedulers(self):
        self.walk(ledger={3:dict(full=0)})
        with self.assertRaisesRegex(ValueError,'exhaustive'):
            analyse(self.folder)
        path = self.packet/'schedule.csv'
        path.write_text('display,frame,mode\n1,31,measure\n',encoding='utf-8')
        with self.assertRaisesRegex(ValueError,'exhaustive'):
            analyse(self.folder)

    def test_cli_writes_evidence_even_when_verification_fails(self):
        self.walk({2:dict(level=.125)})
        output = self.folder/'summary.json'
        script = Path(__file__).with_name('complete_walk.py')
        run = subprocess.run([sys.executable,'-B',str(script),str(self.folder),'--output',str(output)],
                             text=True,capture_output=True)
        self.assertNotEqual(run.returncode,0)
        self.assertIn('above_threshold_pixels',run.stderr)
        self.assertEqual(json.loads(output.read_bytes())['issues']['above_threshold_pixels'],400)


if __name__=='__main__':
    unittest.main()
