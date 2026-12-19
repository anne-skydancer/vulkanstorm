# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay cached shadow indices with the viewer's rigged range selector and opaque skinning."""
import _ctypes
import argparse
from collections import Counter, defaultdict
from dataclasses import replace
import json
import os
from pathlib import Path
import tempfile

import reuse_skin as skin
import avatar_proxy as ap
import skin_cache
import numpy as np
from replay import require, sha
from room_gpu import Renderer, INDICES, COMMANDS

rr, rpt, tr = skin.rr, skin.rpt, skin.tr
TARGET = skin.TARGET.with_name('split-skin.json')


def geometry(folder, tick, key, bounds, centre, caches, expected):
    # Read the original bind inputs as in reuse_skin, then recover the exact
    # part keys and reducer input coordinates used by split_shadow.
    parts = []
    def visit(part, offset, kind):
        if part.material.base[3] != 0:
            parts.append((part, offset, kind))
    xyz, indices, active, coverage, digest = tr.st.geometry(folder, tick, key, bounds, on_part=visit)
    v, tri, nz, descriptors, _, _, _, meta = ap.geometry(folder, tick)
    require(digest == expected['geometry_sha256'] == meta['geometry_sha256'] and
            coverage['complete_linked_geometry'] and not coverage['parts_outside_padded_body_bounds'] and
            np.array_equal(v, (xyz-centre).astype('f4')) and np.array_equal(indices, tri) and
            np.array_equal(active, nz), 'changed or incomplete geometry')
    variants = dict(full=(parts, np.ascontiguousarray(tri[nz], 'u4')))
    rows = [p for p in descriptors if p[3]]
    reuse = {}
    for mm in (1, 2):
        name = f'mm{mm}'
        cache = caches[name]
        reduced, _, hits, misses = ap.proxy(v/mm, tri, descriptors, cache, 'mm1', 50000)
        # Preserve every part boundary and palette. Native selection reads
        # local uint16 indices, while GPU batches use global uint32 indices.
        subset = []
        for (part, offset, kind), (first, size, _, _, _, identity) in zip(parts, rows, strict=True):
            ids = cache[identity].ravel()
            require(first == offset and size == len(part.vertices) and ids.max() < size and
                    identity[:2] == (part.key, part.face), 'proxy crossed a part')
            subset.append((replace(part, indices=ids), offset, kind))
        require(hits+misses == len(parts), 'incomplete topology cache')
        reuse[name] = dict(reused=hits, rebuilt=misses)
        variants[name] = subset, reduced
    return xyz, v, variants, reuse


def prepare(lib, variants, xyz, v, views, faces):
    commands, arrays, stats, work = [], [], {}, {}
    first = offset = 0
    for name, (parts, ids) in variants.items():
        kept, _, _ = rr.native(lib, parts, xyz, ids, views)
        dense, dropped = rr.partition(parts, v, ids, faces, kept, lib.blockSize())
        stats[name] = dict(triangles=len(ids), commands=len(kept), indices_sha256=sha(ids),
                           commands_sha256=sha(kept), dense=len(ids)*len(faces),
                           rejected=int(dropped[:, 0].sum())//3)
        work[name] = {}
        for label, cmd in [('dense', dense), ('kept', kept), ('dropped', dropped)]:
            cmd[:, 2] += first
            commands.append(cmd)
            work[name][label] = [(offset, len(cmd))]
            offset += cmd.nbytes
        arrays.append(ids)
        first += ids.size
    return np.concatenate(arrays), np.concatenate(commands), stats, work


def measure(g, src, lib, folder, tick, key, bounds, caches, prior, pin):
    scene = rpt.vr.sample(folder/'packets'/f'{tick}.m1')
    centre, faces, lamps = rpt.point_faces(scene, bounds)
    require(len(faces) == prior['faces'] and lamps == prior['lamps'], 'point views changed')
    views = rr.matrices(centre, faces)
    xyz, v, variants, reuse = geometry(folder, tick, key, bounds, centre, caches, prior)
    ids, cmd, stats, work = prepare(lib, variants, xyz, v, views, faces)
    require(stats['full']['commands_sha256'] == pin['commands_sha256'], 'retained commands changed')
    gl = tr.Replay(g, src, faces, side=rpt.SIDE)
    skin.upload(g, variants['full'][0], xyz, views)
    g._put(INDICES, ids)
    g._put(COMMANDS, cmd)
    g.use(gl.cast)
    for name, batches in work.items():
        depth = rpt.read(gl, batches['kept'])
        require(np.array_equal(depth, rpt.read(gl, batches['dense'])) and
                not rpt.read(gl, batches['dropped']).any(), 'selector changed '+name+' depth')
        counters = rpt.pipeline_stats(gl, batches['kept'])
        row = stats[name]
        require(row['dense'] == row['rejected']+counters['submitted'], 'incomplete GPU partition')
        if name == 'full':
            require(sha(depth) == prior['depth_sha256'], 'skinned full depth changed')
            expected = prior['counters']['kept']
            require(counters['submitted'] == expected['submitted'], 'retained full submission changed')
            # Hardware vertex-cache hits can vary for an identical draw stream.
            row['invocation_delta_vs_reference'] = counters['vertex_invocations']-expected['vertex_invocations']
            reference = depth
        row.update(counters, covered=int(np.count_nonzero(depth)), **skin_cache.compare(reference, depth))
    times = rpt.times(gl, {name:batches['kept'] for name, batches in work.items()})
    for name, ns in times.items():
        require(len(ns) == rpt.RUNS and min(ns) > 0, 'missing timer samples')
        stats[name]['gpu_ms_p50_p95'] = tr.stats(ns).tolist()
    return dict(tick=tick, geometry_sha256=prior['geometry_sha256'], faces=len(faces), lamps=lamps,
                texels=reference.size, topology=reuse, variants=stats), times


def run(folder, lib):
    src, pins = skin.programs()
    reference = skin.TARGET.read_bytes()
    stream = skin_cache.TARGET.read_bytes()
    prior, witness = json.loads(reference), json.loads(stream)
    require(prior['sources'] == rr.sources() and prior['shader_functions'] == pins and
            prior['fixture_shader_sha256'] == sha(src['cast'].encode()) and
            witness['reference_sha256'] == sha(reference), 'reference sources changed')
    poses, caches, timings = [], defaultdict(dict), defaultdict(list)
    with Renderer(rpt.SIDE, rpt.SIDE) as gpu:
        for (tick, key, bounds, _), record, pin in zip(tr.st.assignments(folder), prior['poses'],
                                                       witness['poses'], strict=True):
            require(tick == record['tick'] == pin['tick'], 'pose order changed')
            pose, times = measure(gpu, src, lib, folder, tick, key, bounds, caches, record, pin)
            poses.append(pose)
            for name, ns in times.items():
                timings[name].extend(ns)
            print(tick, [p['submitted'] for p in pose['variants'].values()], flush=True)
        device, gl = gpu.info['device'], gpu.info['gl']
    totals = {k:sum(p[k] for p in poses) for k in ('lamps', 'faces', 'texels')}
    require(len(poses) == 6 and all(prior['summary'][k] == n for k,n in totals.items()) and
            prior['sources'] == rr.sources(), 'incomplete series or changed selector')
    summary = {}
    for name, ns in timings.items():
        rows = [p['variants'][name] for p in poses]
        counts = Counter()
        for row in rows:
            counts.update({k:v for k,v in row.items() if isinstance(v, int)})
        submitted = np.percentile([r['submitted'] for r in rows], [50,95], method='nearest')
        summary[name] = dict(counts, submitted_per_pose_p50_p95=submitted.tolist(),
                             gpu_ms_p50_p95=tr.stats(ns).tolist())
    return dict(spdx='GPL-3.0-or-later', device=device, gl=gl, sources=rr.sources(),
                shader_functions=pins, fixture_shader_sha256=prior['fixture_shader_sha256'],
                reference_sha256=sha(reference), command_witness_sha256=sha(stream),
                interior=rpt.vr.CORE, guard=rpt.vr.GUARD, warmup=rpt.WARM, runs_per_pose=rpt.RUNS,
                **totals, summary=summary, poses=poses,
                scope=['One complete avatar in six captured poses. Guarded point shadow faces only.',
                       'Cached first-seen part indices, reduced at 1 or 2 mm on the initial shape. No animated error bound.',
                       'Original opaque rigged shader functions with repacked weights and folded bind shape.',
                       'Body and rigid controls use identity skin. Both windings of all nonzero-base-alpha parts are opaque.',
                       'Native range rejection for each topology. Dense and rejected depths checked outside timing.',
                       'Lost, gained and changed D32F texels compare each retained topology to retained full geometry.',
                       'Primitive percentiles use nearest observed pose. GPU samples rotate order across all poses.',
                       'GPU elapsed includes the full array clear and one retained indirect batch with skinning.',
                       'Excludes CPU selection, reduction, transfers, textures, receivers, scene, live submission and crowd.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    parser.add_argument('--record', action='store_true')
    args = parser.parse_args()
    root = tr.REPO/'.fixture-tmp/m01'
    root.mkdir(exist_ok=True, parents=True)
    os.environ['TEMP'] = os.environ['TMP'] = str(root)
    with tempfile.TemporaryDirectory(dir=root) as work:
        lib = rr.build(Path(work))
        try:
            result = run(args.folder, lib)
        finally:
            _ctypes.FreeLibrary(lib._handle)
    if args.record:
        TARGET.write_text(json.dumps(result, indent=2, allow_nan=False)+'\n', encoding='utf-8', newline='\n')
    print(result['summary'])
