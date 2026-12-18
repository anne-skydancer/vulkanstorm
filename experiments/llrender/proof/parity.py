# SPDX-License-Identifier: GPL-3.0-or-later
"""Strict deterministic SDR pair comparator. A manifest asserts origin, it cannot authenticate it."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import unittest
from inventory import ORACLE, TAG
from distribution import VIEWER

MATCH = ('scene_sha256','settings_sha256','camera_sha256','time_tick','surface','device','driver',
         'width','height','stage','components','sample','seed')


def validate(meta, data):
    if not isinstance(meta,dict):
        raise ValueError('expected manifest object')
    for k in MATCH:
        if k not in meta or meta[k] is None or meta[k]=='':
            raise ValueError('missing '+k)
    for k in ('product','build','source','stage','components','surface','device','driver'):
        if not isinstance(meta.get(k),str) or not meta[k].strip():
            raise ValueError('invalid label '+k)
    for k in ('time_tick','sample','seed'):
        if type(meta[k]) is not int or meta[k] < 0:
            raise ValueError('invalid counter '+k)
    for k in ('width','height'):
        if type(meta[k]) is not int or meta[k] < 1:
            raise ValueError('invalid extent')
    for k in ('scene_sha256','settings_sha256','camera_sha256','binary_sha256','bytes_sha256'):
        if not isinstance(meta.get(k),str) or not re.fullmatch('[a-f0-9]{64}',meta[k]):
            raise ValueError('digest '+k)
    if meta['components']!='sRGB8_RGB_A8_straight_top_left' or len(data)!=meta['width']*meta['height']*4:
        raise ValueError('layout')
    if hashlib.sha256(data).hexdigest()!=meta['bytes_sha256']:
        raise ValueError('content')


def compare(a, b):
    ref, raw = a
    candidate, test = b
    validate(ref,raw)
    validate(candidate,test)
    if (ref['product'],ref['build'],ref['source'])!=('Firestorm',TAG,ORACLE):
        raise ValueError('wrong oracle')
    if ref['binary_sha256'] != VIEWER:
        raise ValueError('unrecognized reference executable')
    if (candidate['product']!='Vulkanstorm' or not candidate['build'] or
            not re.fullmatch('[a-f0-9]{40}',candidate['source']) or
            candidate['source']==ORACLE or candidate['binary_sha256']==ref['binary_sha256']):
        raise ValueError('wrong candidate')
    # The pinned release has scalar projector shadows and unshadowed point
    # lights. Even a pixel-identical frame with an extension enabled cannot
    # qualify it. Require the candidate to record the effective modes.
    for meta in (ref,candidate):
        pinned = meta is ref
        if meta.get('coloured_lamp_shadows',False if pinned else None) is not False:
            raise ValueError('Firestorm parity requires coloured_lamp_shadows=false')
        if meta.get('point_shadows','off' if pinned else None) != 'off':
            raise ValueError('Firestorm parity requires point_shadows=off')
    for k in MATCH:
        if ref[k]!=candidate[k]:
            raise ValueError('unpaired '+k)
    peak, different, first = [0]*4, 0, None
    for i in range(0,len(raw),4):
        if raw[i:i+4]==test[i:i+4]:
            continue
        different+=1
        if first is None:
            y,x = divmod(i//4,ref['width'])
            first=[x,y]
        for c in range(4):
            peak[c]=max(peak[c],abs(raw[i+c]-test[i+c]))
    return dict(exact=different==0,changed_pixels=different,peak_DN_RGBA=peak,first_xy=first)


def load(folder):
    return json.loads((folder/'manifest.json').read_text(encoding='utf-8')), (folder/'image.rgba').read_bytes()


class PairTests(unittest.TestCase):
    def setUp(self):
        self.raw = bytes(range(16))
        self.base = dict(product='Firestorm',build=TAG,source=ORACLE,width=2,height=2,
                         stage='composite',components='sRGB8_RGB_A8_straight_top_left',seed=0,
                         sample=1,driver='test',device='test',surface='SDR',time_tick=100,
                         scene_sha256='1'*64,camera_sha256='2'*64,settings_sha256='3'*64,
                         binary_sha256=VIEWER,bytes_sha256=hashlib.sha256(self.raw).hexdigest())
        self.test = dict(self.base,product='Vulkanstorm',build='test',source='a'*40,binary_sha256='5'*64,
                         coloured_lamp_shadows=False,point_shadows='off')

    def test_extensions_do_not_qualify_for_parity(self):
        for field,value in [('coloured_lamp_shadows',True),('coloured_lamp_shadows',0),
                            ('point_shadows','dense'),('point_shadows','virtual'),('point_shadows',False)]:
            with self.assertRaisesRegex(ValueError,field):
                compare((self.base,self.raw),(dict(self.test,**{field:value}),self.raw))
            with self.assertRaisesRegex(ValueError,field):
                compare((dict(self.base,**{field:value}),self.raw),(self.test,self.raw))
        for field in ('coloured_lamp_shadows','point_shadows'):
            incomplete = self.test.copy()
            del incomplete[field]
            with self.assertRaisesRegex(ValueError,field):
                compare((self.base,self.raw),(incomplete,self.raw))

    def test_exact_and_changed_pixel(self):
        self.assertTrue(compare((self.base,self.raw),(self.test,self.raw))['exact'])
        data = self.raw[:-1]+bytes([0])
        altered = dict(self.test,bytes_sha256=hashlib.sha256(data).hexdigest())
        self.assertEqual(compare((self.base,self.raw),(altered,data)),
                         dict(exact=False,changed_pixels=1,peak_DN_RGBA=[0,0,0,15],first_xy=[1,1]))

    def test_substitution_or_invalid_pair(self):
        for bad in (dict(self.base,product='Vulkanstorm'),dict(self.base,source='a'*40),
                    dict(self.base,binary_sha256='4'*64),dict(self.base,seed=False),
                    dict(self.base,time_tick=100.0),dict(self.base,driver=[]),dict(self.base,stage='  '),
                    dict(self.base,build='7.3'),dict(self.base,seed=1),dict(self.base,sample=None),
                    dict(self.base,bytes_sha256='0'*64),dict(self.base,camera_sha256='9'*64)):
            with self.assertRaises(ValueError):
                compare((bad,self.raw),(self.test,self.raw))
        for bad in (dict(self.test,binary_sha256=VIEWER),dict(self.test,source=ORACLE),
                    dict(self.test,product='Firestorm'),dict(self.test,build=' ')):
            with self.assertRaises(ValueError):
                compare((self.base,self.raw),(bad,self.raw))


if __name__=='__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('oracle',type=Path)
    parser.add_argument('candidate',type=Path)
    args = parser.parse_args()
    try:
        result = compare(load(args.oracle),load(args.candidate))
    except (OSError,ValueError,TypeError,KeyError) as e:
        sys.exit('invalid pair: '+str(e))
    print(json.dumps(result,indent=2))
    sys.exit(0 if result['exact'] else 2)
