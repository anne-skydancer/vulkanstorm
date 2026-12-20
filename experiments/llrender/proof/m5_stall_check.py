# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify consecutive M5 stall reports with a controlled signed-out sleep."""
import json
import os
from pathlib import Path
import re
import tempfile
import time

import m5_viewer as viewer
from m5_viewer import require


def rows(log, marker):
    for line in log.splitlines():
        if marker in line:
            yield dict(re.findall(r'(\w+)=(\S+)', line.split(marker, 1)[1].decode('ascii')))


def check(log):
    # Check every reported interval, including context frames. Integer division
    # at output loses less than one microsecond per nonempty phase.
    seen = previous = loss = 0
    triggers, severe, candidates = [], 0, {}
    login = log.index(b'--> STATE_LOGIN_WAIT')
    signed_out = {int(r['id']) for r in rows(log[login:], b'M5 interval ')}
    for row in rows(log, b'M5 interval '):
        serial, wall, gap = (int(row[k]) for k in ('id', 'wall_us', 'gap_us'))
        require(serial > previous and row['world'] == '0', 'invalid frame order or live world')
        previous = serial
        seen += 1
        phases = {}
        for token in row['phases_us'].rstrip(',').split(','):
            name, elapsed, calls = token.split('/')
            require(name not in phases and elapsed.isdigit() and calls.isdigit(), 'invalid phase')
            phases[name] = (int(elapsed), int(calls))
        delta = wall - sum(t for t, _ in phases.values())
        require(0 <= delta < len(phases), 'exclusive phase accounting mismatch')
        loss = max(loss, delta)
        if row['role'] != 'trigger':
            require(max(wall, gap) < 1_000_000, 'severe interval suppressed')
            continue
        triggers.append(serial)
        require(max(wall, gap) >= 100_000, 'premature trigger')
        severe += max(wall, gap) >= 1_000_000
        sleep, count = phases.get('background', (0, 0))
        if serial in signed_out and sleep >= 1_000_000 and 2*sleep > wall and count == 1:
            candidates[serial] = dict(id=serial, wall_us=wall, background_us=sleep, cpu_us=int(row['cpu_us']))
    pair = next(([candidates[i], candidates[i+1]] for i in candidates if i+1 in candidates), None)
    require(pair, 'missing consecutive signed-out one-second background stalls')

    pressure = []
    for row in rows(log, b'M5 pressure '):
        pressure.append(int(row['id']))
        require(int(row['age_us']) >= 0, 'missing pressure baseline')
        for key in ('commit_free_kib', 'commit_limit_kib', 'phys_free_kib', 'private_kib', 'working_kib', 'faults'):
            before, after = map(int, row[key].split('/'))
            require(min(before, after) >= 0, 'invalid pressure sample')
            if key in ('commit_limit_kib', 'private_kib', 'working_kib'):
                require(min(before, after) > 0, 'empty pressure sample')
    require(pressure == triggers, 'trigger and pressure records differ')

    summaries = list(rows(log, b'M5 stalls '))
    require(summaries, 'missing shutdown stall summary')
    summary = {k: int(summaries[-1][k]) for k in
               ('frames', 'slow', 'severe', 'triggers', 'max_wall_us', 'max_gap_us', 'max_reporting_us')}
    require(summary['frames'] >= previous >= seen and summary['slow'] <= summary['frames'] and
            summary['slow'] >= summary['triggers'] == len(triggers) >= summary['severe'] == severe >= 2 and
            summary['max_wall_us'] >= max(r['wall_us'] for r in pair), 'inconsistent shutdown counters')
    return dict(**summary, pressure_samples=len(pressure), max_rounding_us=loss, adjacent=pair)


def main():
    require(os.name == 'nt', 'M5 stall check requires Windows')
    for folder in (viewer.STAGE, viewer.TMP, viewer.REPORTS):
        require(folder.resolve(strict=True) == folder, 'redirected stage, scratch or reports')
    os.environ['TEMP'] = os.environ['TMP'] = os.environ['TMPDIR'] = str(viewer.TMP)
    import observe
    viewer.check_stage()
    build = json.loads((viewer.REPORTS/'build.json').read_bytes())
    binary = viewer.digest(viewer.EXE)
    require(binary == build['binary_sha256'] and viewer.digest(viewer.TARGETS) == build['targets_sha256'],
            'build receipt mismatch')
    scratch = Path(tempfile.mkdtemp(prefix='m5-stall-', dir=viewer.TMP))
    proc, _ = observe.launch(viewer.EXE, scratch, stall_check=True)
    try:
        observe.ready(proc, scratch=scratch)
        deadline = time.monotonic()+120
        while not observe.login_ready(scratch):
            require(proc.poll() is None and time.monotonic() < deadline, 'failed to reach login')
            time.sleep(.5)
        deadline = time.monotonic()+20
        while observe.login_log(scratch).partition(b'--> STATE_LOGIN_WAIT')[2].count(b'role=trigger') < 3:
            require(proc.poll() is None and observe.login_ready(scratch) and time.monotonic() < deadline,
                    'did not receive three signed-out stall reports')
            time.sleep(.25)
    finally:
        # An early window can be the short-lived splash screen. Resolve
        # the current client by the scratch child's PID after login loads.
        observe.finish_prelogin(proc, scratch, None)

    log = observe.login_log(scratch)
    require(proc.returncode == 0 and b'Goodbye!' in log and observe.login_ready(scratch),
            'unclean or attended session')
    require(not re.search(rb' ERROR #|GL[ _]ERROR|(?:shader.*fail|fail.*shader)', log, re.I),
            'viewer, shader or GL error')
    device = dict(frames=[])
    viewer.device_events(log, device)
    require(device['counters']['worlds'] == 0 and viewer.digest(viewer.EXE) == binary,
            'live world or changed executable')
    viewer.save(viewer.REPORTS/'burst.json',
                dict(binary_sha256=binary, passed=True, signed_out=True, yield_ms=1050, **check(log)))


if __name__ == '__main__':
    main()
