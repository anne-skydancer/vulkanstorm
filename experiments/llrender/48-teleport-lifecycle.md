<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 48 · Teleport handoff and delayed region removal

**The one-second stall occurred after arrival.** The last teleport returned
to `TELEPORT_NONE` at 10:17:46 UTC. The viewer started removing the old
region at 10:18:34 and reported a **1,011.479 ms frame** at 10:18:35.
Of that, 977.612 ms (96.65%) ran inside the main thread's network phase.
The next frame took 18.325 ms. All four teleports showed the same delayed
removal pattern. The evidence supports timing the synchronous teardown
inside message dispatch before changing rendering or object lifetimes.

## Four trips on 2026-12-20

The local M5Media session ran from 10:05:27 to 10:21:07 UTC. See the
[session summary](evidence/m5-media-world.json), [initial finding](46-media-records.md#one-severe-in-world-stall)
and [frame accounting](34-frame-stalls.md#how-to-read-a-stall).
The following aggregates come from the original viewer log. Match each
region addition to its later removal by origin and to circuit closure by
host, in lifetime order. A return visit starts a new lifetime. Exclude
login and logout. Count one circuit closure per call even when
[the method](../../indra/llmessage/message.cpp#L1876) logs multiple lines.

Times are UTC at whole-second precision. Moving is the destination circuit
handoff. Arriving follows movement completion. Parcel marks the agent's
teleport-finished callback. None marks the end of the arrival delay.

| Trip | Request | Moving | Arriving | Parcel | None | First removal | Source circuit disabled |
|---|---|---|---|---|---|---|---|
| 1 · location | 10:09:38 | 10:09:38 | 10:09:39 | 10:09:40 | 10:09:41 | 10:10:29 | 10:10:29 |
| 2 · landmark | 10:12:41 | 10:12:41 | 10:12:42 | 10:12:43 | 10:12:44 | 10:13:31 | 10:13:32 |
| 3 · landmark | 10:15:09 | 10:15:10 | 10:15:10 | 10:15:11 | 10:15:12 | 10:16:00 | 10:16:01 |
| 4 · landmark | 10:17:43 | 10:17:44 | 10:17:44 | 10:17:45 | 10:17:46 | 10:18:34 | 10:18:35 |

The previous primary region began removal about 48 seconds after None
on every trip. On trip 2 three neighbours went first, starting a second
earlier. The frame recorder gives microsecond durations but the log
cannot distinguish send time, time in transit and time awaiting dispatch.

| Trip | Regions removed | Map entries still live | First nearby frame ms | Network ms | Next frame ms | Next network ms |
|---|---:|---:|---:|---:|---:|---:|
| 1 | 1 | 4,909 | 175.217 | 128.831 | 42.936 | 1.166 |
| 2 | 4 | 9,262 | 194.158 | 119.286 | 151.153 | 79.490 |
| 3 | 1 | 3,730 | 567.978 | 459.587 | 111.093 | 0.854 |
| 4 | 1 | 1,895 | 1,011.479 | 977.612 | 18.325 | 0.896 |

Trip 2 had 2,668, 2,081, 1,068 and 3,445 map entries in removal order.
The recorded pair followed the first two neighbours. The subsecond
trigger rate limit leaves the last two removals without separate frame
measurements. These are examples around each burst, never a sum over it.
The smallest map count accompanied the worst stall.

## Handoff while the old region remains alive

1. [Request handling](../../indra/newview/llagent.cpp#L4956) checks
   maturity and attachment readiness. [Teleport preparation](../../indra/newview/llagent.cpp#L4813)
   sets up the progress display. The agent sends a reliable
   [location](../../indra/newview/llagent.cpp#L5370) or
   [landmark](../../indra/newview/llagent.cpp#L5220) request via the
   current region. [Display processing](../../indra/newview/llviewerdisplay.cpp#L406)
   advances Start to Requested.
2. [TeleportFinish](../../indra/newview/llviewermessage.cpp#L3644)
   checks the agent, enables the new circuit, adds the destination, sends
   `UseCircuitCode` and `CompleteAgentMovement`, enters Moving and installs
   the seed capability. The original circuit can stay live.
3. [AgentMovementComplete](../../indra/newview/llviewermessage.cpp#L3853)
   validates the handoff, changes the agent region, shifts the origin
   and starts arrival. A nonzero [object shift](../../indra/newview/llviewerobjectlist.cpp#L1963)
   visits live objects. The [pipeline](../../indra/newview/pipeline.cpp#L3389)
   clears depth, invalidates stochastic alpha and shadow histories, shifts
   shadow dirty bounds, drawables, partitions, probes and HUD positions.
4. [Arrival](../../indra/newview/llviewerdisplay.cpp#L441) resets texture
   statistics and starts a delay. The [agent](../../indra/newview/llagent.cpp#L5700)
   tells the [parcel manager](../../indra/newview/llviewerparcelmgr.cpp#L2840)
   to wait for [parcel data](../../indra/newview/llviewerparcelmgr.cpp#L1840)
   before notifying listeners. The display enters None when the delay
   expires and clears progress on its next update. Neither event dates
   the first fully loaded frame. The optional [attachment guard](../../indra/newview/llviewermessage.cpp#L4702)
   filters individual `KillObject` messages separately.

During [arrival idle](../../indra/newview/llappviewer.cpp#L6251) the viewer
still processes incoming work and asks for 1 ms of region updates.
[Region scheduling](../../indra/newview/llworld.cpp#L1127) can raise that
allowance to at least one second while object creation throttling is
disabled. Arrival itself deserves separate measurement. Trips 2–4 had
adjacent frames with 138.117, 106.270 and 147.041 ms respectively in
shadows immediately after movement completion. Trip 4's pair took
105.165 and 190.661 ms at 10:17:44. The later one-second frame spent only
4.943 ms in the shadow phase.

## Where the dispatch budget goes

All four first timed frames entered with a **20 ms** message budget,
recorded 2, 6, 2 and 2 successful polls respectively, and hit the limit.
[The loop](../../indra/newview/llappviewer.cpp#L6776) checks time **after**
[message processing](../../indra/llmessage/message.cpp#L4338) returns.
A poll may run a UDP handler or pump HTTP callbacks. A single dispatch
can exceed the budget. The loop drains the socket on overrun and can
grow the next budget by 3.5% up to one second under backlog. Trip 4's
next frame recorded 20.699 ms of allowance and 24 polls in a 0.896 ms
network phase. Reducing the starting allowance cannot interrupt a handler.

**Strong inference.** The [registered DisableSimulator handler](../../indra/newview/llstartup.cpp#L3843)
[removes the sender's region and then disables its circuit](../../indra/newview/llworld.cpp#L1721).
All seven removal sequences match that order. The other paths are
[world destruction](../../indra/newview/llworld.cpp#L141) and
[region replacement](../../indra/newview/llworld.cpp#L537). Neither
matches these in-session sequences. The log lacks per-message dispatch
names and durations. It cannot establish why the delay recurs or assign
the full interval to a particular call. The [network phase](../../indra/newview/llappviewer.cpp#L6172)
also includes name-cache work, checks for inactivity and statistics.

## Synchronous work before circuit closure

* [World removal](../../indra/newview/llworld.cpp#L678) guards the current
  region, unlinks the departing region from four lists, signals observers
  including the [material manager](../../indra/newview/llmaterialmgr.cpp#L1023),
  updates water and [scans the global map list](../../indra/newview/llviewerobjectlist.cpp#L2032).
  The warning counts residual live map objects **before** marking them
  dead. It measures a subset and by itself proves no leak.
* [Region destruction](../../indra/newview/llviewerregion.cpp#L770)
  clears visibility queues, disconnects neighbours, cleans particles and
  calls [killObjects](../../indra/newview/llviewerobjectlist.cpp#L1663).
  That moves the local avatar and attachments if required, scans the
  global object list and calls [cleanDeadObjects(false)](../../indra/newview/llviewerobjectlist.cpp#L1731).
  This compacts **all** pending deaths while region references remain
  valid. The usual [idle cleanup](../../indra/newview/llappviewer.cpp#L6310)
  attempts 10 ms and can stop between releases. Region destruction
  explicitly bypasses that timer. Its cost can therefore appear under
  network even when the ordinary cleanup phase reads zero.
* [Object death](../../indra/newview/llviewerobject.cpp#L437) unlinks parents,
  updates rigging, recursively kills children, detaches seated avatars,
  tears down drawables and nulls the region pointer. [Reference cleanup](../../indra/newview/llviewerobjectlist.cpp#L1551)
  reports death before erasing lookup entries. A temporary strong reference
  protects [killObject](../../indra/newview/llviewerobjectlist.cpp#L1613).
  [Record subscriptions](../../indra/newview/render_extract/record_session.h#L367)
  detach immediately. Journal admission has a separate 512-entry, 1.5 ms
  budget. Final object destruction depends on outstanding references.
* [Volumes](../../indra/newview/llvovolume.cpp#L296) detach media, texture
  and probe references and can [delete glTF buffers](../../indra/newview/gltf/asset.cpp#L452).
  [Avatars](../../indra/newview/llvoavatar.cpp#L990) can delete timer queries.
  [Drawables](../../indra/newview/lldrawable.cpp#L258) release faces then
  [unlink](../../indra/newview/pipeline.cpp#L2178) from spatial and light
  structures. [Vertex buffers](../../indra/llrender/llvertexbuffer.cpp#L1485)
  return storage to the pool on release. [Mesh destruction](../../indra/newview/llvovolume.cpp#L1253)
  unregisters individual LODs and [locks the shared skin registry](../../indra/newview/llmeshrepository.cpp#L4709).
* [Partition removal](../../indra/newview/llspatialpartition.cpp#L991)
  reports departing bounds to the [shadow dirty feed](../../indra/newview/llshadowdirtyfeed.cpp#L435)
  before octree removal. [Projector teardown](../../indra/newview/llprojectorshadows.cpp#L735)
  forgets pins and drops affected lamps on the main thread. Cleanup in
  this path can be charged to network even when shadow rendering is cheap.
* The destructor then releases land, [stops the event poll](../../indra/newview/lleventpoll.cpp#L428),
  deletes partitions and [saves the object cache](../../indra/newview/llviewerregion.cpp#L866).
  [Cache writes](../../indra/newview/llvocache.cpp#L1795) can run synchronously.
  Some entry release is [deferred to idle](../../indra/newview/llviewerregion.cpp#L1788).
  On trip 4 the map scan logged at 10:18:34, followed by poll cancellation
  and source circuit closure at 10:18:35. This brackets work without
  resolving the cost of each step.

## Recovery

The last three frames before the worst stall took 11.722, 19.308 and
11.886 ms. All five frames including the stall and recovery presented
with focus, 520 extracted draws and 48 lights. The slow frame accumulated
about one second of main-thread CPU time, 2.479 ms of extraction and
11.440 ms of priority building. Drawable and group queue observations
fell from 6,775 and 3,377 to 69 and 17 on the next frame. Those counts
sum queue sizes at entry and can count an item repeatedly. The counters
cannot isolate GL driver time or establish GPU execution cost.

Each pair of record checkpoints spans 300 displays around removal.
Subtract cumulative births and deaths at the two endpoints. These
windows include ordinary streaming and cannot identify the objects
killed by a particular handler.

| Trip | UTC window | Volume births | Volume deaths | Pending journal entries |
|---|---|---:|---:|---:|
| 1 | 10:10:28–10:10:43 | 783 | 6,008 | 1,218 → 1,523 |
| 2 | 10:13:15–10:13:33 | 257 | 35,207 | 2,042 → 31,182 |
| 3 | 10:15:40–10:16:07 | 610 | 14,198 | 2,918 → 1,250 |
| 4 | 10:18:33–10:18:38 | 0 | 8,945 | 0 → 0 |

Trip 4's live records fell from 15,512 to 6,567. During arrival the
separate 10:17:39–10:17:46 window had already seen 13,169 deaths.
Trip 2's backlog fell to 534 by 10:13:46. Frame recovery and journal
recovery need separate clocks.

## What to time next

1. Aggregate per display and per removal on the main thread. Count
   dispatch types, elapsed time, nested removal, circuit closure and
   unmatched time. Preserve consecutive neighbour removals even when
   ordinary slow-frame reporting is suppressed. Keep the collector
   bounded, with no object identifiers, per-object logs or GPU waits.
2. Split map scan, marking, object traversal, compaction, final releases,
   partition destruction, poll stop, cache writing and later idle work.
   Measure [linear map erases](../../indra/newview/llviewerobjectlist.h#L324),
   [pending-owner scans](../../indra/newview/llviewerobject.cpp#L8339),
   [pin scans](../../indra/newview/llprojectorshadowpool.h#L1225), mesh lock
   contention and GL releases before selecting an optimization. Repeated
   vector erasure can scale quadratically. Its measured share is unknown.
3. Preserve immediate logical removal, avatar and attachment migration,
   strong references through callbacks and main-thread GL ownership.
   Simply enabling the idle timer risks dangling region pointers. Test
   deferred physical release only with explicit ownership, generation
   checks on re-entry and GPU retirement fences for reused storage.
   Cover back-to-back removals, a return visit, late updates and logout.
   Compare peak and tail frame times, queue drain, stale references and
   shadow coverage before accepting any change.

## M5Sun dispatch timing

The [signed-in session](evidence/m5-sun-world.json) captured six complete
removals on 20 December. Dead-list compaction, including final releases,
dominated all six. Two exceeded one second. See [the frame breakdown](49-sun-parity.md#frame-stalls)
for the separate shadow intervals and the two slow removals.

The [new recorder](../../indra/newview/render_extract/teardown.h) opens
only inside `DisableSimulator` on an active M5 world frame. It keeps
the first eight dispatches per frame, including nested calls, regardless
of the slow-frame threshold. The [report](../../indra/newview/render_extract/m5_display.cpp#L116)
aggregates each call into 16 timed steps and counts map entries, residual
objects and global dead-list sizes before and after compaction. Join
intervals by frame `id` even when no display was acquired. Read `omitted`
once per frame. A guarded return has `removed=0`.

The step times plus `nested_ns` equal handler `wall_ns`. Avoid counting
child time twice. Frame and network times already include any handler
work inside their respective scopes. Reporting occurs after frame timing
ends. Calls outside a world frame and frames that lose the display owner
before reporting have no rows. [Synthetic tests](proof/stall_test.cpp)
cover nesting, exclusions and overflow. This instrumentation preserves
dispatch order and object lifetimes. The [log checker](proof/teardown.py) reads one closed
viewer log with `python -B experiments/llrender/proof/teardown.py <log>`.
It verifies the timing arithmetic and reports the dominant measured step
per frame. Omitted events leave the result partial. No observations leave
the question open.
