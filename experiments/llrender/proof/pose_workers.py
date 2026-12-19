# SPDX-License-Identifier: GPL-3.0-or-later
"""Time a fixed CPU worker pool on the six complete M1 fitted wearer poses.

python -B pose_workers.py <room folder> [--record]
"""
import argparse
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile

import proxy_fitted_self as fit
import numpy as np
from replay import require, sha

HERE = Path(__file__).resolve().parent
TMP = HERE.parents[2] / '.fixture-tmp/m01'
HEADER = fit.crowd.HEADER
SOURCE = Path(__file__).with_suffix('.cpp')
TARGET = fit.TARGET.with_name('pose_workers.json')
BIND = np.dtype([('position', '<f4', 3), ('joints', '<u4', 4), ('weights', '<f4', 4)])
FLAGS = '-std=c++20 -O3 -mavx2 -ffp-contract=off -pthread -static -Wall -Wextra -Werror'.split()


def packets(folder):
    replay = fit.crowd.tr.st
    expected = json.loads(fit.TARGET.read_bytes())['selection']
    census = json.loads(fit.crowd.rpt.TARGET.read_bytes())['poses']
    cache, frames = {}, []
    stream = io.BytesIO()
    for (tick, key, box, _), source, prior in zip(replay.assignments(folder), census, expected, strict=True):
        parts = []
        xyz, _, _, coverage, digest = replay.geometry(folder, tick, key, box,
            on_part=lambda p, i, k: parts.append((p, i, k == 'body')))
        require(coverage['complete_linked_geometry'] and tick == source['tick'] == prior['tick']
                and digest == source['geometry_sha256'], 'pose census changed')
        vertices, palettes, reference = [], [], []
        slots = attachments = classic = 0
        for part, offset, body in sorted(parts, key=lambda x: x[1]):
            if part.material.base[3] == 0:
                continue
            tri, _, _ = fit.selection(part, body, cache)
            if tri is None or (not body and attachments + len(tri) > fit.CAP):
                require(not body, 'classic body incomplete')
                continue
            if body:
                classic += len(tri)
            else:
                attachments += len(tri)
            # Match first-use compaction within each face, preserving its own palette.
            ids, order = np.unique(tri.ravel(), return_index=True)
            ids = ids[np.argsort(order)]
            src = part.vertices[ids]
            require(src['joints'].max() < len(part.palette), 'bad palette address')
            v = np.empty(len(ids), BIND)
            v['position'], v['joints'], v['weights'] = src['position'], src['joints'] + slots, src['weights']
            vertices.append(v)
            palettes.append(part.palette.transpose(0, 2, 1))
            reference.append(xyz[ids + offset])
            slots += len(part.palette)
        bind = np.concatenate(vertices)
        palette = np.ascontiguousarray(np.concatenate(palettes), '<f4')
        require(attachments == prior['attachment_triangles'] and classic == prior['classic_triangles']
                and len(bind) == prior['total_vertices'] and len(palette) == slots, 'fitted selection drift')
        stream.write(struct.pack('<II', len(bind), slots))
        stream.write(bind.tobytes())
        stream.write(palette.tobytes())
        stream.write(np.asarray(np.concatenate(reference), '<f4').tobytes())
        frames.append(dict(tick=tick, vertices=len(bind), triangles=classic+attachments, parts=len(vertices),
                           matrices=slots, bytes_if_copied=bind.nbytes+palette.nbytes))
    require(len(frames) == 6, 'missing wearer pose')
    return stream.getvalue(), frames


def summarize(samples):
    result = {}
    for i, method in enumerate(('serial', 'pool', 'copy_and_pool')):
        values = samples[:, i]
        result[method] = dict(p50_ms=float(np.median(values)), p95_ms=float(np.percentile(values, 95)))
        if i:
            result[method].update(median_paired_saving_ms=float(np.median(samples[:, 0]-values)),
                                  faster_pairs=int((values < samples[:, 0]).sum()))
    return result


def run(folder):
    TMP.mkdir(parents=True, exist_ok=True)
    os.environ.update(TEMP=str(TMP), TMP=str(TMP))
    compiler = subprocess.check_output(['g++', '--version'], text=True).splitlines()[0]
    with tempfile.TemporaryDirectory(dir=TMP, prefix='pose_workers-') as tmp:
        exe = Path(tmp) / 'pose_workers.exe'
        subprocess.run(['g++', *FLAGS, '-I', HEADER.parent, SOURCE, '-o', exe], cwd=tmp, check=True)
        data, frames = packets(folder)
        output = subprocess.check_output([exe], cwd=tmp, input=data).decode('ascii').splitlines()
    status, workers, differences, error = output[0].split()
    require(status == 'checked' and int(workers) == 4, 'equivalence check missing')
    samples = np.loadtxt(output[1:])
    require(samples.shape == (48 * len(frames), 3) and np.isfinite(samples).all() and (samples > 0).all(),
            'invalid timings')
    for i, frame in enumerate(frames):
        frame['wall'] = summarize(samples[i::len(frames)])
    sources = [Path(__file__), SOURCE, HEADER, Path(fit.__file__), fit.TARGET,
               fit.proxy_reduce.SOURCE, fit.proxy_reduce.SOURCE.with_suffix('.cpp')]
    return dict(spdx='GPL-3.0-or-later', compiler=compiler, flags=FLAGS, workers=int(workers),
                source_sha256={f.name: sha(f.read_bytes()) for f in sources},
                poses=frames, vertices_in_cycle=sum(f['vertices'] for f in frames),
                pool_position_bit_mismatches=0, rejected_bad_batches=len(frames),
                independent_float_components_different=int(differences), independent_max_abs_m=float(error),
                warmup_cycles=6, measured_cycles=48, pairs_per_comparison=len(samples), wall=summarize(samples),
                scope=[
                    'Six loaded M1 poses of one recorded wearer. Warm reduced classic and nonzero-alpha attachment vertices. Same selection and approximation limits as proxy-fitted-self.json.',
                    'Native llproxy::skin on immutable packed binds and per-part palettes with rebased joint offsets. No live viewer pointers. All serial and worker outputs checked byte for byte every pass.',
                    'Independent room.skin double precision reference rounded to float32, tolerance one adjacent float per component. Bad last-worker joint rejects each test batch before timing.',
                    'Wall time covers one complete pose. Four persistent workers, disjoint contiguous vertex ranges, one dispatch and synchronous completion. Main thread waits. Order rotates each cycle.',
                    'Pool uses pinned inputs. Copy-and-pool also copies all bind and palette bytes once to preallocated storage on the caller. No overlap, deduplication or concurrent generations.',
                    'Excludes gathering, viewer traversal, reduction, palette creation, weight decoding, allocation, indices, GPU work, contention in a live viewer and thread startup. No crowd or frame-rate extrapolation.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    result = run(args.folder)
    if args.record:
        TARGET.write_text(json.dumps(result, indent=2)+'\n', encoding='utf-8', newline='\n')
    print(json.dumps({k: v for k, v in result.items() if k not in ('poses', 'source_sha256', 'scope')}, indent=2))
