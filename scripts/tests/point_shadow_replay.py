# SPDX-License-Identifier: GPL-3.0-or-later
"""Private 512² sparse regression, invoked by point_shadow_pages.py.

Use the llrender-redesign checkout at 4d99fb833b3 and its original room
capture. The proof verifies packet and geometry hashes before playback. The
disk filter here is the original motion control. The separate --gl test
exercises the generated production receivers. GPU readbacks, conversions and
the C++ stream are deliberately synchronous and do not estimate viewer FPS.
"""
from collections import Counter
import ctypes as C
import json
import math
from pathlib import Path
import subprocess
import sys
import time
from unittest.mock import patch

import numpy as np

EXE, PROOF, ROOM = map(Path, sys.argv[1:4])
sys.path.insert(0, str(PROOF))
import point_feedback as feedback
import point_virtual as control
import point_virtual_gpu as gl
from point_quality import H, W, FACES, NEAR
from room_gpu import UINT, DEPTH_TEST, FRAMEBUFFER, ELAPSED, BLEND, FLOAT
from room_replay import viewpoint

# Reference counts use |signed temporal difference| > .25001, restricted
# to original world positions lit by both poses. Do not mask real motion.
EXPECTED = {12: (2, 1, 22400), 14: (7, 2, 47576), 16: (6, 2, 13525)}
ORIGIN_Y = 1200  # six dense 544² controls occupy rows 0..1087


def compiler():
    # Keep the original 384-key addressing in the independent delayed
    # queue and lookup. Collect 32x32 current bins per face for the planner.
    source = (PROOF/'point_virtual.slang').read_text()
    vote = 'return float4((projectRay(p,axis).key+.5)/192-1,0,0,1);'
    assert source.count('1024') == 3 and source.count(vote) == 1
    source = source.replace('1024', '512').replace('int2((q.uv+1)*4),0,7', 'int2((q.uv+1)*2),0,3')
    source = source.replace(vote, '''Projection q=projectRay(p,axis);
    int2 cell=clamp(int2((q.uv+1)*16),0,31);
    return float4((cell.x+.5)/16-1,(q.face*32+cell.y+.5)/96-1,0,1);''')
    native = EXE.parent/'native.slang'
    native.write_text(source)
    delayed = EXE.parent/'native_hints.slang'
    delayed.write_text((PROOF/'point_feedback.slang').read_text().replace('point_virtual.slang', native.name))
    build = gl.build

    def variant(tmp, name, *args, **kwargs):
        assert name in ('point_virtual.slang', 'point_feedback.slang')
        return build(tmp, native if name == 'point_virtual.slang' else delayed, *args, **kwargs)
    return variant


def demand(g):
    g._target(g.vote, g.output, 32, 192)
    g.enable(BLEND)
    g.blend(1, 1)
    g.begin(ELAPSED, g.query)
    g.clear(0x1800, 0, (C.c_float*4)())
    g.triangle(0, 0, 3*W*H)
    g.end(ELAPSED)
    g.disable(BLEND)
    votes = np.empty((6, 32, 32), np.float32)
    start = time.perf_counter_ns()
    g.subread(g.output, 0, 0, 0, 0, 32, 192, 1, 0x1903, FLOAT, votes.nbytes, votes.ctypes.data)
    g.timings['current_sync_cpu_ms'].append((time.perf_counter_ns()-start)/1e6)
    g._elapsed('current_votes')
    assert votes.min() >= 0 and votes.sum() <= 3*W*H and np.all(votes == votes.astype(int))
    return votes


def fine_votes(votes):
    out = np.zeros((6, 8, 8), np.uint32)
    out[:, :4, :4] = votes.reshape((6, 4, 8, 4, 8)).sum((2, 4), dtype=np.uint32)
    return out.flatten()


class Runner:
    def __init__(self):
        self.proc = subprocess.Popen([EXE, '--stream'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.address = {}

    def stop(self):
        self.proc.stdin.close()
        assert self.proc.wait(timeout=10) == 0

    def ask(self, line):
        print(line, file=self.proc.stdin, flush=True)
        out = self.proc.stdout.readline().strip().split()
        assert out
        return out

    def physical(self, slot):
        # The proof reserves six root slots. No roots are drawn or read.
        return (0, 3600) if slot < 6 else self.address[slot-6]

    def new(self, capacity, width):
        self.w, self.h = map(int, self.ask(f'start {capacity} {width}'))
        assert self.w*self.h <= capacity*160**2
        assert self.w < 4096 and self.h*2+ORIGIN_Y <= 4096

    def step(self, g, light, far, mask, i, budget, fail=False):
        rows = np.packbits(mask != 0, axis=2, bitorder='little').view('<u4').reshape(-1)
        # Immutable captured casters. The native cache must detect motion
        # from the actual light position, independent of the content ID.
        step = f'step {i+1} {max(0, i-2)} 1 {budget} ' + ' '.join(map(str, [*light, far/1.5, *rows]))
        answer = self.ask(step)
        stats = Counter()
        if answer[0] == 'plan':
            it = iter(map(int, answer[1:]))
            bank, area, count = next(it), next(it), next(it)
            assert area <= 100*budget and count <= budget
            stats.update(draws=count, raster_texels=area*256)
            regions = []
            for _ in range(count):
                f, x, y, x1, y1, dx, dy = [next(it) for _ in range(7)]
                assert 0 <= x < x1 <= 34 and 0 <= y < y1 <= 34
                assert 0 <= x+dx < x1+dx <= self.w//16 and 0 <= y+dy < y1+dy <= self.h//16
                runs = [[next(it) for _ in range(4)] for _ in range(next(it))]
                assert runs and all(x <= a < z <= x1 and y <= j < k <= y1 for a, j, z, k in runs)
                regions.append((f, x, y, x1, y1, dx, dy, runs))
            assert next(it, None) is None
            assert area == sum((x1-x)*(y1-y) for _, x, y, x1, y1, *_ in regions)
            stats.update(self.raster(g, light, far, regions, bank))
            answer = self.ask(str(int(not fail)))
        assert answer[0] == 'result'
        state = int(answer[1])
        cells = np.asarray(list(map(int, answer[2:]))).reshape((6, 3))
        if state:
            assert np.all(cells == -1)
            return state, None, stats
        self.address.clear()
        pages = {}
        for f, (b, x, y) in enumerate(cells):
            if b < 0:
                assert not mask[f].any()
                continue
            self.address[f] = (x, y+ORIGIN_Y+b*self.h)
            pages.update({f*64+k: f for k in range(64)})
        return state, pages, stats

    def raster(self, g, light, far, regions, bank):
        # Reuse the same 544-square projection and origin as dense. Only
        # the scissor and native D32F copies differ from the reference.
        size = 544
        g.width = g.height = size
        g.bind(FRAMEBUFFER, g.scene_fb)
        g.viewport(0, 0, size, size)
        g.enable(DEPTH_TEST)
        g.enable(gl.SCISSOR)
        g.use(g.draw)
        g.begin(ELAPSED, g.query)
        copies = area = 0
        for f, x, y, x1, y1, dx, dy, runs in regions:
            cam = gl.Camera(light, *FACES[f], 2*math.atan(size/512), NEAR, far)
            stats = g._view(cam, [])
            assert stats['opaque'] and not stats['blended']
            g.scissor(16*x, 16*y, 16*(x1-x), 16*(y1-y))
            g.clear(0x1801, 0, C.byref(C.c_float(0)))
            g.elements(4, UINT, 0, stats['opaque'], 0)
            for a, j, z, k in runs:
                g.copy(g.targets[1], 0x0DE1, 0, 16*a, 16*j, 0, g.atlas, 0x0DE1, 0, 16*(a+dx),
                       ORIGIN_Y+bank*self.h+16*(j+dy), 0, 16*(z-a), 16*(k-j), 1)
                copies += 1
                area += (z-a)*(k-j)*256
        g.end(ELAPSED)
        g.disable(gl.SCISSOR)
        g._elapsed('native')
        return dict(copies=copies, copied_texels=area)


def compare(a, b):
    bad = np.any(a.view('u4') != b.view('u4'), axis=-1)
    assert not bad.any(), (bad.sum(), abs(a-b).max(), a[bad][:3], b[bad][:3])


def view(g, eye, height):
    mask, rs = g.floor(eye, height)
    data = np.zeros((H, W, 4), np.float32)
    data[mask, :3], data[mask, 3] = rs-eye.eye, 1
    return eye, data


def setview(g, eye, data, light, far):
    g.upload(g.positions, 0, 0, 0, W, H, 0x1908, 0x1406, data.ctypes.data)
    g.configure(light-eye.eye, far)


def whole(g, runner, cam, lamps, tick, pressure_index):
    results = []
    failure = {}
    for j, (light, far, valid) in enumerate(lamps):
        g.configure(light-cam.eye, far)
        votes = demand(g)
        capacity = 6+int(np.count_nonzero(fine_votes(votes)))
        # One budgeted rectangle per bank. Choose the row pitch once
        # from the initial demand. Never change it during a camera walk.
        rows = [np.flatnonzero(face.any(axis=1)) for face in votes if face.any()]
        height = int(max(y[-1]-y[0]+3 for y in rows))
        width = min(max(38, math.isqrt(capacity*100)), capacity*100//height)
        runner.new(capacity, width)
        g.raster(light, far, 'dense')
        ref = g.shade()
        assert np.array_equal(ref[..., 0] >= 0, valid)
        state, cells, stats = runner.step(g, light, far, votes, 0, capacity)
        assert not state, ('whole fallback', tick, j, capacity, state)
        compare(g.shade(cells), ref)
        results.append(dict(tick=tick, index=j, receivers=int(valid.sum()), capacity=capacity,
                            width=runner.w, height=runner.h, **stats))
        if j == pressure_index:
            # A separate fault trial. Fail a real submitted replacement,
            # refuse both in-flight banks, then reuse the original pose.
            limit = EXPECTED[tick][1]
            extra = np.zeros_like(votes)
            extra[:limit, 16, 16] = 1
            moved = light+np.array([.18, -.07, 0.])
            failed, lookup, submitted = runner.step(g, moved, far, extra, 1, limit, fail=True)
            assert failed == 6 and submitted['draws'] == limit and lookup is None
            busy, lookup, _ = runner.step(g, moved, far, extra, 2, limit)
            assert busy == 3 and lookup is None
            retry, lookup, _ = runner.step(g, light, far, votes, 3, limit)
            assert not retry
            compare(g.shade(lookup), ref)
            failure = dict(tick=tick, failed=failed, busy=busy, retry=retry, **submitted)
    return results, failure


def motion(g, runner, queue, cam, height, light, far, tick, moving):
    base = view(g, cam, height)
    views = [view(g, viewpoint(cam, (.05*j, .1375*j, 0), yaw=7*j, pitch=-1.5*j), height)
             for j in range(5)]
    shifted = light + np.array([.18, -.07, 0.])
    capacity, budget, expected = EXPECTED[tick]
    runner.new(capacity+6, 38)
    path = [0]*8+[1, 2, 3, 4, 4, 3, 2, 1]+[0]*24
    frames = []
    fixed_count = live_count = 0
    previous_pixels = prev_dense = None
    for i, j in enumerate(path):
        origin = shifted if moving and i >= 12 else light
        refresh = i == 0 or (moving and i == 12)
        if refresh:
            g.raster(origin, far, 'dense')
        setview(g, *base, origin, far)
        frozen_votes = demand(g)
        dense_fixed = g.shade()
        setview(g, *views[j], origin, far)
        votes = demand(g)
        if i:
            packet = queue.poll()
            assert packet[0] == (tick, i-1) and np.array_equal(packet[1][0], delayed)
        if i+1 < len(path):
            assert queue.issue((tick, i), [[*(origin-views[j][0].eye), far]])
        delayed = fine_votes(votes)
        dense_live = g.shade()
        # A cold or translated generation replaces the original six root
        # draws. Continuing work has only the original fine-page budget.
        limit = budget + 6*refresh
        state, cells, stats = runner.step(g, origin, far, votes+frozen_votes, i, limit)
        assert not state, ('pressure fallback', tick, moving, i, state)
        live = g.shade(cells)
        compare(live, dense_live)
        setview(g, *base, origin, far)
        fixed = g.shade(cells)
        compare(fixed, dense_fixed)
        fixed_count += int((fixed[..., 0] >= 0).sum())
        live_count += int((live[..., 0] >= 0).sum())
        if previous_pixels is not None:
            valid = (prev_dense[..., 0] >= 0) & (dense_fixed[..., 0] >= 0)
            reference = dense_fixed[valid, 1]-prev_dense[valid, 1]
            actual = fixed[valid, 1]-previous_pixels[valid, 1]
            if i == 12:
                a, b = abs(actual) > .25001, abs(reference) > .25001
                turn = dict(display=int(a.sum()), dense=int(b.sum()),
                            extra=int((a & ~b).sum()), lost=int((b & ~a).sum()),
                            opposite=int((a & b & (actual*reference < 0)).sum()),
                            disagreement=int((abs(actual-reference) > .25001).sum()))
                assert turn['dense'] == (expected if moving else 0)
            if i != 12 or not moving:
                assert not np.any(actual)
            assert np.array_equal(actual, reference)
        previous_pixels, prev_dense = fixed, dense_fixed
        frames.append(dict(frame=i, budget=limit, **stats))
    assert not queue.queued and all(not row.get('draws') for row in frames[-3:])
    record = dict(tick=tick, moving=moving, fixed=fixed_count, live=live_count,
                  capacity=capacity, budget=budget, width=runner.w, height=runner.h,
                  generation_banks=2, sparse=len(frames), turn=turn)
    print(record, flush=True)
    return dict(**record, frames=frames)


def replay():
    build = compiler()
    runner = Runner()
    output = dict(whole=[], pressure=[], failures=[])
    original = json.loads(control.ORIGINAL.read_bytes())
    samples = json.loads(control.TARGET.read_bytes())['samples']
    try:
        with patch.multiple(gl, SIDE=512, physical=runner.physical, cell=lambda k: (0, 0),
                            dense=lambda f: (f%3*544, f//3*544), build=build), gl.Virtual(W, W) as gpu:
            with patch.object(feedback, 'build', build):
                queue = feedback.Feedback(gpu)
            output['info'] = gpu.info
            for ref, trace in zip(original['samples'], samples, strict=True):
                tick = ref['tick']
                assert tick == trace['tick']
                cam, height, _, _, _, lamps = control.load_scene(gpu, ROOM, ref)
                j = trace['pressure_lamp_index']
                rows, failure = whole(gpu, runner, cam, lamps, tick, j)
                output['whole'] += rows
                output['failures'].append(failure)
                for moving in (False, True):
                    output['pressure'].append(motion(gpu, runner, queue, cam, height, *lamps[j][:2], tick, moving))
            output['timings_median_p95'] = {k: list(np.percentile(data, [50, 95]))
                                            for k, data in gpu.timings.items() if data}
    finally:
        runner.stop()
    assert len(output['whole']) == 36 and sum(r['receivers'] for r in output['whole']) == 5221386
    assert sum(r['sparse'] for r in output['pressure']) == 240
    print('36 sparse lamp observations, 240 sparse pressure displays, zero fallback or RGBA differences')
    if len(sys.argv) > 4:
        Path(sys.argv[4]).write_text(json.dumps(output, indent=2, allow_nan=False)+'\n', encoding='utf-8')


if __name__ == '__main__':
    replay()
