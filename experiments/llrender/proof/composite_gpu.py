# SPDX-License-Identifier: GPL-3.0-or-later
"""One Slang vertex pass per composite followed by the unmodified coverage raster."""
import ctypes as C
from pathlib import Path
import tempfile

import coverage_gpu as cg
import numpy as np
from replay import require
from room_gpu import SSBO, VERTICES, INDICES, SAMPLES, DISCARD, ELAPSED, U


def shaders():
    src = cg.shaders()
    with tempfile.TemporaryDirectory(dir=cg.tr.REPO/'.fixture-tmp/m01') as tmp:
        src['poseOnce'] = cg.tr.build(Path(tmp),'composite_pose.slang','poseOnce',
                                     [1,2,5],'vert',first_zero=True)
    return src


class Producer:
    def __init__(self,gpu):
        self.gpu = gpu
        g = gpu.g
        self.program = g.ctx['program']([(0x8B31,gpu.src['poseOnce'])])
        self.base = g.ctx['fn']('glBindBufferBase',None,U,U,U)
        self.count = 0

    def issue(self,n):
        g = self.gpu.g
        self.gpu.select(self.gpu.vao)
        self.base(SSBO,5,g.buffers[VERTICES])
        g.use(self.program)
        g.enable(DISCARD)
        self.gpu.arrays(0,0,n,1)
        g.disable(DISCARD)
        g.barrier(0x0001 | 0x2000)  # vertex attribute fetch and later SSBO reuse
        self.base(SSBO,5,g.buffers[SAMPLES])

    def pose(self,model):
        g = self.gpu.g
        n = len(model.inputs)
        require(n==len(model.v) and model.inputs.itemsize==48 and
                model.inputs['joints'].max()<len(model.bones) and
                model.bones.shape[1:]==(3,4) and model.bones.dtype==np.float32 and
                np.isfinite(model.bones).all() and model.tri.max()<n,'invalid pose bindings')
        g._put(1,model.inputs)
        g._put(2,model.bones)
        g._put(INDICES,model.tri)
        g._store(VERTICES,n*12)
        self.issue(n)
        self.count += 1
        # Diagnostic only. Neither MDI nor the position stream depends on
        # these values. The actual vertex fetch reads the shader output.
        g.barrier(0x0200)
        data = np.empty_like(model.v)
        g.read(g.buffers[VERTICES],0,data.nbytes,data.ctypes.data)
        g._check('skinning once')
        error = float(abs(data-model.v).max())
        require(np.array_equal(data[:model.body_count],model.v[:model.body_count]) and
                error<.00001,'incorrect posed attachment')
        return error

    def timing(self,model):
        # Independent microbenchmark. Never charge repeated timed passes to
        # the recorded lamp stream, which has just one real pose per tick.
        g = self.gpu.g
        g._put(1,model.inputs)
        g._put(2,model.bones)
        g._store(VERTICES,len(model.v)*12)
        ids = (U*48)()
        self.gpu.gen(len(ids),ids)
        for q in ids:
            g.begin(ELAPSED,q)
            self.issue(len(model.v))
            g.end(ELAPSED)
        ns = C.c_uint64()
        times = []
        for q in ids[8:]:
            g.timer(q,0x8866,C.byref(ns))
            times.append(ns.value*1.e-6)
        self.gpu.free(len(ids),ids)
        g._check('pose elapsed')
        return np.percentile(times,[50,95]).tolist()
