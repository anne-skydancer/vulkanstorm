# SPDX-License-Identifier: GPL-3.0-or-later
"""Count shared geometry in two local M1GM series without publishing identifiers."""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import struct

from room import ATTACHED, AVATAR, CONTROL, CONTROLLER, RIGGED, Revisions, load, require

EVIDENCE = Path(__file__).resolve().parents[1] / 'evidence'
OUTPUT = EVIDENCE / 'room-repeats.json'


def stream_key(part):
    # Same canonical partition as room_study.measure(). Keep poses and state separate.
    h = sha256(struct.pack('<II', len(part.vertices), len(part.indices)))
    h.update(part.vertices)
    h.update(part.indices)
    return h.digest()


def candidate(obj, mesh, part):
    mat = part.material
    return (obj.casts and not obj.uncertain and not mesh.issues and not mesh.parent[0]
            and not obj.flags & (AVATAR | ATTACHED | RIGGED | CONTROL)
            and len(part.palette) == 1 and mat.alpha == 0
            and (not mat.texture or mat.pixels is not None))


def repeats(groups):
    sizes = [len(rows) for rows in groups.values()
             if len({key for key, _ in rows}) > 1 and len({pose for _, pose in rows}) > 1]
    return len(sizes), sum(sizes)


def measure(folder):
    if (folder / 'packets').is_dir():
        folder /= 'packets'
    paths = sorted(folder.glob('*.m1'), key=lambda p: int(p.stem))
    require(paths and not list(folder.glob('*.partial')), 'missing or incomplete packets')
    require({p.stem for p in paths} == {p.stem for p in folder.glob('*.m1g')},
            'missing or unpaired geometry')
    history, previous, seen = Revisions(), {}, set()
    totals = Counter()
    last = None
    for path in paths:
        frame = load(path)
        scene = frame.scene
        require(scene.tick == int(path.stem), 'wrong sample identity')
        if not scene.world:
            continue
        require(last is None or scene.tick == last + 1, 'nonconsecutive world samples')
        last = scene.tick
        history.advance(frame)
        streams, current = {}, {}
        shape, state = defaultdict(list), defaultdict(list)
        totals['samples'] += 1
        totals['static_shadow_candidates'] += len(history.static)
        for slot, mesh in frame.meshes.items():
            if mesh.kind == CONTROLLER:
                continue
            obj = scene.items[slot]
            category = 'body' if obj.flags & AVATAR else 'worn' if obj.flags & ATTACHED else 'world'
            totals['limited_meshes'] += bool(mesh.issues & 8)
            if mesh.parts and not mesh.issues:
                current[obj.key] = (mesh.geometry, mesh.pose)
                if obj.key in previous:
                    old_geometry, old_pose = previous[obj.key]
                    totals['continued_meshes'] += 1
                    if mesh.geometry == old_geometry:
                        totals['unchanged_geometry'] += 1
                        totals['unchanged_geometry_changed_pose'] += mesh.pose != old_pose
            for part in mesh.parts:
                key = stream_key(part)
                size = part.vertices.nbytes + part.indices.nbytes
                totals['parts'] += 1
                totals[category + '_parts'] += 1
                totals['expanded_bytes'] += size
                totals[category + '_bytes'] += size
                streams[key] = size
                if candidate(obj, mesh, part):
                    totals['rigid_candidates'] += 1
                    instance = obj.key, part.palette.tobytes()
                    shape[key].append(instance)
                    state[key, mesh.material, part.face].append(instance)
        previous = current
        totals['unique_streams_per_sample_sum'] += len(streams)
        totals['unique_bytes_per_sample_sum'] += sum(streams.values())
        totals['first_seen_bytes'] += sum(size for key, size in streams.items() if key not in seen)
        seen.update(streams)
        for label, groups in [('geometry', shape), ('geometry_and_recorded_material', state)]:
            count, members = repeats(groups)
            totals[label + '_groups'] += count
            totals[label + '_parts'] += members
        del frame

    require(totals['samples'] and totals['parts'], 'empty series')
    require(totals['geometry_and_recorded_material_parts'] <= totals['geometry_parts']
            <= totals['rigid_candidates'] <= totals['parts'], 'invalid repeat accounting')
    require(totals['first_seen_bytes'] <= totals['unique_bytes_per_sample_sum']
            <= totals['expanded_bytes'], 'invalid storage accounting')
    return dict(totals)


def report(a, b):
    series = {'A': measure(a), 'B': measure(b)}
    # Independent reference totals already recorded for series A.
    ref = json.loads((EVIDENCE / 'room-coverage.json').read_bytes())
    require(series['A']['expanded_bytes'] == ref['vertex_index_bytes']
            and series['A']['first_seen_bytes'] == ref['unique_vertex_index_bytes']
            and series['A']['parts'] == sum(row['parts'] for row in ref['world'])
            and series['A']['unique_bytes_per_sample_sum'] ==
            sum(row['storage']['unique_within_sample'] for row in ref['world']),
            'series A does not match the admitted geometry reference')
    return dict(spdx='GPL-3.0-or-later', series=series, method=[
        'Sum admitted non-controller part occurrences across sparse world samples. '
        'Body takes precedence over worn. World is the remainder, including moving objects.',
        'Group vertex and index bytes by SHA-256 including both element counts. '
        'First seen assumes unlimited residency. Bytes exclude poses, textures and metadata.',
        'Compare consecutive issue-free, nonempty meshes by object generation. Geometry includes '
        'face partition and palette size. Pose changes include transforms, joints and palettes.',
        'Static shadow candidates use the conservative shadow history. This does not classify '
        'all static geometry. Limited meshes count capacity exclusions.',
        'Rigid candidates are enabled, unhidden, outside the HUD, without issues, uncertainty, '
        'skeleton parent, attachment, rigging, avatar or controller flags. Require one matrix, '
        'opaque alpha policy and a captured base image when a texture is specified.',
        'Each repeated group within one sample requires distinct objects and distinct matrices. '
        'The stricter grouping also matches the whole recorded mesh material and face ordinal.'
    ], limits=[
        'Samples include off-camera objects and loading effects. Geometry admission is capped.',
        'M1GM sorts by object slot. Draw adjacency cannot be recovered. Full shader, texture, '
        'buffer and pipeline bindings are absent. Matching groups do not prove legal instancing.',
        'No viewer draw counts, buffer switches, upload traffic, timings or FPS are measured here.'
    ])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('a', type=Path)
    parser.add_argument('b', type=Path)
    parser.add_argument('--record', action='store_true', help='save anonymous aggregate evidence')
    args = parser.parse_args()
    result = report(args.a, args.b)
    if args.record:
        OUTPUT.write_text(json.dumps(result, indent=2, allow_nan=False) + '\n',
                          encoding='utf-8', newline='\n')
    require(result == json.loads(OUTPUT.read_bytes()), 'aggregate evidence changed')
    for label, row in result['series'].items():
        print('PASS', label, row['samples'], 'samples,', row['geometry_and_recorded_material_parts'],
              'matching part occurrences in', row['geometry_and_recorded_material_groups'], 'groups')
