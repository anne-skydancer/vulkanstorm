# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare all mixed-scene taps and test one input change at a time."""
from pathlib import Path

import numpy as np

from vectors import check


SHAPE = (16, 2, 9, 192, 256, 4)
FLOAT = np.dtype('<f4')
BASE, SPEC, FRAME, EMISSION, DEPTH, HDR, VISIBILITY, POINT, SPOT = range(9)
GEOMETRY = (BASE, SPEC, FRAME, EMISSION, DEPTH)
VIS = ('point_fixed', 'point_moving', 'spot_fixed', 'spot_moving')
EYES = ('front', 'back')
EPS = 2.e-6


def _read(path):
    check(Path(path).stat().st_size == int(np.prod(SHAPE))*FLOAT.itemsize, 'mixed frame byte length')
    return np.memmap(path, mode='r', dtype=FLOAT, shape=SHAPE)


def _count(mask):
    return int(np.count_nonzero(mask))


def _ids(frame):
    return frame[EMISSION, ..., 3]


def _pbr(ids):
    return (ids == 1) | (ids == 3) | (ids == 4) | (ids == 7)


def _avatar(ids):
    return (ids == 7) | (ids == 8)


def _different(a, b):
    return np.any(a != b, axis=-1)


def _equal(a, b, *where):
    # Include the sign of zero in the bitwise comparison.
    x, y = a.view('<u4'), b.view('<u4')
    if not np.array_equal(x, y):
        delta = np.argwhere(x != y)
        raise AssertionError((*where, 'different components', len(delta), 'first offset', delta[0].tolist()))


def _same(before, after, targets, step, eye):
    for channel in targets:
        _equal(before[channel], after[channel], 'unexpected change', step, eye, channel)


def _activity():
    return dict(pixels=0, shadowed={key: 0 for key in VIS}, fractional={key: 0 for key in VIS})


def _measure(row, visibility, mask):
    row['pixels'] += _count(mask)
    for i, key in enumerate(VIS):
        v = visibility[..., i]
        row['shadowed'][key] += _count(mask & (v < 1-EPS))
        row['fractional'][key] += _count(mask & (v > EPS) & (v < 1-EPS))


def _inspect(frame, row, step, eye):
    ids = _ids(frame)
    z = frame[DEPTH, ..., 0]
    solid, pbr = ids != 0, _pbr(ids)
    legacy = (ids == 2) | (ids == 8)
    actor = _avatar(ids)
    check(np.array_equal(solid, pbr | legacy), 'unexpected opaque or glass ID', step, eye)
    check(np.min(z) >= 0 and np.max(z) <= 1 and np.array_equal(solid, z < 1),
          'coverage and depth disagree', step, eye)
    tag = frame[FRAME, ..., 3]
    check(np.all(tag[pbr] == np.float32(.67)) and np.all(tag[legacy] == np.float32(.34)),
          'surface family mismatch', step, eye)
    check(np.allclose(frame[EMISSION, ..., :3][ids == 4], [.11,.07,.05], rtol=EPS, atol=EPS),
          'PBR factor-only emission', step, eye)
    south = ids == 2
    check(np.all(frame[FRAME, ..., :2][south] == (1., .5)), 'legacy -Z normal', step, eye)
    visibility = frame[VISIBILITY]
    check(np.min(visibility) >= -EPS and np.max(visibility) <= 1+EPS, 'visibility range', step, eye)
    for light in (POINT, SPOT):
        check(np.min(frame[light, ..., :3]) >= -EPS, 'negative light response', step, eye, light)
    row['legacy_south_pole_pixels'] += _count(south)
    row['pbr_pixels'] += _count(pbr)
    row['legacy_pixels'] += _count(legacy)
    row['body_pixels_by_step'].append(_count(ids == 7))
    row['attachment_pixels_by_step'].append(_count(ids == 8))
    _measure(row['avatar'], visibility, actor)
    _measure(row['world'], visibility, solid & ~actor)


def _pose(before, after, step, eye, result):
    a, b = _ids(before), _ids(after)
    stable = ~(_avatar(a) | _avatar(b))
    # All static G-buffer samples must survive. The geometric normal is
    # computed per primitive before compositing. A changing silhouette
    # cannot invalidate an adjacent static receiver, even at its edge.
    for channel in GEOMETRY:
        _equal(before[channel][stable], after[channel][stable], 'static geometry', step, eye, channel)
    same = (a == b) & (before[DEPTH, ..., 0] == after[DEPTH, ..., 0])
    matched = (a != 0) & stable
    va, vb = before[VISIBILITY], after[VISIBILITY]
    _equal(va[..., ::2][matched], vb[..., ::2][matched], 'fixed visibility during pose change', step, eye)
    result['fixed_samples_checked'] += 2*_count(matched)
    result['moving_samples_changed'] += _count(va[..., 1::2][matched] != vb[..., 1::2][matched])
    result['changed_avatar_depth'] += _count(~stable & ~same)


def _bypass(before, after, step, eye, result):
    # Step 12 disables moving shadows, step 13 disables fixed shadows.
    ids = _ids(before)
    active = ids != 0
    bypass = int(step == 12)
    va, vb = before[VISIBILITY], after[VISIBILITY]
    _equal(va[..., 1-bypass::2], vb[..., 1-bypass::2], 'bypass leaked into other layer', step, eye)
    check(np.all(vb[..., bypass::2][active] == 1), 'shadow bypass incomplete', step, eye)
    for i, channel in enumerate((POINT, SPOT)):
        slot = i*2+bypass
        lit, unmasked = before[channel, ..., :3], after[channel, ..., :3]
        check(np.all(lit <= unmasked+EPS), 'shadow increased direct contribution', step, eye, channel)
        affected = va[..., slot] != vb[..., slot]
        changed = _different(lit, unmasked)
        check(not np.any(changed & ~affected), 'light changed outside visibility', step, eye, channel)
        if channel == POINT:
            # The projector can include indirect bounce. The point light
            # has only a direct term, so test its energy independently.
            target = unmasked * va[..., slot, None]
            check(np.allclose(lit[active], target[active], rtol=EPS, atol=EPS),
                  'point shadow multiplication', step, eye)
        result[VIS[slot]+'_changed'] += _count(changed)
        result[VIS[slot]+'_avatar'] += _count(changed & _avatar(ids))
        # A rounded visibility of 0.99999994 can change a float without
        # exercising a real blocker. Require a measurable energy change.
        attenuated = (va[...,slot] < .95) & (np.max(unmasked-lit, axis=-1) > .001)
        result[VIS[slot]+'_attenuated_avatar'] += _count(attenuated & _avatar(ids))


def _unblended(frame):
    # Independent recomposition over every visible sample, including the
    # full avatar. The legacy G-buffer stores an encoded diffuse colour.
    ids = _ids(frame)
    active = ids != 0
    base = frame[BASE, ..., :3].astype(np.float64)
    linear = np.where(base < .04045, base/12.92, ((base+.055)/1.055)**2.4)
    ambient = np.where(_pbr(ids)[..., None], base*frame[SPEC, ..., :1], linear)
    target = .075*ambient + frame[EMISSION, ..., :3] + frame[POINT, ..., :3] + frame[SPOT, ..., :3]
    seen = frame[HDR, ..., :3]
    check(np.allclose(seen[active], target[active], rtol=EPS, atol=EPS), 'unglazed HDR composition')
    return float(np.max(np.abs(seen[active]-target[active]), initial=0))


def _transition(before, after, step, eye, result):
    a, b = _ids(before), _ids(after)
    result['hdr_changed'] += _count(_different(before[HDR, ..., :3], after[HDR, ..., :3]))
    if step == 1:
        result['depth_changed'] += _count(before[DEPTH, ..., 0] != after[DEPTH, ..., 0])
    elif step == 2:
        _same(before, after, range(9), step, eye)
    elif step == 3:
        _same(before, after, (BASE, FRAME, EMISSION, DEPTH, VISIBILITY), step, eye)
        changed = _different(before[SPEC], after[SPEC])
        check(not np.any(changed & ~_pbr(a)), 'packed update changed non-PBR data', eye)
        result['packed_changed'] += _count(changed)
    elif step == 4:
        entering, leaving = (b == 4) & (a != 4), (a == 4) & (b != 4)
        check(np.array_equal(a != b, entering | leaving), 'mask affected unrelated IDs', eye)
        old, new = before[DEPTH, ..., 0], after[DEPTH, ..., 0]
        check(np.all(new[entering] < old[entering]) and np.all(new[leaving] > old[leaving]),
              'wrong nearest masked surface', eye)
        unchanged = (a != 4) & (b != 4)
        for channel in GEOMETRY:
            _equal(before[channel][unchanged], after[channel][unchanged], 'mask geometry', eye, channel)
        _equal(old[a == b], new[a == b], 'mask changed surviving depth', eye)
        va, vb = before[VISIBILITY], after[VISIBILITY]
        _equal(va[..., 1::2][a == b], vb[..., 1::2][a == b], 'mask changed moving shadow', eye)
        result['newly_covered'] += _count(entering)
        result['newly_exposed'] += _count(leaving)
        result['fixed_samples_changed'] += _count(va[..., ::2][unchanged] != vb[..., ::2][unchanged])
    elif step == 5:
        _same(before, after, (*GEOMETRY, SPOT), step, eye)
        _equal(before[VISIBILITY, ..., 2:], after[VISIBILITY, ..., 2:], 'point change moved spot', eye)
        result['point_changed'] += _count(_different(before[POINT], after[POINT]))
    elif step in (6, 9, 10, 11):
        _pose(before, after, step, eye, result)
    elif step == 7:
        _same(before, after, (BASE, SPEC, FRAME, DEPTH, VISIBILITY, POINT, SPOT), step, eye)
        _equal(a, b, 'emissive update moved geometry', eye)
        changed = _different(before[EMISSION], after[EMISSION])
        check(not np.any(changed & ~_pbr(a)), 'emissive update changed non-PBR data', eye)
        result['emission_changed'] += _count(changed)
    elif step == 8:
        _same(before, after, (*GEOMETRY, VISIBILITY, POINT), step, eye)
        result['spot_changed'] += _count(_different(before[SPOT], after[SPOT]))
    elif step in (12, 13):
        _same(before, after, GEOMETRY, step, eye)
        _bypass(before, after, step, eye, result)
    else:
        _same(before, after, (*GEOMETRY, VISIBILITY, POINT, SPOT), step, eye)
        if step == 15:
            result['max_composition_error'] = max(result['max_composition_error'], _unblended(after))


def analyse(direct_path, shared_path):
    """Map both files, processing one view at a time. Return anonymous counts."""
    from collections import Counter

    direct, shared = _read(direct_path), _read(shared_path)
    steps = [Counter() for _ in range(SHAPE[0])]
    views = {}
    for eye, side in enumerate(EYES):
        row = views[side] = dict(avatar=_activity(), world=_activity(),
                                body_pixels_by_step=[], attachment_pixels_by_step=[],
                                pbr_pixels=0, legacy_pixels=0, legacy_south_pole_pixels=0)
        for step in range(SHAPE[0]):
            frame = direct[step, eye]
            for channel in range(SHAPE[2]):
                check(np.isfinite(frame[channel]).all(), 'non-finite output', step, eye, channel)
                _equal(frame[channel], shared[step, eye, channel], 'direct vs shared', step, eye, channel)
            _inspect(frame, row, step, eye)
            if step:
                _transition(direct[min(step-1, 11), eye], frame, step, eye, steps[step])
        check(all(a+b > 0 for a,b in zip(row['body_pixels_by_step'], row['attachment_pixels_by_step'])),
              'avatar missing from view', eye)

    check(sum(v['legacy_south_pole_pixels'] for v in views.values()), 'legacy south pole untested')
    for key in VIS:
        check(sum(v[group]['shadowed'][key] for v in views.values() for group in ('avatar', 'world')),
              'shadow never visible', key)
    for step in range(1, len(steps)):
        if step != 2:
            check(steps[step]['hdr_changed'], 'inactive HDR control', step)
    check(steps[1]['depth_changed'] and steps[3]['packed_changed'], 'camera or packed map inactive')
    check(steps[4]['newly_covered']+steps[4]['newly_exposed'] and steps[4]['fixed_samples_changed'],
          'cutout or its fixed shadow was inactive')
    check(steps[5]['point_changed'] and steps[7]['emission_changed'] and steps[8]['spot_changed'],
          'point, emission or cookie inactive')
    for step in (6, 9, 10, 11):
        check(steps[step]['changed_avatar_depth'] and steps[step]['moving_samples_changed'] and
              steps[step]['fixed_samples_checked'], 'pose control inactive', step)
    for i, key in enumerate(VIS):
        check(steps[13-i%2][key+'_attenuated_avatar'] > 0, 'inactive shadow on avatar', key)
        for side, v in views.items():
            check(v['avatar']['fractional'][key] > 0, 'no partial shadow on avatar', side, key)
    check(steps[14]['hdr_changed'] < steps[15]['hdr_changed'], 'missing single-layer glass coverage')
    return dict(steps=SHAPE[0], eyes=SHAPE[1], taps_per_eye=SHAPE[2],
                images_compared=int(np.prod(SHAPE[:3])), rgba_pixels_compared=int(np.prod(SHAPE[:-1])),
                bit_mismatches=0, visibility_epsilon=EPS, views=views,
                changes_by_step={str(i): dict(c) for i,c in enumerate(steps) if i},
                avatar_pixels=sum(v['avatar']['pixels'] for v in views.values()))
