# SPDX-License-Identifier: GPL-3.0-or-later
"""Check composite evidence together and exercise mesh edits without a viewer or saved login."""
from collections import Counter
from dataclasses import replace
import hashlib
import json
from pathlib import Path
import unittest

import composite_caster as caster
import composite_material as materials
import numpy as np
from room import Part,Surface,VERTEX

EVIDENCE = Path(__file__).resolve().parents[1]/'evidence'


def load(name):
    return json.loads((EVIDENCE/(name+'.json')).read_bytes())


class Composite(unittest.TestCase):
    def test_invalidation(self):
        v = np.zeros(3,VERTEX)
        v['position'] = [(0,0,0),(1,0,0),(0,1,0)]
        v['weights'][:,0] = 1
        p = Part(v,np.array([0,1,2],'u4'),np.eye(4,dtype='f4')[None],
                 Surface((1.,)*4,(0.,)*3,0.,1.,0,0,.5),None,(1,1),2)
        recipes = caster.Recipes()
        def bind(*items):
            counts = Counter()
            result = recipes.prepare([(part,3*i,'rigged') for i,part in enumerate(items)],counts)
            return result,counts
        self.assertEqual(bind(p)[1]['built'],1)
        # Repeated geometry can share indices. Different transforms must
        # draw independently. Distinct opacity owners keep their surfaces.
        twin = replace(p,key=(2,1),material=replace(p.material,alpha=1))
        merged,stats = bind(p,twin)
        self.assertEqual((len(merged),len(merged[0][3]),stats['duplicate_parts']),(1,2,1))
        twin.palette = twin.palette.copy()
        twin.palette[0,0,3] += .5
        split,stats = bind(p,twin)
        self.assertEqual((len(split),stats['reused']),(2,2))
        self.assertEqual(len(bind()[0]),0)
        edited = replace(p,vertices=p.vertices.copy())
        edited.vertices['uv'][0,1] = .25
        self.assertEqual(bind(edited)[1]['built'],1)
        edited.indices = edited.indices[::-1].copy()
        self.assertEqual(bind(edited)[1]['built'],1)
        self.assertEqual(bind(p)[1]['reused'],1)
        self.assertEqual(materials.controls()['caster_differences'],{})

    def test_shader_lineage(self):
        ref = load('coverage')['glsl_sha256']
        for name in ('avatar','cohort','damage','cutout','floor','policy','opacity'):
            row = load('composite-'+name)
            self.assertEqual((row['interior'],row['guard'],row['samples'],row['reads']),(512,16,8,4))
            hashes = row.get('glsl_sha256',row.get('shaders'))
            self.assertEqual(hashes['fourReads'],ref['fourReads'])
            for k,v in hashes.items():
                self.assertEqual(ref.setdefault(k,v),v,k)

    def test_observations(self):
        single = load('composite-avatar')
        self.assertEqual(single['pose_count'],6)
        self.assertEqual(single['summary']['composite']['quality']['samples'],2958651)
        crowd = load('composite-cohort')
        self.assertEqual(crowd['recipe_sha256'],hashlib.sha256(Path(caster.__file__).read_bytes()).hexdigest())
        self.assertEqual((len(crowd['poses']),len(crowd['subjects'])),(36,12))
        self.assertEqual(crowd['union']['union_mismatch'],0)
        self.assertGreater(crowd['union']['overlapping_rays'],0)
        for row in crowd['poses']:
            self.assertEqual(row['border_hits'],0)
            self.assertGreater(row['scores']['composite']['iou_pct'],row['scores']['body']['iou_pct'])
        floor = load('composite-floor')
        self.assertEqual(sum(r['pairs'] for r in floor['records']),5221386)
        self.assertLess(floor['summary']['composite']['large'],floor['summary']['body']['large'])
        for trial in load('composite-damage')['results'].values():
            self.assertEqual((trial['mismatches'],trial['four_read_mismatches']),(0,0))
            self.assertGreater(trial['shared_samples_lower_bound'],0)

    def test_material_coverage(self):
        for row in load('composite-material')['poses']:
            self.assertEqual(row['by_route']['solid']+row['separate_geometry']['full_triangles'],
                             row['nonzero_attachments'])
            self.assertEqual(row['nonzero_duplicates']['groups'],row['nonzero_duplicates']['differing_alpha'])
        cutout = load('composite-cutout')
        scores = cutout['scores']
        self.assertLess(scores['cards_5000_absolute'],scores['compact_absolute'])
        self.assertLess(cutout['alternatives']['cards_5000'],cutout['triangles'][0])
        mixed = load('composite-policy')
        self.assertEqual(mixed['mask_owners'],cutout['owners'])
        self.assertEqual(mixed['pose_count'],1)
        self.assertEqual(mixed['triangles'][0]+sum(mixed['retained_detail'].values()),
                         load('composite-avatar')['summary']['full']['triangles'][-1])
        self.assertTrue(mixed['controls']['opaque_restored'])

    def test_receiver_isolation(self):
        trial = load('composite-opacity')
        self.assertEqual(trial['controls'],dict(layered=192,protected=576,skipped=True,sloped=8160))
        self.assertEqual(trial['pose_passes_per_variant'],1)
        self.assertEqual(trial['bounds']['escaped'],0)
        self.assertEqual(trial['triangles'][1],trial['known_triangles']+trial['retained']['unknown'])
        self.assertEqual(trial['triangles'][0],load('composite-policy')['triangles'][0]+
                         sum(trial['retained'].values()))
        for item in trial['observations'].values():
            self.assertEqual(item['reference_only'],0)
            self.assertEqual(item['compact_uncertain'],item['full_uncertain'])
            self.assertGreater(item['full_uncertain'],0)
            self.assertEqual(item['resolved_both']['pairs']+item['compact_uncertain'],424813)
            self.assertTrue(item['fixed_filter_equal_on_accepted'])
            self.assertEqual(item['resolved_both']['large'],0)


if __name__=='__main__':
    unittest.main()
