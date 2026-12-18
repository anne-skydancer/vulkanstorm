# SPDX-License-Identifier: GPL-3.0-or-later
"""Executable models for the design. All names are logical, never API handles."""
from dataclasses import dataclass
from math import dist
import unittest


@dataclass(frozen=True)
class Pass:
    name: str
    reads: str = ''        # version:access
    writes: str = ''       # version:access:allocation-class
    after: str = ''        # explicit sequencing / external side effects
    domain: str = 'main'


# These classes mean exact dimensions, samples, usage union, format and memory class
# in the fixture. They are NOT raw format names in a production allocator.
FRAME = [
    Pass('uploads', 'scene:host', 'streams:copy:heap'),
    Pass('skin', 'streams:storage', 'pose:storage:dynamic'),
    Pass('visibility', 'scene:storage hizPrev:sample', 'draws:storage:args'),
    Pass('probeCapture', 'streams:vertex pose:vertex probesPrev:sample',
         'capture:color:cube', domain='probe'),
    Pass('probeFilter', 'capture:sample', 'probesNext:image:cube', domain='probe'),
    Pass('directionalAndSpot', 'pose:vertex streams:vertex shadowList:indirect', 'local:depth:shadow'),
    Pass('opaqueMask', 'streams:vertex pose:vertex draws:indirect',
         'depth:depth:z mrt:color:surfaces'),
    Pass('hiz', 'depth:sample', 'hizNext:image:pyramid'),
    Pass('clusters', 'scene:storage', 'lists:storage:indices'),
    Pass('request', 'lists:storage depth:sample transparentBounds:storage', 'demand:storage:pages'),
    Pass('allocate', 'demand:storage oldTable:storage dirty:storage',
         'pending:storage:pages work:storage:args'),
    Pass('pointDepth', 'work:indirect pose:vertex streams:vertex pending:storage',
         'pool:depth:pagesZ'),
    Pass('publish', 'pending:storage', 'valid:storage:pages', 'pointDepth'),
    Pass('ao', 'depth:sample mrt:sample', 'occlusion:image:ao'),
    Pass('light', 'depth:sample mrt:sample local:sample lists:storage probesPrev:sample '
         'valid:storage pool:sample occlusion:sample', 'lit:color:hdr'),
    Pass('skyAndHaze', 'depth:test lit:sample', 'sky:color:hdr'),
    Pass('reflection', 'sky:sample hizNext:sample probesPrev:sample', 'reflected:image:hdr'),
    Pass('farAlpha', 'reflected:sample depth:test lists:storage valid:storage pool:sample',
         'far:color:hdr'),
    Pass('water', 'far:sample depth:sample probesPrev:sample', 'waterColor:color:hdr'),
    Pass('nearAlpha', 'waterColor:sample depth:test lists:storage valid:storage pool:sample',
         'finalHDR:color:hdr'),
    Pass('meter', 'finalHDR:sample exposurePrev:sample', 'exposureNext:image:meter'),
    Pass('post', 'finalHDR:sample exposureNext:sample depth:sample', 'display:color:ldr'),
    Pass('hud', 'display:sample streams:vertex', 'withHUD:color:ldr'),
    Pass('ui', 'withHUD:sample fonts:sample', 'composite:color:ldr'),
    Pass('captureReadback', 'composite:copy', 'tickets:copy:pbo'),
    Pass('present', 'composite:sample', after='captureReadback'),
]
IMPORTS = set('scene hizPrev probesPrev shadowList transparentBounds oldTable dirty exposurePrev fonts'.split())
EXPORTS = set('hizNext probesNext pool valid exposureNext tickets'.split())

# Incoherent shader writes need visibility to *each* subsequent access domain.
GL_BITS = dict(indirect='COMMAND', storage='SHADER_STORAGE', vertex='VERTEX_ATTRIB_ARRAY',
               index='ELEMENT_ARRAY', sample='TEXTURE_FETCH', image='SHADER_IMAGE_ACCESS',
               test='FRAMEBUFFER', host='CLIENT_MAPPED_BUFFER', bufferCopy='BUFFER_UPDATE',
               textureCopy='TEXTURE_UPDATE')
WRITERS = {'storage', 'color', 'depth', 'image', 'copy'}


def compile_frame(passes=FRAME, imports=IMPORTS, exports=EXPORTS):
    producer, dependencies = {}, {}
    nodes = {p.name: p for p in passes}
    if len(nodes) != len(passes):
        raise ValueError('duplicate pass')
    for p in passes:
        for item in p.writes.split():
            name, kind, desc = item.split(':')
            if name in producer or name in imports or kind not in WRITERS:
                raise ValueError('ambiguous write '+name)
            producer[name] = (p.name, kind, desc)
    if not exports <= producer.keys():
        raise ValueError('missing export')
    barriers, edges = {}, []
    for p in passes:
        deps, bits = set(p.after.split()), set()
        if not deps <= nodes.keys():
            raise ValueError('unknown predecessor')
        for item in p.reads.split():
            name, access = item.split(':')
            if access not in GL_BITS and access != 'copy':
                raise ValueError('unknown read scope')
            if p.domain == 'probe' and name in {'pool','valid','probesNext','hizPrev','exposurePrev'}:
                raise ValueError('view isolation')
            if name in imports:
                continue
            if name not in producer:
                raise ValueError('uninitialized '+name)
            src, kind, desc = producer[name]
            if src == p.name:
                raise ValueError('attachment feedback')
            deps.add(src)
            edges.append([src,p.name,name,kind,access])
            if kind in {'storage','image'}:
                if access == 'copy':
                    raise ValueError('specify bufferCopy or textureCopy')
                bits.add(GL_BITS[access])
        dependencies[p.name] = deps
        if bits:
            barriers[p.name] = sorted(bits)
    order = []
    while len(order) < len(nodes):
        ready = next((name for name in nodes if name not in order and
                      dependencies[name] <= set(order)), None)
        if ready is None:
            raise ValueError('cyclic graph')
        order.append(ready)
    # Exact-key reuse of ordered attachment storage only. Never reuse
    # images written via storage, persistent data or imports in this model.
    intervals = {}
    slots = {}
    for step, name in enumerate(order):
        for item in nodes[name].writes.split():
            version, kind, desc = item.split(':')
            end = max([step] + [order.index(dst) for _,dst,v,_,_ in edges if v == version])
            reuse = kind in ('color','depth') and version not in exports
            slot = next((i for i,(k,last) in slots.items() if reuse and k == desc and last < step),len(slots))
            slots[slot] = (desc if reuse else None, end)
            intervals[version] = [step,end,slot]
    return dict(order=order, edge_fields=['producer','consumer','version','write','read'], edges=edges,
                after={p.name:p.after.split() for p in passes if p.after},
                gl_shader_visibility=barriers, live_interval_slot=intervals,
                imports=sorted(imports), exports=sorted(exports), slots=len(slots))


class Pool:
    """Single queue. Token includes a physical generation even if the virtual key repeats."""
    def __init__(self, capacity):
        self.slots = [None]*capacity
        self.last = [0]*capacity
        self.serial = 0
        self.active = {}
        self.pending = {}

    def begin(self, key, completed, pinned=()):
        if key in self.pending or key in self.active:
            raise ValueError('duplicate page')
        eligible = [i for i,t in enumerate(self.slots) if self.last[i] <= completed and
                    (t is None or t[0] not in self.pending and t[0] not in pinned)]
        if not eligible:
            return None
        index = min(eligible, key=lambda i:(self.slots[i] is not None, self.last[i], i))
        old = self.slots[index]
        if old is not None:
            self.active.pop(old[0], None)
        self.serial += 1
        token = key, index, self.serial
        self.slots[index] = self.pending[key] = token
        return token

    def submit(self, token, last_use):
        key, index, _ = token
        if self.pending.get(key) != token or self.slots[index] != token:
            raise ValueError('stale publish')
        del self.pending[key]
        self.active[key] = token
        self.last[index] = max(last_use,self.last[index])

    def invalidate(self, keys, last_submitted):
        for key in keys:
            t = self.pending.pop(key,None) or self.active.pop(key,None)
            if t:
                self.last[t[1]] = max(last_submitted,self.last[t[1]])

    def sample(self, child, parent, frame):
        for key in (child,parent):
            token = self.active.get(key)
            if token is not None:
                self.last[token[1]] = max(frame,self.last[token[1]])
                return key
        return None


def order_blend(shards):
    # The viewer adapter supplies the oracle order key, including any grouping.
    return sorted((item for shard in shards for item in shard),key=lambda d:(d[0],-d[1],d[2]))


def lights_at(point, box, lights, capacity):
    closest = lambda p: tuple(min(hi,max(lo,x)) for x,(lo,hi) in zip(p,box))
    candidates = [(c,r) for c,r in lights if dist(c,closest(c)) <= r]
    overflow = len(candidates)>capacity
    chosen = lights if overflow else candidates
    return [l for l in chosen if dist(point,l[0]) <= l[1]], overflow


class Contracts(unittest.TestCase):
    def test_graph(self):
        plan = compile_frame()
        self.assertEqual(len(plan['order']),len(FRAME))
        self.assertLess(plan['order'].index('pointDepth'),plan['order'].index('publish'))
        self.assertEqual(plan['gl_shader_visibility']['opaqueMask'],['COMMAND','VERTEX_ATTRIB_ARRAY'])
        self.assertIn('TEXTURE_FETCH',plan['gl_shader_visibility']['post'])
        self.assertIn('SHADER_STORAGE',plan['gl_shader_visibility']['light'])
        self.assertNotIn('FRAMEBUFFER',plan['gl_shader_visibility']['light'])
        spans = plan['live_interval_slot']
        self.assertLess(plan['slots'],len(spans))
        for a,(first,last,slot) in spans.items():
            for b,(start,end,other) in spans.items():
                if a != b and slot == other:
                    self.assertTrue(last < start or end < first)
                    self.assertFalse({a,b} & EXPORTS)

    def test_graph_rejects(self):
        for bad in ([Pass('a','ghost:sample')],
                    [Pass('a','x:sample','x:color:hdr')],
                    [Pass('a',after='b'),Pass('b',after='a')],
                    [Pass('a','','x:image:hdr'),Pass('b','','x:color:hdr')],
                    [Pass('a','pool:sample',domain='probe')],
                    [Pass('a','hizPrev:sample',domain='probe')],
                    [Pass('a','','oldTable:storage:pages')],
                    [Pass('a','','x:storage:args'),Pass('b','x:copy')]):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                compile_frame(bad,IMPORTS,set())

    def test_independent_of_declaration_order(self):
        plan = compile_frame(FRAME[::-1])
        for a,b,*_ in plan['edges']:
            self.assertLess(plan['order'].index(a),plan['order'].index(b))

    def test_no_stale_reads_or_reuse(self):
        p = Pool(2)
        p.submit(p.begin('root',0),1)
        t = p.begin('tile',0)
        self.assertEqual(p.sample('tile','root',2),'root')
        p.submit(t,2)
        self.assertEqual(p.sample('tile','root',3),'tile')
        p.invalidate({'tile'},3)
        self.assertEqual(p.sample('tile','root',4),'root')
        self.assertIsNone(p.begin('tile',2))
        t2 = p.begin('tile',3)
        self.assertNotEqual(t,t2)
        with self.assertRaises(ValueError):
            p.submit(t,4)
        p.invalidate({'tile','root'},5)
        with self.assertRaises(ValueError):
            p.submit(t2,6)
        self.assertIsNone(p.sample('tile','root',6))
        self.assertIsNone(p.begin('other',4))
        self.assertIsNotNone(p.begin('other',5))

    def test_old_and_new_caster_footprints(self):
        p = Pool(4)
        for key in ('old','new','other','parent'):
            p.submit(p.begin(key,0),1)
        p.invalidate({'old','parent'} | {'new','parent'},1)
        self.assertEqual(set(p.active),{'other'})
        self.assertIsNone(p.sample('old','parent',2))
        self.assertIsNone(p.sample('new','parent',2))

    def test_blending(self):
        a,b = [(1,3,7),(0,1,1)],[(1,3,2),(1,5,8)]
        self.assertEqual(order_blend([b,a]),order_blend([a,b]))
        self.assertEqual([d[2] for d in order_blend([a,b])],[1,8,2,7])

    def test_cluster_boundaries_and_overflow(self):
        box = [(0,1)]*3
        lights = [((k/10,0,0),1.) for k in range(-12,33)]
        for p in ((0,0,0),(1,0,0),(1,1,1),(.1,.2,.3)):
            truth = [l for l in lights if dist(l[0],p)<=l[1]]
            for cap in (0,1,4,256):
                got, overflow = lights_at(p,box,lights,cap)
                self.assertEqual(got,truth)
                self.assertEqual(overflow,cap!=256)


if __name__ == '__main__':
    unittest.main()
