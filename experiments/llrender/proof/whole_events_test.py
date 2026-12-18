# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic whole-avatar time series with the actual M1WA and M1VT readers."""
import json
from pathlib import Path
import struct
import tempfile
import unittest

import whole_events
import whole_report
import whole_study
from whole_report_test import MAGIC, display, pixel


def clocks(times,sizes=None,steps=None):
    out = bytearray(struct.pack('<4sII',b'M1VT',1,len(times)))
    for d,t in enumerate(times,1):
        w,h = (sizes or {}).get(d,(32,32))
        x = (steps or {}).get(d,0.)
        out += struct.pack('<5d2IiI3f3f3f4f3f5f',1000+t,t,0,0,0,0,0,0,0,
                           x,0,0,1,0,0,0,0,1,1,1,.1,64,*([0]*8))
        out += bytes(4*132)
        out += struct.pack('<d32f7I2f',t+1,x,*([0]*31),w,h,3,0,0,0,0,0,0)
        out += bytes(5*16+2*12)
    return out


BODY = [(x,y) for x in range(6,26) for y in range(6,26)]


def scene(d,level=.25,coords=BODY,outside=32,flags=1,**kwargs):
    samples = []
    for x,y in coords:
        value = level(x,y) if callable(level) else level
        samples.append(pixel(x,y,flags=flags,live=value,fresh=.25,forward=value))
    data = bytearray(display(d,samples,**kwargs))
    w,h = kwargs.get('size',(32,32))
    struct.pack_into('<I',data,15*4,(w*h-len(samples))*outside)
    return data


class EventTests(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.folder = Path(scratch.name)
        self.packet = self.folder/'packets'
        self.packet.mkdir()

    def run_trace(self,frames,times,**kwargs):
        path = self.packet/'whole.bin'
        path.write_bytes(MAGIC+b''.join(frames))
        whole_report.analyse(path,self.folder/'whole')
        (self.packet/'angles.bin').write_bytes(clocks(times,**kwargs))
        result = whole_events.analyse(self.folder)
        self.assertEqual(result,json.loads((self.folder/'whole/events.json').read_text(encoding='utf-8')))
        return result

    def test_sustained_dimming_with_control_and_return(self):
        result = self.run_trace([scene(1),scene(2,.125,outside=20),scene(3,.125,outside=20),
                                 scene(4)],[1,22,55,89])
        for key in ('whole','back_projection'):
            r = result[key]
            self.assertEqual(r['broad_changes'],2)
            self.assertEqual(r['reversals'],1)
            self.assertEqual(r['immediate_reversals'],0)
            self.assertEqual(r['outside_control'],{'same_direction':2})
            self.assertEqual(r['duration_ms_median_p95'],[67,67])
            self.assertEqual(r['opaque_estimate']['area_reduction'],1)
            self.assertEqual(r['opaque_estimate']['absolute_change_reduction'],1)
            self.assertEqual(r['all_usable_opaque_estimate']['status'],{'paired':3})
            self.assertEqual(r['broadest'][0]['display'],2)
            self.assertEqual(r['broadest'][0]['direction'],'darker')
        self.assertEqual(result['whole']['broadest'][0]['pixels'],400)
        self.assertEqual(result['back_projection']['broadest'][0]['pixels'],180)

    def test_area_outranks_intensity_and_mixed_changes_break_runs(self):
        small = lambda x,y: 10 if x<10 else .25
        broad = lambda x,y: .275 if x<22 else .25
        mixed = lambda x,y: .125 if x<16 else .375
        spike = lambda x,y: 100 if (x,y)==(10,11) else .25
        r = self.run_trace([scene(1),scene(2,small),scene(3),scene(4,broad),scene(5,mixed),
                            scene(6),scene(7,spike)],[1,41,81,121,161,201,241])['whole']
        self.assertEqual(r['broad_changes'],3)
        self.assertEqual(r['broadest'][0]['display'],4)
        self.assertEqual(r['broadest'][0]['pixels'],320)
        self.assertEqual(r['mixed_large_changes'],2)
        self.assertEqual(r['immediate_reversals'],2)
        self.assertNotIn(7,[e['display'] for e in r['broadest']])

    def test_fast_walk_retains_whole_and_torso_coverage(self):
        study = self.run_trace([scene(1),scene(2,.125),scene(3)],[1,102,205],steps={2:.5,3:1.})
        for key,pixels in [('whole',400),('back_projection',180)]:
            slow,full = study[key],study['including_fast_camera'][key]
            self.assertEqual(slow['broad_changes'],0)
            self.assertEqual(full['broad_changes'],2)
            self.assertEqual(full['coverage'],slow['coverage'])
            self.assertEqual(full['coverage']['widest_same_pose'][0]['brighter'],pixels)
            self.assertEqual(full['opaque_estimate']['opaque_pixels'],2*pixels)
            self.assertEqual(full['opaque_estimate']['estimated_above'],0)
            self.assertEqual(full['opaque_estimate']['pre_local_above'],0)

    def test_symmetric_triplets_retain_new_swings(self):
        self.run_trace([scene(1),scene(2,.125),scene(3)],[1,102,205])
        report = json.loads((self.folder/'whole/report.json').read_bytes())
        rows = report['displays']
        events = list(whole_events.clock_rows((self.packet/'angles.bin').read_bytes()))
        whole_events.join(rows,events)
        def counts():
            return whole_study.triplets(rows,'whole')['cuts']['0.01']
        self.assertEqual(counts()['live'],1)
        self.assertEqual(counts()['estimated'],0)
        rows[1]['whole']['post_opaque_mean'] = .25
        self.assertEqual(counts()['live'],0)
        self.assertEqual(counts()['newly_above'],1)
        self.assertEqual(whole_study.excursion(.25,.125,0),0)
        self.assertEqual(whole_study.excursion(.25,.375,.125),.125)

    def test_back_only_and_no_refresh_control(self):
        band = lambda x,y:.125 if 10<=x<22 and 16<=y<20 else .25
        result = self.run_trace([scene(1,refreshed=0),scene(2,band,refreshed=0),
                                 scene(3),scene(4,band,skip=2),scene(5,view=-1)],[1,31,61,91,121])
        self.assertEqual(result['whole']['broad_changes'],0)
        r = result['back_projection']
        self.assertEqual(r['broad_changes'],3)
        self.assertEqual(r['coverage']['no_refresh']['changed_displays'],1)
        self.assertEqual(r['opaque_estimate']['status'],{'control_drift':2,'skipped_lamps':1})
        self.assertIsNone(r['opaque_estimate']['area_reduction'])
        self.assertEqual(r['excluded'],{'outside_rear_view':1})

    def test_mask_and_clock_discontinuities(self):
        series = [scene(1),scene(2,.125),scene(4),scene(5,.125,coords=BODY[:100]),
                  scene(6),scene(7,.125,flags=2),scene(8,flags=2),scene(9,.125,flags=2),
                  scene(10,size=(64,32)),scene(11,coords=[],size=(64,32))]
        r = self.run_trace(series,[1,31,61,91,121,151,181,211,500,531,561],
                           sizes={10:(64,32),11:(64,32)},steps={8:1,9:1})
        self.assertEqual(r['missing_displays'],1)
        self.assertEqual(r['whole']['reversals'],0)
        self.assertEqual(r['whole']['broad_changes'],1)
        self.assertEqual(r['whole']['excluded'],dict(display_gap=1,mask_turnover=2,
                         opacity_turnover=1,large_camera_step=1,time_gap=1,resize=1,no_visible_area=1))

    def test_unavailable_pairs_and_unpaired_clocks(self):
        frames = [scene(1,lamps=0),scene(2,.125,lamps=0)]
        r = self.run_trace(frames,[1,21])
        self.assertEqual(r['whole']['opaque_estimate']['status'],{'unmeasured':1})
        self.assertIsNone(r['whole']['duration_ms_max'])
        with self.assertRaises(ValueError):
            self.run_trace(frames,[1])
        with self.assertRaises(ValueError):
            self.run_trace(frames,[1,21],sizes={2:(64,64)})
        empty = self.run_trace([], [1,21])['whole']
        self.assertEqual(empty['usable_transitions'],0)
        self.assertFalse(empty['broadest'])

    def test_inferred_change_can_worsen_or_have_no_broad_forward_event(self):
        baseline = [pixel(x,y,live=.25,fresh=.25,forward=.25) for x,y in BODY]
        # A small measured change but a large inferred change, held forward signal.
        worse = [pixel(x,y,live=.27,fresh=.75,forward=.25) for x,y in BODY]
        result = self.run_trace([display(1,baseline),display(2,worse)],[1,26])['whole']
        self.assertEqual(result['broad_changes'],0)
        self.assertEqual(result['opaque_estimate']['opaque_pixels'],0)
        self.assertLess(result['all_usable_opaque_estimate']['absolute_change_reduction'],0)


if __name__=='__main__':
    unittest.main()
