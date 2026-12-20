# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare the two owner-selected clips and match their UTC windows to viewer mode markers."""
import argparse
from datetime import datetime, timedelta
from pathlib import Path
import hashlib
import json
import re
import subprocess

import numpy as np


OUTPUT = Path(__file__).resolve().parents[1]/'evidence/m5-candles.json'


def routing_example():
    # Counterexample for the two gates, independent of any captured lamp.
    # Extract the current bounds. Stop on changed logic instead of carrying
    # a stale explanation into a future render path.
    viewer = Path(__file__).resolve().parents[3]/'indra/newview'
    lights = (viewer/'llprojectorshadows.cpp').read_text(encoding='utf-8')
    pipeline = (viewer/'pipeline.cpp').read_text(encoding='utf-8')
    gate = re.search(r'volume->getLightRadius\(\) < ([.\d]+)f \|\| volume->getLightLinearColor\(\)'
                     r'\.magVecSquared\(\) < ([.\d]+)f', lights)
    emit = re.search(r'LLColor3 col = volume->getLightLinearColor\(\) \* light_scale;\s*'
                     r'if \(col.magVecSquared\(\) < ([.\d]+)f\)', pipeline)
    if not gate or not emit or 'if (!has_point_shadow)' not in pipeline:
        raise ValueError('revisit point-light routing')
    radius, shadow = map(float, gate.groups())
    draw = float(emit[1])
    steps = []
    for level in (21, 20, 21):
        power = 3*(level/255)**2
        steps.append(dict(intensity_byte=level, squared_rgb=round(power, 7),
                          passes_light_energy=power >= draw, passes_shadow_gate=5 >= radius and power >= shadow))
    return dict(case='White 5 m point lamp, main view, unit light scale. Arithmetic only, other gates held open.',
                min_radius=radius, shadow_energy=shadow, light_energy=draw, steps=steps)


def measure(path, log, start, w, h, count, snow, paving, legacy):
    info = subprocess.check_output(['ffprobe', '-v', 'error', '-select_streams', 'v:0',
                                    '-show_entries', 'stream=width,height,avg_frame_rate,pix_fmt:format_tags=creation_time',
                                    '-of', 'json', path])
    meta = json.loads(info)
    video, = meta['streams']
    stamp = datetime.fromisoformat(meta['format']['tags']['creation_time'])
    if (video['width'], video['height'], video['avg_frame_rate'], video['pix_fmt']) != (w, h, '30/1', 'yuv420p') or stamp.strftime('%Y%m%d%H%M%S') != start:
        raise ValueError('unexpected recording')
    # No RGB conversion. Take decoded 8-bit Y on the snow strip and the paving below it.
    x0, x1 = w//3, 3*w//5
    with subprocess.Popen(['ffmpeg', '-v', 'error', '-i', path, '-map', '0:v:0', '-vf', 'extractplanes=y',
                           '-fps_mode', 'passthrough', '-f', 'rawvideo', '-'], stdout=subprocess.PIPE) as proc:
        values = []
        while data := proc.stdout.read(w*h):
            frame = np.frombuffer(data, np.uint8).reshape(h, w)
            values.append([frame[y:y+84, x0:x1].mean() for y in (snow, paving)])
        if proc.wait() or len(values) != count:
            raise ValueError('frame count mismatch')
    centers = np.array(values)
    d, f = np.diff(centers, axis=0).T
    # Compare identical thresholds and report how sensitive counts are to that choice.
    jumps = {}
    for threshold in (30, 40, 50, 60):
        large = abs(d) >= threshold
        jumps[str(threshold)] = dict(transitions=int(large.sum()),
            immediate_reversals=int((large[:-1] & large[1:] & (d[:-1]*d[1:] < 0)).sum()),
            paving_same_direction=int((large & (d*f > 0)).sum()))

    # Round out to whole UTC seconds. Block counts use their emission time.
    begin = stamp.strftime('%Y-%m-%dT%H:%M:%SZ')
    end = (stamp+timedelta(seconds=(count+29)//30)).strftime('%Y-%m-%dT%H:%M:%SZ')
    rows = [line for line in log if begin <= line[:20] < end]
    alpha = [line for line in rows if ' : M5 ordered alpha ' in line]
    shadow = [line for line in rows if ' : ShadowWorkV1 ' in line]
    pages = [line for line in rows if ' : VirtualCoverageV1 ' in line]
    if not alpha or any('samples=8 ' not in line or 'consistent=1 ' not in line for line in alpha):
        raise ValueError('missing or inconsistent temporal alpha stream')
    if bool(shadow) == legacy or bool(pages) == legacy:
        raise ValueError('wrong shadow control')
    def total(lines, key):
        return sum(int(re.search(rf'\b{key}=(\d+)\b', line)[1]) for line in lines)

    return dict(sha256=hashlib.sha256(path.read_bytes()).hexdigest(), start_utc=begin, log_end_exclusive_utc=end,
        frames=count, size=[w, h], x_half_open=[x0, x1], snow_y=snow, paving_y=paving, height=84,
        snow_Y_min_median_max=np.round(np.percentile(centers[:, 0], [0, 50, 100]), 2).tolist(),
        snow_Y_frames_3_to_5=np.round(centers[3:6, 0], 2).tolist(), snow_Y_below_70=int((centers[:, 0] < 70).sum()),
        absolute_delta_Y=jumps, alpha_reports=len(alpha), shadow_blocks=len(shadow), coverage_blocks=len(pages),
        coverage=dict(requested=total(pages, 'requested'), missing=total(pages, 'missing'),
                      incomplete=total(pages, 'incomplete'), failed=total(shadow, 'failed'),
                      fallback=total(shadow, 'fallback'), stale=total(shadow, 'stale')) if pages else None)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ('stochastic', 'legacy', 'log'):
        parser.add_argument(arg, type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    with args.log.open(encoding='utf-8-sig', errors='replace') as source:
        log = [line for line in source if '2026-12-20T00:07:' <= line[:17] < '2026-12-20T00:10:']
    if not (any('ProxyCasterV1 bypass Legacy' in line and line.startswith('2026-12-20T00:08:21') for line in log)
            and any('Virtual shadow pages enabled' in line and line.startswith('2026-12-20T00:09:35') for line in log)):
        raise ValueError('missing logged shadow switches around Legacy')
    result = dict(spdx='GPL-3.0-or-later', fps=30,
        independent_example=routing_example(),
        stochastic=measure(args.stochastic, log, '20261220000707', 1056, 938, 471, 496, 690, False),
        legacy=measure(args.legacy, log, '20261220000905', 828, 820, 617, 346, 515, True),
        scope='Decoded luma units. Different crops and animation times. No common frame, lamp identity or shader branch inferred.')
    if args.record:
        OUTPUT.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    if result != json.loads(OUTPUT.read_bytes()):
        raise ValueError('candle evidence changed')
    print('PASS all 1,088 recorded frames and both shadow modes')


if __name__ == '__main__':
    main()
