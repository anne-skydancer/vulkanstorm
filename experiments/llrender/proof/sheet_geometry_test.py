# SPDX-License-Identifier: GPL-3.0-or-later
"""CPU input checks, including the page builder's actual Rect.mesh format."""
from itertools import permutations
import math
import unittest

from page_build_test import Rect
from sheet_geometry import sheet_stream, transmission


KEY = ('object','sheet','material')
COLOUR = (.25,.5,1.)


class SheetInputs(unittest.TestCase):
    def setUp(self):
        self.tint = transmission(alpha=.5,k=.5,colour=COLOUR)
        self.mesh = Rect(2,self.tint).mesh()
        self.face = self.mesh[:3]

    def test_linear_response(self):
        self.assertEqual(self.tint,(.5625,.625,.75))
        self.assertEqual(transmission(0,0,COLOUR),(1.,)*3)
        self.assertEqual(transmission(1,1,COLOUR),COLOUR)
        self.assertEqual(transmission(1,0,COLOUR),(0.,)*3)
        self.assertEqual(transmission(.25,0,COLOUR),(.75,)*3)
        with self.assertRaises(TypeError):
            transmission(alpha=.5,colour=COLOUR)

    def test_invalid_inputs(self):
        for bad in (-.001,1.01,math.nan,math.inf,True):
            for args in [(bad,1,COLOUR),(1,bad,COLOUR),(0,0,(0,bad,1))]:
                with self.assertRaises(ValueError):
                    transmission(*args)
        for bad in [COLOUR[:2],COLOUR+(0,)]:
            with self.assertRaises(ValueError):
                transmission(1,1,bad)
        for bad in [self.face[:2],[[0]*5]*3,[[0]*7]*3,[[math.inf]+[0]*5]*3,
                    [[1e40]+[0]*5]*3,[[0]*5+[1.1]]*3]:
            with self.assertRaises(ValueError):
                sheet_stream([(KEY,bad)])
        with self.assertRaises(ValueError):
            sheet_stream([(None,self.face)])
        with self.assertRaises(TypeError):
            sheet_stream([([],self.face)])
        self.assertEqual(sheet_stream([(KEY,[])]),[])

    def test_permutations(self):
        for order in permutations(range(3)):
            face = [self.face[i] for i in order]
            same = (order[1]-order[0])%3==1
            expected = self.face+face if same else self.face
            with self.subTest(order=order):
                self.assertEqual(sheet_stream([(KEY,self.face+face)]),expected)

    def test_same_winding_and_pair_counts(self):
        a,b = self.face,self.face[::-1]
        for pos in range(5):
            for neg in range(5):
                result = sheet_stream([(KEY,a*pos),(KEY,b*neg)])
                self.assertEqual(result,a*pos+b*max(0,neg-pos))
        self.assertEqual(sheet_stream([(KEY,b),(KEY,a)]),b)

    def test_distinct_coincident_sheets(self):
        for key in [('second','sheet','material'),('object','second','material'),
                    ('object','sheet','second')]:
            result = sheet_stream([(KEY,self.mesh),(key,reversed(self.mesh))])
            self.assertEqual(result,self.mesh+self.mesh[::-1])
            # Two real sheets transmit the product. A duplicate backside
            # would erroneously apply the same attenuation twice.
            self.assertEqual(tuple(a*b for a,b in zip(result[0][3:],result[6][3:])),
                             tuple(c*c for c in self.tint))

    def test_exact_attributes_before_upload(self):
        for channel in range(6):
            flipped = [row[:] for row in self.face[::-1]]
            flipped[1][channel] = math.nextafter(flipped[1][channel],0.)
            self.assertNotEqual(flipped[1],self.face[1])
            self.assertEqual(sheet_stream([(KEY,self.face),(KEY,flipped)]),self.face+flipped)
        # Reordering tints leaves the same colour set but changes assignment.
        a,b,c = [row[:3]+[i/4,.5,.75] for i,row in enumerate(self.face)]
        flipped = [c,b[:3]+a[3:],a[:3]+b[3:]]
        self.assertEqual(sheet_stream([(KEY,[a,b,c]+flipped)]),[a,b,c]+flipped)

    def test_rect_integration_and_ownership(self):
        # Backside triangles can be separated by a different material batch.
        second = Rect(3,self.tint).mesh()
        result = sheet_stream(iter([(KEY,iter(self.mesh)),('other',second),(KEY,reversed(self.mesh))]))
        self.assertEqual(result,self.mesh+second)
        result[0][0] = 123
        self.assertNotEqual(self.mesh[0][0],123)
        repeated = [self.face[0],self.face[1],self.face[0]]
        self.assertEqual(sheet_stream([(KEY,repeated*2)]),repeated*2)


if __name__=='__main__':
    unittest.main()
