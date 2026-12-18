# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that the report separates age-zero controls, mixed casters and skipped work."""
import unittest
from avatar import analyse, SITES


def sample(**changes):
    row = dict(display='1', frame='180', lamp='7', face='2', point='0', ready='1', measured='1',
               cap_skips='4', age='2', cause='time', previous='1', current='1', move_m='0.18', consumed='1')
    for site in SITES:
        for field in ('pre', 'post', 'live', 'fresh', 'static'):
            row[field+'_'+site] = '0.25'
    row.update(changes)
    return row


class Report(unittest.TestCase):
    def test_paired_only(self):
        rows = [sample(fresh_chest='1'), sample(lamp='8', consumed='0', measured='0'),
                sample(lamp='9', age='0', cause='current', move_m='0'),
                sample(display='2', frame='181', previous='2', live_pelvis='.75', fresh_control='.5')]
        result = analyse(rows, [dict(local_mode='pool')]*2)
        self.assertEqual(result['coverage']['measured_faces'], 3)
        self.assertEqual(result['coverage']['cap_displays'], 2)
        self.assertEqual(result['groups'], dict(solo_current=1, solo_time=1, mixed_or_unknown_time=1))
        self.assertEqual(result['max_abs_delta']['solo_current_chest'], 0)
        self.assertEqual(sorted(e['delta'] for e in result['events']), [-.5, .75])
        self.assertEqual(result['max_abs_delta']['mixed_or_unknown_time_control'], .25)

    def test_visible_knee_only(self):
        row = sample(sites='12', fresh_knee='1')
        for site in ('chest', 'pelvis'):
            for field in ('pre', 'post', 'live', 'fresh', 'static'):
                row[field+'_'+site] = ''
        result = analyse([row], [dict(local_mode='pool')])
        self.assertEqual(result['events'][0]['site'], 'knee')
        self.assertNotIn('measured_chest', result['coverage'])
        self.assertEqual(result['coverage']['measured_control'], 1)

    def test_reject(self):
        for rows in ([sample(display='2')], [sample(age='0')], [sample(consumed='0')], [sample(measured='0')],
                     [sample(),sample()], [sample(post_chest='nan')], [sample(ready='0')],
                     [sample(sites='12')], [sample(sites='8')]):
            with self.assertRaises(ValueError):
                analyse(rows, [dict(local_mode='pool')])
        with self.assertRaises(ValueError):
            analyse([sample()], [dict(local_mode='slots')])


if __name__ == '__main__':
    unittest.main()
