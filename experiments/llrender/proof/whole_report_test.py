# SPDX-License-Identifier: GPL-3.0-or-later
"""Synthetic GPU-format controls for the private M1WA report. No viewer required."""
import json
from pathlib import Path
import struct
import tempfile
import unittest

from PIL import Image

from whole_report import analyse

MAGIC = b'M1WA\x01\0\0\0'


def pixel(x,y,flags=1,live=.25,fresh=.25,forward=.25,weight=None):
    coord = x | y<<16 | flags<<30
    if weight is None:
        weight = .5 if flags&2 else 0
    return struct.pack('<I6e',coord,.0625,live,live,fresh,forward,weight)


def display(d,pixels,size=(32,32),view=1,spine=(16,9,16,24,12),lamps=1,skip=0,refreshed=2):
    w,h = size
    outside = w*h-len(pixels)
    head = struct.pack('<16I8f',d,d+30,w,h,len(pixels),8,3,7,refreshed,lamps,skip,24,59,1,
                       outside,32*outside,1.25,view,*spine,0)
    return head+b''.join(pixels)


class Report(unittest.TestCase):
    def setUp(self):
        private = tempfile.TemporaryDirectory()
        self.addCleanup(private.cleanup)
        self.folder = Path(private.name)
        self.path = self.folder/'trace.bin'
        self.output = self.folder/'private'

    def read(self,*frames):
        self.path.write_bytes(MAGIC+b''.join(frames))
        report = analyse(self.path,self.output)
        self.assertEqual(report,json.loads((self.output/'report.json').read_text(encoding='utf-8')))
        return report

    def test_distributed_dropout_outside_every_old_patch(self):
        # 640 opaque pixels, including all three historical probes. A flash
        # runs along the edges and crosses the shoulder-width strip.
        old = [(16,21),(16,10),(16,4),(24,21)]
        coords = [(x,y) for y in range(32) for x in range(6,26)]
        flash = {(x,y) for x,y in coords if 13<=y<19 and (x<14 or x>=18)}
        self.assertTrue(all((u,v) not in flash for x,y in old
                            for u in range(x-2,x+3) for v in range(y-2,y+3)))
        first = [pixel(x,y) for x,y in coords]
        second = [pixel(x,y,live=0,forward=0) if (x,y) in flash else pixel(x,y)
                  for x,y in reversed(coords)]
        report = self.read(display(3,first,refreshed=0),display(4,second,skip=2))
        self.assertEqual(report['totals']['skipped_lamps'],2)
        self.assertEqual(report['totals']['no_refresh_control']['paired_pixels'],640)
        self.assertEqual(report['totals']['no_refresh_control']['peak_abs'],0)
        self.assertEqual(report['totals']['back_projection']['brighter'],48)
        self.assertEqual(report['totals']['area_fraction'],96/1280)
        r = report['displays'][1]
        self.assertEqual(r['outside_mean'],.125)
        self.assertEqual(r['whole']['visible'],640)
        self.assertEqual(r['whole']['viewport_fraction'],.625)
        self.assertEqual(r['whole']['paired']['brighter'],96)
        self.assertEqual(r['whole']['paired']['darker'],0)
        self.assertEqual(r['whole']['paired']['p95_abs'],.25)
        self.assertEqual(r['torso']['visible'],180)
        self.assertEqual(r['torso']['paired']['brighter'],48)
        t = r['temporal']
        self.assertEqual(t['shared'],640)
        self.assertEqual(t['forward']['darker'],96)
        self.assertEqual(t['estimated_post_opaque']['peak_abs'],0)
        self.assertEqual(t['torso_forward']['darker'],48)
        self.assertEqual(t['torso_pre_opaque']['darker'],0)
        self.assertEqual(t['torso_post_opaque']['darker'],48)
        self.assertEqual(t['torso_estimated_post_opaque']['peak_abs'],0)
        maps = next(e['maps'] for e in report['examples'] if e['display']==4)
        with Image.open(self.output/maps['fresh-minus-live']) as image:
            self.assertEqual(image.getpixel((6,31-13)),(255,154,50,255))
            self.assertEqual(image.getpixel((6,31-12)),(0,0,0,255))
            self.assertEqual(image.getpixel((16,31-13)),(0,0,0,255))
            self.assertEqual(image.getpixel((5,31-13))[3],0)
        with Image.open(self.output/maps['forward-change']) as image:
            self.assertEqual(image.getpixel((6,31-13)),(56,208,255,255))

    def test_alpha_overlap_orientation_gaps_and_empty_views(self):
        p = [pixel(2,1,1),pixel(1,3,2,live=0,fresh=8),pixel(3,1,3,fresh=0)]
        q = [pixel(2,1,3),pixel(3,1,2),pixel(3,2,2,forward=2)]
        report = self.read(display(4,p),display(5,q,view=-1),
                           display(7,p,lamps=0,view=-2,spine=(-1,)*5),
                           display(8,[],view=0),display(9,[]),display(10,p,size=(8,8)))
        a,b,c,d,e,f = report['displays']
        self.assertEqual(report['totals']['missing_displays'],1)
        self.assertEqual(report['totals']['resizes'],1)
        self.assertEqual(a['whole']['opaque'],2)
        self.assertEqual(a['whole']['alpha'],2)
        self.assertEqual(a['whole']['overlap'],1)
        self.assertEqual(a['whole']['alpha_weight_mean'],.5)
        self.assertEqual(a['whole']['paired']['overlap_above'],1)
        self.assertEqual(a['whole']['paired']['peak_abs'],.25)
        self.assertEqual(a['whole']['paired']['darker'],1)
        self.assertEqual(a['whole']['paired']['brighter'],0)
        self.assertTrue(b['temporal']['view_changed'])
        self.assertEqual(b['temporal']['intersection_over_union'],.5)
        self.assertEqual(b['temporal']['changed_flags'],2)
        self.assertEqual(b['temporal']['forward']['peak_abs'],0)
        self.assertEqual(b['temporal']['post_opaque']['pixels'],1)
        self.assertIsNone(c['temporal'])
        self.assertIsNone(c['whole']['paired'])
        self.assertIsNone(c['torso'])
        self.assertEqual(c['view'],'unknown')
        self.assertIsNone(d['whole']['forward_mean'])
        self.assertEqual(d['temporal']['left'],3)
        self.assertIsNone(e['temporal']['intersection_over_union'])
        self.assertIsNone(f['temporal'])
        maps = next(item['maps'] for item in report['examples'] if item['display']==4)
        with Image.open(self.output/maps['visibility']) as image:
            self.assertEqual(image.getpixel((1,31-3)),(162,138,246,255))
            self.assertEqual(image.getpixel((3,31-1)),(255,194,71,255))
        with Image.open(self.output/maps['fresh-minus-live']) as image:
            self.assertEqual(image.getpixel((1,31-3))[3],0)
            self.assertEqual(image.getpixel((3,31-1)),(56,208,255,255))

    def test_no_avatar_and_full_viewport(self):
        self.assertEqual(self.read()['totals']['displays'],0)
        self.assertEqual(self.read(display(1,[]))['examples'],[])
        r = self.read(display(1,[pixel(0,0,2)],size=(1,1)))['displays'][0]
        self.assertIsNone(r['outside_mean'])
        self.assertEqual(r['whole']['visible'],1)
        self.assertIsNone(r['whole']['paired'])

    def test_invalid_records_are_rejected(self):
        p = pixel(1,2)
        record = display(1,[p])
        for bad in (record[:24],record[:-1],record+record,display(1,[p,p]),
                    display(1,[pixel(32,2)]),display(1,[pixel(1,2,0)]),
                    display(1,[pixel(1,2,forward=float('nan'))]),
                    display(1,[pixel(8192,0)]),display(1,[p],size=(4096,4096))):
            with self.assertRaises(ValueError):
                self.read(bad)
        self.path.write_bytes(b'M1WA\x02\0\0\0')
        with self.assertRaises(ValueError):
            analyse(self.path,self.output)


if __name__=='__main__':
    unittest.main()
