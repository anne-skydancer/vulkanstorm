# SPDX-License-Identifier: GPL-3.0-or-later
"""Batched point demand, zero-timeout feedback and independent GL_POINTS control."""
import argparse
from collections import defaultdict, deque
import ctypes as C
import json
from pathlib import Path
import tempfile
import time

import numpy as np

from avatar_test import fixture
from point_virtual import load_scene, ORIGINAL
from point_virtual_gpu import Virtual, W, H, TMP, PAGE_COUNT
from replay import require, sha
from room_gpu import ELAPSED, SSBO, U, I, P, UINT
from transmission_test import build

TARGET = ORIGINAL.with_name('point-feedback.json')
SLOTS = 3
MAX_LIGHTS = 16


class Feedback:
    """Single GL owner. Drop optional hints on pressure, never wait on a busy slot."""
    def __init__(self,gpu):
        self.gpu = gpu
        fn = gpu.ctx['fn']
        self.fence = fn('glFenceSync',P,U,U)
        self.wait = fn('glClientWaitSync',U,P,U,C.c_uint64)
        self.release = fn('glDeleteSync',None,P)
        self.flush = fn('glFlush',None)
        self.bind = fn('glBindBufferBase',None,U,U,U)
        self.clear = fn('glClearNamedBufferData',None,U,U,U,U,P)
        self.buffers = (U*SLOTS)()
        self.queries = (U*SLOTS)()
        self.free = deque(range(SLOTS))
        self.queued = deque()
        fn('glCreateBuffers',None,I,P)(SLOTS,self.buffers)
        fn('glGenQueries',None,I,P)(SLOTS,self.queries)
        for buf in self.buffers:
            fn('glNamedBufferStorage',None,U,C.c_ssize_t,P,U)(buf,4*MAX_LIGHTS*PAGE_COUNT,None,0)
        with tempfile.TemporaryDirectory(dir=TMP) as scratch:
            code = build(Path(scratch),'point_feedback.slang','collectDemand',[1,5,7],'frag')
            self.digest = sha(code.encode())
            self.program = gpu.ctx['program']([(0x8B31,fixture()[0]),(0x8B30,code)])
        gpu._check('feedback ring')
        self.times = defaultdict(list)

    def issue(self,tag,lamps):
        if not self.free:
            return False
        require(0<len(lamps)<=MAX_LIGHTS,'feedback batch bounds')
        start = time.perf_counter_ns()
        gpu = self.gpu
        index = self.free.popleft()
        gpu.data[21:21+len(lamps)] = lamps
        gpu.data[1,3] = len(lamps)
        gpu._target(self.program,gpu.output,W,H)
        gpu.begin(ELAPSED,self.queries[index])
        self.bind(SSBO,7,self.buffers[index])
        self.clear(self.buffers[index],0x8236,0x8D94,UINT,None)  # R32UI, RED_INTEGER
        gpu.triangle(4,0,3)
        gpu.barrier(0x0200)  # shader writes -> GetNamedBufferSubData
        gpu.end(ELAPSED)
        fence = self.fence(0x9117,0)
        require(fence,'feedback fence missing')
        self.flush()
        self.queued.append((index,tag,fence,len(lamps)))
        self.times['issue_cpu_ms'].append((time.perf_counter_ns()-start)/1e6)
        return True

    def poll(self):
        if not self.queued:
            return None
        index,tag,fence,count = self.queued[0]
        start = time.perf_counter_ns()
        state = self.wait(fence,0,0)
        if state==0x911B:
            return None
        require(state in (0x911A,0x911C),'feedback fence failed')
        self.release(fence)
        out = np.empty((count,PAGE_COUNT),np.uint32)
        self.gpu.read(self.buffers[index],0,out.nbytes,out.ctypes.data)
        self.times['ready_read_cpu_ms'].append((time.perf_counter_ns()-start)/1e6)
        ns = C.c_uint64()
        self.gpu.timer(self.queries[index],0x8866,C.byref(ns))
        self.times['batch_gpu_ms'].append(ns.value/1e6)
        self.queued.popleft()
        self.free.append(index)
        self.gpu._check('collect feedback')
        return tag,out


def run(folder):
    rows = []
    with Virtual(W,W) as gpu:
        queue = Feedback(gpu)
        for ref in json.loads(ORIGINAL.read_bytes())['samples']:
            tick = ref['tick']
            cam,_,_,_,_,lights = load_scene(gpu,folder,ref)
            lamps = np.array([[*(l-cam.eye),far] for l,far,_ in lights],np.float32)
            expected = np.zeros((len(lamps),PAGE_COUNT),np.uint32)
            for i,lamp in enumerate(lamps):
                gpu.configure(lamp[:3],lamp[3])
                for k,v in gpu.demand().items():
                    expected[i,k] = v
            # Deliberately fill all slots, reverse light order and vary batch
            # size to expose stale counts, overwrites and partial clears.
            order = np.arange(len(lamps))
            for cycle in range(5):
                sets = [order,order[::-1],order[cycle:]]
                for i,ids in enumerate(sets):
                    require(queue.issue((tick,cycle,i),lamps[ids]),'unexpected backpressure')
                require(not queue.issue(None,lamps),'overwrote a pending read')
                deadline = time.monotonic()+10
                for i,ids in enumerate(sets):
                    # Only the test drains synchronously. A display can use
                    # the last completed priorities or continue with roots.
                    while (packet:=queue.poll()) is None:
                        require(time.monotonic()<deadline,'feedback stalled')
                        time.sleep(.001)
                    tag,counts = packet
                    require(tag==(tick,cycle,i) and np.array_equal(counts,expected[ids]),
                            'feedback identity or count mismatch')
                if cycle==0:
                    for data in queue.times.values():
                        del data[-SLOTS:]
            rows.append(dict(tick=tick,lamps=len(lamps),votes=int(expected.sum()),
                             pages=int(np.count_nonzero(expected)),bins_sha256=sha(expected.tobytes())))
        times = {key:[round(float(v),6) for v in np.percentile(data,[50,95])]
                 for key,data in queue.times.items()}
        times['points_per_light_gpu_ms'] = [round(float(v),6) for v in
                                            np.percentile(gpu.timings['votes_gpu_ms'],[50,95])]
    return dict(spdx='GPL-3.0-or-later',device=gpu.info['device'],gl=gpu.info['gl'],
                shader_sha256=queue.digest,slots=SLOTS,checked_batches=len(rows)*5*SLOTS,
                backpressure_skips=len(rows)*5,measured_batches=len(rows)*4*SLOTS,
                samples=rows),times


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder',type=Path)
    flags = parser.add_mutually_exclusive_group()
    flags.add_argument('--record',action='store_true')
    flags.add_argument('--verify',action='store_true')
    args = parser.parse_args()
    result,times = run(args.folder)
    print(result,times)
    if args.record:
        result['median_p95'] = times
        TARGET.write_text(json.dumps(result,indent=2,allow_nan=False)+'\n',encoding='utf-8',newline='\n')
    if args.verify:
        expected = json.loads(TARGET.read_bytes())
        del expected['median_p95']
        require(result==expected,'batch replay drift')
