# SPDX-License-Identifier: GPL-3.0-or-later
"""Isolate total-alpha storage from stochastic sampling, reprojection and display mapping."""
import argparse
import json
from pathlib import Path

import numpy as np


def measure():
    # 0..1 in increasing binary16 bit order. Include all positive subnormals.
    values = np.arange(0x3c01, dtype=np.uint16).view(np.float16).astype(np.float32)
    rows = []
    for copies in range(1, 9):
        for other in (0., 1.):
            trans = np.zeros_like(values)
            for lane in range(8):
                trans += values if lane < copies else np.float32(other)
            rows.append(np.float32(1) - trans / np.float32(8))
    alpha = np.array(rows)
    aux = alpha.astype(np.float16).astype(np.float32)
    assert alpha.dtype == np.float32 and alpha.shape == (16, 15361)
    assert np.max(np.abs(alpha - aux)) == 1/4096
    assert np.array_equal(alpha <= 0, aux <= 0)
    i = np.flatnonzero(values == 1/4096).item()
    assert alpha[-1, i] == 1 - 1/4096 and aux[-1, i] == 1
    errors = []
    for background in (1, 4, 8, 32, 64):
        def over_black_foreground(a):
            # RGB of a black foreground over a lit background with ONE,
            # ONE_MINUS_SRC_ALPHA. Assume FP32 arithmetic, then target rounding.
            return (np.float32(background)*(np.float32(1)-a)).astype(np.float16).astype(np.float32)
        direct = over_black_foreground(alpha)
        reused = over_black_foreground(aux)
        errors.append(dict(background=background, changed=int((direct != reused).sum()),
                           max_abs=float(np.abs(direct - reused).max())))
    return dict(spdx='GPL-3.0-or-later',
                scope='Arithmetic sensitivity only. FP32 blend then nearest-even binary16 storage. '
                      'No GPU blend precision, visibility, time, scene distribution, tone mapping or display inference.',
                pattern='Each nonnegative half from 0 to 1 in the first N of 8 lanes, N from 1 to 8. '
                        'Remaining lanes all zero or all one. Includes repeat configurations.',
                rows=int(alpha.size), transmittances=len(values),
                max_alpha_error=float(np.abs(alpha - aux).max()),
                discard_changes=int(((alpha <= 0) != (aux <= 0)).sum()),
                rounded_opaque=int(((alpha < 1) & (aux == 1)).sum()),
                witness=dict(transmittance=float(values[i]), direct=float(alpha[-1, i]), aux=float(aux[-1, i])),
                black_over_background=errors)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    result = json.dumps(measure(), indent=2, allow_nan=False) + '\n'
    if parser.parse_args().record:
        path = Path(__file__).resolve().parents[1] / 'evidence/stochastic-alpha-roundtrip.json'
        path.write_bytes(result.encode('ascii'))
    print(result, end='')
