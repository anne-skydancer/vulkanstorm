# SPDX-License-Identifier: GPL-3.0-or-later
"""M1 scalar transmission controls. Run with --record to replace the evidence."""
import argparse
from fractions import Fraction
from itertools import groupby, product
import json
import math
from pathlib import Path


OUTPUT = Path(__file__).resolve().parents[1] / 'evidence/opacity-models.json'
PANES = ((2., .6), (5., .2))
SWAPPED = ((2., .2), (5., .6))
RECEIVERS = (1., 4., 6.)


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def reference(panes, r, wall=math.inf):
    # A surface receives incident light before it attenuates outgoing light.
    return 0. if r > wall else math.prod(t for z, t in panes if z < r)


def encode(panes, capacity, wall=math.inf):
    # One cumulative depth stop per distinct distance. The opaque depth is
    # separate. A truncated prefix must never count as a complete sample.
    stops = []
    transmission = 1.
    for z, group in groupby(sorted(panes), key=lambda e: e[0]):
        if z >= wall:
            break
        if len(stops) == capacity:
            return None
        transmission *= math.prod(t for _, t in group)
        stops.append((z, transmission))
    return stops


def depth_controls():
    rows = []
    for panes in (PANES, SWAPPED):
        state = (min(z for z, _ in panes), max(z for z, _ in panes),
                 math.prod(t for _, t in panes))
        exact = [reference(panes, r) for r in RECEIVERS]
        # Switching the entire product on at either endpoint chooses one
        # plateau for every receiver between the two transparent surfaces.
        nearest, farthest = [[state[2] if z < r else 1. for r in RECEIVERS] for z in state[:2]]
        for wall in (4., math.inf):
            stops = encode(panes, 2, wall)
            check(stops == encode(reversed(panes), 2, wall), 'submission order')
            for r in (*RECEIVERS, 2., 5.):
                value = next((t for z, t in reversed(stops) if z < r), 1.) if r <= wall else 0.
                check(value == reference(panes, r, wall), 'depth stop')
        rows.append(dict(panes=panes, min_max_product=state, nearest=nearest, farthest=farthest,
                         ordered=exact, ordered_with_wall_at_4m=[reference(panes,r,4.) for r in RECEIVERS]))
    a,b = rows
    check(a['min_max_product'] == b['min_max_product'], 'expected identical packed data')
    check(a['ordered'][1] != b['ordered'][1], 'ambiguous interior')
    check(encode(PANES + ((3., .5),), 2) is None, 'overflow must invalidate')
    check(encode(PANES + ((2., .5),), 2) == [(2., .3), (5., .06)], 'equal depths')
    return dict(receivers_m=RECEIVERS, cases=rows, capacity=2, three_distinct_stops='overflow',
                min_max_product_worst_case_error_lower_bound=round(abs(a['ordered'][1]-b['ordered'][1])/2, 8))


def stochastic():
    # Enumerate equally likely threshold bins exactly. At transmissions 3/5
    # and 1/5 these bins give the same survival probabilities as uniform [0,1).
    # Trials are independent. Compare separate thresholds per pane to using
    # the same threshold for both panes within one trial.
    target = Fraction(3,25)
    rows = []
    for mode, draws in [('independent', 2), ('shared', 1)]:
        outcomes = list(product(range(5), repeat=draws))
        p = Fraction(sum(u[0] < 3 and u[-1] < 1 for u in outcomes), len(outcomes))
        check(p == (target if draws == 2 else Fraction(1,5)), 'survival probability')
        for n in (1, 16, 64, 256):
            bias = p - target
            variance = p*(1-p)/n
            # Exact binomial probabilities remove seed and trial-count noise
            # from the tail estimate. Each result estimates one scalar channel.
            errors = sorted((abs(Fraction(k,n)-target), math.comb(n,k)*p**k*(1-p)**(n-k))
                            for k in range(n+1))
            cdf = 0
            for error, probability in errors:
                cdf += probability
                if cdf >= Fraction(95,100):
                    break
            rows.append([mode, n, draws*n, 2*n, float(p), float(bias), round(float(variance),9),
                         round(math.sqrt(variance+bias*bias),8), round(float(error),8)])
    return dict(target=float(target), columns=['thresholds','trials','random_values','pane_tests',
                'mean','bias','variance','rmse','p95_absolute_error'], rows=rows)


def cosine_control():
    # Low-frequency numerical control on [0,L]. Each thin sheet is an impulse
    # of optical depth -log(t). Taper cosine coefficients linearly and integrate
    # from light to receiver. The finite series smears sharp depth transitions.
    length = 8.
    samples = 4096
    impulses = [(math.pi*z/length, -math.log(t)) for z,t in PANES]
    total = sum(tau for _,tau in impulses)
    rows = []
    for k in (3, 7, 15, 31):
        coeff = [2*(1-i/(k+1))*sum(tau*math.cos(i*x) for x,tau in impulses)/(math.pi*i)
                 for i in range(1,k+1)]

        def estimate(r):
            u = r/length
            tau = u*total + sum(c*math.sin(math.pi*i*u) for i,c in enumerate(coeff,1))
            return math.exp(-min(total, max(0., tau)))

        check(math.isclose(estimate(0),1) and math.isclose(estimate(length),.12), 'endpoints')
        positions = [(i+.5)*length/samples for i in range(samples)]
        values = [estimate(r) for r in positions]
        check(all(a+1e-12 >= b for a,b in zip(values,values[1:])), 'nonmonotone optical depth')
        errors = [abs(v-reference(PANES,r)) for r,v in zip(positions,values)]
        rows.append([k+1, round(estimate(4.),8), round(max(errors),8),
                     round(math.sqrt(sum(e*e for e in errors)/samples),8)])
    return dict(scope='First pane order, positive transmissions, tapered cosine integral, no opaque wall.',
                length_m=length, midpoint_samples=samples,
                columns=['coefficients_including_dc','at_4m','max_absolute_error','rmse'], rows=rows)


def verify(record=False):
    report = dict(spdx='GPL-3.0-or-later',
                  scope='Single light ray, one linear channel. Operation counts exclude early exits. No GPU timings.',
                  depth=depth_controls(), stochastic=stochastic(), cosine=cosine_control())
    encoded = (json.dumps(report, indent=2, allow_nan=False)+'\n').encode()
    if record:
        OUTPUT.write_bytes(encoded)
    check(OUTPUT.read_bytes() == encoded, 'opacity evidence differs')
    print('PASS. Depth stops, ambiguous packing, survival statistics and cosine control.', OUTPUT)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record', action='store_true')
    verify(parser.parse_args().record)
