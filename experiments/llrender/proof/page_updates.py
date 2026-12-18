# SPDX-License-Identifier: GPL-3.0-or-later
"""Deterministic CPU shadow scheduling controls. No viewer or device required."""
import argparse
from collections import Counter
from dataclasses import dataclass, replace
import json
from pathlib import Path
import random

from contracts import Pool
from replay import AVATAR, CONTROL, ELIGIBLE, ENABLED, LIGHT, UNKNOWN, History, Item, Snapshot, require
from residency import Page, PageTable, overlaps
from vectors import SIDE, plane

OUTPUT = Path(__file__).resolve().parents[1] / 'evidence/page-updates.json'
SEED = 81788
SHEET = 2


def root(light, face):
    return Page(light,face,1,0,0)


def demand(rays):
    # Rays are light-relative and already expanded to all contributing taps.
    # Retain multiplicity for ranking, but submit each physical bundle once.
    count = Counter()
    for light, ray in rays:
        face,u,v,_ = plane(ray)
        count[Page(light,face,2,min(1,int(u+1)),min(1,int(v+1)))] += 1
    return count


@dataclass(frozen=True)
class Bundle:
    light: tuple
    opaque: tuple
    transmission: tuple
    front_x: float

    @property
    def cost(self):
        # Synthetic integer work model. Includes clearing an empty page.
        return 1 + len(self.opaque) + len(self.transmission)


@dataclass(frozen=True)
class Job:
    token: tuple  # Pool token whose virtual key is the PageTable issue ticket
    bundle: Bundle


class Scheduler:
    def __init__(self, capacity):
        self.history = History(point_shadows=True)
        self.table = PageTable(useful_texels=SIDE)
        self.pool = Pool(capacity)
        self.jobs = {}
        self.owner = {}
        self.wait = Counter()

    def advance(self, snap):
        self.snap = snap
        self.unbounded = any(x.point_caster and x.flags & UNKNOWN for x in snap.items.values())
        dirty = self.table.advance(snap,self.history.publish(snap))
        retired = [self.jobs.pop(p).token[0] for p in dirty]
        self.pool.invalidate(retired,snap.tick-1)
        return dirty

    def coverage(self, page):
        # All contributors, including off-camera ones. The simple receiver
        # fixture uses planes normal to +X and one transmitting object.
        require(not self.unbounded,'cannot draw from placeholder bounds')
        source = self.snap.items[page.light[0]]
        require(source.lights and source.key == page.light,'invalid light')
        depth,tint = [],[]
        for slot,item in sorted(self.snap.items.items()):
            if item.point_caster and overlaps(page,source.emitter,item.box,useful_texels=self.table.useful_texels):
                (tint if slot == SHEET else depth).append(self.history.ticket(slot))
        front = min((self.snap.items[key[0]].box[0] for key,_ in depth),default=float('inf'))
        return Bundle(self.history.ticket(page.light[0]),tuple(depth),tuple(tint),front)

    def issue(self, page, completed, pinned=()):
        require(page not in self.jobs,'duplicate work')
        ticket = self.table.issue(page)
        token = self.pool.begin(ticket,completed,pinned)
        if token is None:
            self.table.retire(page)
            return None
        # A slot can recycle only after the previous draw and all its reads.
        previous = self.owner.get(token[1])
        if previous is not None:
            other = previous.token[0][0]
            if self.jobs.get(other) == previous:
                self.table.retire(other)
                del self.jobs[other]
        job = Job(token,self.coverage(page))
        self.owner[token[1]] = self.jobs[page] = job
        return job

    def finish(self, job, depth_stamp, tint_stamp):
        ticket = job.token[0]
        page = ticket[0]
        if self.jobs.get(page) != job or self.table.pending.get(page) != ticket[1]:
            return False  # late or duplicate, never retire the replacement
        # Both subpasses must name this exact issue, including its physical
        # generation. Two unrelated pages can have identical caster lists.
        if depth_stamp != job or tint_stamp != job or self.coverage(page) != job.bundle:
            self.pool.invalidate([ticket],self.snap.tick)
            self.table.retire(page)
            del self.jobs[page]
            return False
        require(self.table.complete(ticket),'issue changed')
        self.pool.submit(job.token,self.snap.tick)
        return True

    def schedule(self, requests, cap, work, pin_roots=True):
        # Synchronous publication for this trace. The fence and late
        # completion control exercises deferred work independently.
        require(not self.table.pending,'unfinished submission')
        influence = Counter()
        for p,n in requests.items():
            influence[p.light] += n
        stats = Counter(submitted=0,work=0,cap_skips=0,storage_skips=0,fine=0,coarse=0,missing=0)
        admitted = set()
        ranked = sorted(influence,key=lambda k:(-self.wait[k],-influence[k],k))
        # Never strand part of a root set. Oversubscribed lights can take
        # the place of lower-ranked groups on the next display.
        if self.unbounded:
            eligible = set()
            stats['unbounded_lights'] = len(ranked)
        else:
            eligible = set(ranked[:len(self.pool.slots)//6])
            stats['storage_skips'] = 6*(len(ranked)-len(eligible))
        # Pin every already current root of a requested light before any
        # allocation. Otherwise LRU can evict an untouched back face still
        # needed by the last-ranked group and turn one redraw into six.
        pins = {job.token[0] for p,job in self.jobs.items()
                if pin_roots and p.dim == 1 and p.light in eligible}

        def reserve(pages):
            missing = [p for p in pages if p not in self.table.ready]
            cost = sum(self.coverage(p).cost for p in missing)
            if stats['submitted']+len(missing) > cap or stats['work']+cost > work:
                stats['cap_skips'] += len(missing)
                return False
            pins.update(self.jobs[p].token[0] for p in pages if p in self.table.ready)
            for p in missing:
                job = self.issue(p,self.snap.tick-1,pins)
                if job is None:
                    stats['storage_skips'] += 1
                    return False
                stats['submitted'] += 1
                stats['work'] += job.bundle.cost
                require(self.finish(job,job,job),'same-frame completion')
                pins.add(job.token[0])
            return True

        # Age belongs to receiver demand, surviving pose and lighting edits.
        # Reserve a complete current set of six roots before refining any light.
        for light in ranked:
            if light in eligible and reserve([root(light,f) for f in range(6)]):
                admitted.add(light)
        priority = lambda p: (-self.wait[p],-requests[p],p.light,p.face,p.x,p.y)
        for p in sorted(requests,key=priority):
            if p.light in admitted:
                reserve([p])
        require(stats['submitted'] <= cap and stats['work'] <= work,'budget overrun')
        self.wait = Counter({k:self.wait[k]+1 for k in influence if k not in admitted} |
                            {p:self.wait[p]+1 for p in requests if p not in self.table.ready})
        stats['root_wait'] = max((self.wait[k] for k in influence),default=0)
        stats['fine_wait'] = max((self.wait[p] for p in requests),default=0)

        def ticket(p):
            return self.jobs[p].token[0] if p in self.table.ready else None

        samples = {}
        for p in requests:
            key = None
            if p.light in admitted:
                key = self.pool.sample(ticket(p),ticket(root(p.light,p.face)),self.snap.tick)
                require(key is not None,'admitted without complete roots')
            if key is None:
                stats['missing'] += 1
                samples[p] = None
            else:
                job = self.jobs[key[0]]
                require(job.token == self.pool.active[key] and job.bundle == self.coverage(key[0]),
                        'stale or split page reached a receiver')
                stats['fine' if key[0] == p else 'coarse'] += 1
                samples[p] = job.bundle
        return stats,samples


def scene(tick, lamps=1, distance=2., wall=False, shifted=False, pose=None, shade=60):
    # Receivers lie on the +X side of all point sources. Invalidation
    # still projects light-relative footprints onto all six faces.
    items = {}

    def add(slot, flags, box, emitter=(), material=0):
        body = repr((box,emitter,material))
        items[slot] = Item((slot,1),flags,0,0,(0,0),box,emitter,body,1,0,False)

    def slab(x):
        return (x,-.35,-.35,x+.01,.35,.35)

    add(1,AVATAR|ENABLED,pose or slab(distance))
    add(SHEET,ENABLED,slab(.75),material=shade)
    if wall:
        add(3,ENABLED,slab(1.))
    for k in range(lamps):
        x = -.01*k - (.1 if shifted else 0)
        add(100+k,LIGHT|ELIGIBLE,(x,0,0)*2,(x-12,-12,-12,x+12,12,12))
    return Snapshot(tick,True,(1280,720),(0,0,0),[],[],items,'')


def walk(lamps,cap,work,wall=False,all_dirty=False,stationary=False,pin_roots=True,capacity=None):
    rng = random.Random(SEED)
    cache = Scheduler(capacity or lamps*10)
    total = Counter()
    peaks = Counter()
    seen = Counter()
    for tick in range(1,26):
        # Warm at the preceding pose, then the 24 x 0.15 m recession used
        # by avatar_test.cpp. Lamp count is independent of its face count.
        x = 2. if stationary else 2.+.15*(tick-2)
        snap = scene(tick,lamps,x,wall,all_dirty and tick%2 == 0)
        changed = cache.advance(snap)
        rays = []
        for obj in snap.items.values():
            if obj.lights:
                for pos in (-.2,.2):
                    rays.extend([(obj.key,(x-obj.box[0],pos,pos))]*rng.randint(1,6))
        rng.shuffle(rays)
        requests = demand(rays)
        require(len(requests)==2*lamps,'receiver coverage')
        if tick == 1:
            cache.schedule(requests,8*lamps,32*lamps)
            cache.wait.clear()
            continue
        stats,samples = cache.schedule(requests,cap,work,pin_roots)
        stats['retired'] = len(changed)
        for p,bundle in samples.items():
            if bundle is None:
                continue  # explicit unshadowed fallback, never counted as a match
            seen[p.light] += 1
            # At the moving surface itself the avatar front must not block.
            # A wall, if present, must still block. The nearer sheet remains.
            require(bundle.front_x == (1. if wall else x),'phantom blocker or missing wall')
            require(bundle.transmission == (cache.history.ticket(SHEET),),'lost shade')
        for name,value in stats.items():
            if name in ('root_wait','fine_wait','work','submitted'):
                peaks[name] = max(peaks[name],value)
            if name not in ('root_wait','fine_wait'):
                total[name] += value
    require(len(seen)==lamps,'light starved')
    require(total['fine']+total['coarse']+total['missing']==48*lamps,'sample accounting')
    return dict(lights=lamps,page_cap=cap,work_cap=work,capacity=len(cache.pool.slots),
                prepin_roots=pin_roots,totals=dict(sorted(total.items())),
                maxima=dict(sorted(peaks.items())),min_served_displays=min(seen.values())//2)


def lifecycle():
    # Move an opaque box across a fine boundary. Its old page must be cleared
    # even with no remaining opaque casters. An unrelated fine page survives.
    cache = Scheduler(10)
    light = (100,1)
    old,new,other = [Page(light,0,2,*xy) for xy in ((1,1),(1,0),(0,0))]
    parent = root(light,0)
    cache.advance(scene(1,pose=(2,-.55,-.55,2.1,-.45,-.45)))
    for p in (old,new,other):
        job = cache.issue(p,0)
        require(cache.finish(job,job,job),'setup')
    stable = cache.jobs[other]
    late = cache.issue(parent,0)
    dirty = cache.advance(scene(2,pose=(2,.45,-.55,2.1,.55,-.45)))
    require(dirty=={old,new,parent} and cache.jobs[other]==stable,'old/new footprints')
    require(not cache.coverage(old).opaque and cache.coverage(new).opaque,'old footprint not clear')
    replacement = cache.issue(parent,0)
    require(not cache.finish(late,late,late),'stale pose accepted')
    require(cache.finish(replacement,replacement,replacement),'lost replacement')
    # A tint-only edit still invalidates the combined bundle. A valid depth
    # completion cannot confer its generation on late tint work.
    require(parent in cache.advance(scene(3,pose=(2,.45,-.55,2.1,.55,-.45),shade=20)),
            'tint edit not tracked')
    fresh = cache.issue(parent,0)
    require(fresh.bundle.opaque == replacement.bundle.opaque and
            fresh.bundle.transmission != replacement.bundle.transmission,'tint-only edit')
    require(not cache.finish(fresh,fresh,replacement),'old tint published')
    require(parent not in cache.table.ready,'split bundle visible')

    cache = Scheduler(1)
    cache.advance(scene(1))
    first = cache.issue(parent,0)
    cache.advance(scene(2,distance=2.15))
    require(cache.issue(parent,0) is None,'unfenced storage reused')
    second = cache.issue(parent,1)
    require(second.token[1]==first.token[1] and second.token[2]!=first.token[2],'generation')
    require(not cache.finish(first,first,first),'stale owner published')
    require(cache.finish(second,second,second),'new owner failed')
    require(not cache.finish(second,second,second),'double completion')

    cache = Scheduler(8)
    cache.advance(scene(1))
    cache.schedule({old:1},8,24)
    cache.advance(scene(2,distance=2.15))
    skipped,samples = cache.schedule({old:1},8,2)
    require(skipped['submitted']==0 and skipped['cap_skips']==1 and samples[old] is None,
            'oversized first job submitted or stale page used')
    cache.advance(scene(3,distance=2.30))
    recovered,samples = cache.schedule({old:1},8,3)
    require(recovered['coarse']==1 and samples[old].front_x==2.30,'cold recovery')
    return dict(old_and_new_invalidated=True,unrelated_page_retained=True,
                first_job_cost=3,submitted_with_budget_2=skipped['submitted'],
                coarse_with_budget_3=recovered['coarse'],
                rejected=['old pose','mixed tint revision','unfenced allocation','late owner','duplicate'])


def check_guard_width():
    # +Z, left child. At z=1 the seam is x=0 and one texel spans 1/SIDE.
    # A caster 1.5 texels past the seam lies inside the two-texel guard.
    page = Page((100,1),4,2,0,0)
    inside = (1.5/SIDE,.5,1.)*2
    outside = (2.5/SIDE,.5,1.)*2
    cache = Scheduler(2)
    cache.advance(scene(1,pose=inside))
    job = cache.issue(page,0)
    require(job.bundle.opaque==(cache.history.ticket(1),),'guard caster omitted')
    require(cache.finish(job,job,job),'guard publication')
    require(cache.advance(scene(2,pose=outside))=={page},'old guard footprint retained')
    pending = cache.issue(page,1)
    require(not pending.bundle.opaque,'caster beyond guard included')
    require(cache.advance(scene(3,pose=inside))=={page},'new guard footprint missed')
    require(not cache.finish(pending,pending,pending),'stale guard job published')


def check_census():
    cache = Scheduler(8)
    page = Page((100,1),0,2,1,1)
    for tick in range(1,6):
        snap = scene(tick)
        for pool in (1,3):
            slot = pool+10
            snap.items[slot] = replace(snap.items[1],key=(slot,1),render_type=pool,
                                       flags=ENABLED|UNKNOWN,body='sky'+str(tick))
        if tick==3:
            snap.items[1] = replace(snap.items[1],flags=AVATAR|CONTROL|ENABLED|UNKNOWN,render_type=16)
        if tick==5:
            snap.items[1] = replace(snap.items[1],flags=UNKNOWN|ENABLED,render_type=999)
        cache.advance(snap)
        stats,samples = cache.schedule({page:1},8,32)
        if tick in (3,5):
            require(samples[page] is None and not stats['submitted'] and stats['unbounded_lights']==1,
                    'unknown caster bounds must decline shadow work')
        else:
            require(samples[page] is not None and stats['submitted']==(0 if tick==2 else 7),
                    'sky flushed the cache or recovery failed')


def verify(record=False):
    check_guard_width()
    check_census()
    cases = dict(held=walk(12,24,72,stationary=True),moving=walk(12,24,72),
                 late_pinning_control=walk(12,24,72,pin_roots=False),
                 work_limited=walk(12,24,54),wall=walk(12,24,96,wall=True),
                 root_pressure=walk(36,24,72),all_dirty=walk(6,12,72,all_dirty=True),
                 storage_pressure=walk(3,24,72,capacity=12))
    require(cases['held']['totals']['submitted']==0,'stable redraw')
    require(cases['late_pinning_control']['totals']['missing']>0,'LRU eviction control')
    for key in ('moving','work_limited','wall'):
        row = cases[key]
        require(not row['totals'].get('missing') and row['totals']['coarse']>0,'coverage')
        require(row['maxima']['fine_wait'] <= (3 if key=='work_limited' else 1),'refinement starved')
    for key,wait in [('root_pressure',1),('all_dirty',2),('storage_pressure',1)]:
        row = cases[key]
        require(row['totals']['missing']>0 and row['maxima']['root_wait']<=wait,'root fairness')
    report = dict(spdx='GPL-3.0-or-later',seed=SEED,frames_after_warmup=24,
                  scope='Synthetic point lights and slab receivers. One work unit per clear and per caster. No device timings or frame-rate prediction.',
                  counters='Two demanded fine pages per light. Cap skips count deferred page jobs. Missing counts unshadowed receivers with no admitted root set. Waits are consecutive displays.',
                  lifecycle=lifecycle(),walk=cases)
    encoded = (json.dumps(report,indent=2,allow_nan=False)+'\n').encode()
    if record:
        OUTPUT.write_bytes(encoded)
    require(OUTPUT.read_bytes()==encoded,'page update evidence differs')
    print('PASS. Page scheduling, coverage, age, fences and late completions.',OUTPUT)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--record',action='store_true')
    verify(parser.parse_args().record)
