<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 46 · Keep face media current between sweeps

[M5Fresh world evidence](evidence/m5-fresh-world.json) · [Current records](44-current-records.md) · [M5Media viewer checks](evidence/m5-media-viewer.json)

## Signed-in M5Fresh result

**The comparison failed.** The 20 December 2026 session closed normally
after 22,414 recorded displays, three teleport arrivals and 200 complete
sweeps. The independent reader counted 76 differences, all in
`look.hasMedia`. Its three detailed examples at frames 4,548, 4,672 and
4,801 identify face 4 of the same lifetime. The diagnostic caps examples
at three per field. Repeated visits can count the same stale value. We
cannot infer the number of affected objects or the original setter.
The existing renderer retained every world draw throughout this run.

* The queue peaked at 42,320 with a worst wait of 82 admission opportunities.
  The last two checkpoints before quit had 576 and 520 pending. There were
  no rejected notifications or pressure failures. At closure all 74,233
  births had matching deaths, no mesh subscriptions remained and the queue
  contained 40,573 removals. Do not count teardown as continuing world lag.
* The frame reader ran before culling on every recorded display. Of 66,190
  unit requests, 40,391 rigid units were ready, 4,872 were actor units,
  20,869 fell back and 58 changed before publication. Two of 6,119,071
  rigged member visits lacked a usable current pose. A missing pose keeps
  the whole unit on the original path. These counts describe the rotating
  coverage of Chapter 44. They cannot establish avatar appearance.
* The reader and recheck together averaged 1.117 ms per recorded display.
  The 10,015,157 journal outcomes comprised 5,130,435 writes and
  4,884,722 unchanged rows. The comparison below uses one read of every
  component per outcome as the denominator. It measures work avoided
  within this visit. It cannot predict an FPS improvement.

| Component | Reads | Reads avoided |
|---|---:|---:|
| Placement | 4,991,596 | 50.16% |
| Mesh layout | 306,888 | 96.94% |
| Appearance | 5,794,475 | 42.14% |
| Skin binding | 307,541 | 96.93% |

## How a stale record survives

The renderer reads `LLFace::hasMedia()` as the direct face bit OR parcel
media on the current diffuse texture. A non-playing media texture can
change the direct bit and return immediately. Starting or stopping a
parcel stream can change the answer for every face on a shared texture.
A diffuse replacement can switch between those states even when the
texture entry stays the same. In each case the prior row could remain
clean until an unrelated edit. No additional polling interval fixes a
missing notification.

The [face](../../indra/newview/llface.cpp) now reports an effective bit
change on direct edits and diffuse replacement. The
[texture](../../indra/newview/llviewertexture.cpp) reports parcel presence
changes through the live prefix of the diffuse reverse list. Spare slots
and the playback list can contain stale entries. An existing direct bit
can mask a parcel change, in which case equality prevents a new write.
The [volume](../../indra/newview/llvovolume.cpp) separately reports
texture-entry media flags changed by a service reply, even before a face
exists. This covers `look.mediaFlags`, a distinct field with no recorded
failure in the visit.

These four events request appearance only. The display thread coalesces
them by live object generation before admission. No observer reads media
URLs, mutates texture bindings through a getter, defers a face pointer
or changes playback. Independent sweeps still rebuild and compare all
fields. A failed comparison never corrects its own input.

## What has to pass

The [signed-out fixture](../../indra/newview/render_extract/record_fixture.h)
keeps a snapshot before a real non-playing media attachment and compares
it to a fresh read afterwards. The stale copy must disagree on exactly
`look.hasMedia` at face 4. The live journal must see the edit. The
[checker](proof/live_records.py) checks every phase for exact event,
component read, write, fault and pending counts. The only intentional
journal failure remains the earlier glow setter bypass.

All ten phases passed on M5Media. The journal received two direct,
six parcel, two diffuse and one service flag notification. Those events
led to nine appearance reads and eight writes, with zero placement, mesh
or skin reads. The duplicate direct assignment and masked transitions
created no additional work. Both object lifetimes retired with zero
pending rows. The pre-swap comparison matched 3,504,640 RGB pixels,
using 118 RGB444 bins. This checks presentation within the candidate.

The three signed-out client captures matched the M5Fresh controls pixel
for pixel at 1280 × 800, 1024 × 768 and 1280 × 800. The embedded web
panel was black on both first captures. Cold and warm stochastic starts,
separate Legacy bypass, early rejection of a 4.5 cap and
the 256-file shader check passed. The previous executable is unchanged.
Rebuild with [m5_core.py](proof/m5_core.py) using `--media` before each of
`stage`, `contracts`, `build`, `probe`, `shadow-modes`, `smoke` and `record`.
The receipt binds the candidate, control and test results by digest.

The signed-in test uses the **M5Media** directory and the same
executable name. Let a populated area with media load, move and turn
normally, then quit normally. Playback and manual recording are unnecessary.
The aggregate checker requires actual face, parcel or diffuse media
notifications, the previous current-frame and selective coverage, and zero
unexpected faults, rejections or pressure. An otherwise clean run with
no effective media path exercised leaves the test inconclusive.

```powershell
python -B experiments/llrender/proof/live_records.py --media --world "$env:APPDATA/Vulkanstorm_x64/logs/Vulkanstorm.log"
```

## Separate observations

These observations refer to M5Fresh. The M5Media follow-up is below.

The shadow reports count 22 unavailable face updates among 17,670,733
requests. The two affected 64-update windows ended at 09:42:45 and
09:42:57 UTC, with 2 and 20 misses. All six point faces participate in
the [cube readiness check](../../indra/newview/llpointshadowgrid.h).
Zero incomplete cubes confines the misses to projectors. Both windows
reached the 61-slab ceiling, as did 74 other windows without misses.
A new dense projector waiting for its initial budgeted fill is consistent
with the [scheduler](../../indra/newview/llprojectorshadows.cpp). The log
cannot distinguish the reasons for missing readiness or establish visible
use. Each following window reported full coverage. Before changing shadow
policy, reproduce first fills under capacity pressure and count actual
withheld lookups by reason.

All five reported intervals of at least one second preceded world entry.
The longest reported in-world interval was 415.291 ms. The capture does
not isolate its cost. There were 609 rejected light observations across
92 of 150 sampled world reports. All 22,414 alpha measurements were
accepted even though 64 of 76 alpha reports had missing texture names.
Both inputs need independent qualification before the journal owns draws.
The [two recordings](34-frame-stalls.md#after-integration-and-mesh-presentation--20-december-follow-up)
are queued for visual review after integration and mesh presentation.

## Signed-in M5Media result

**The [20 December visit](evidence/m5-media-world.json) passed the
[record checker](proof/live_records.py).** The viewer ran from 10:05:27
to 10:21:07 UTC and exited normally. OpenGL 4.6 core and the shared
upload worker were active. The first unavailable world packet followed
the logout request. All 20 unavailable packets came at shutdown.

| Record comparison | M5Fresh | M5Media |
|---|---:|---:|
| Pre-cull displays | 22,414 | 41,970 |
| Completed sweeps | 200 | 605 |
| Matched volume visits | 2,716,678 | 5,040,317 |
| Face entries in matched visits | 8,437,379 | 11,781,399 |
| Field mismatches | 76 | 0 |
| Unavailable poses / rigged visits | 2 / 6,119,071 | 952 / 12,451,782 |
| Unavailable shadow face updates / requests | 22 / 17,670,733 | 0 / 11,515,446 |

Six direct face media notifications exercised the new path. Parcel
changes, diffuse swaps and service flag changes had signed-out coverage
only. There were no material recoveries. A controlled in-world material
edit remains a separate check. The queue peaked at 44,829 entries and
87 missed admission opportunities. The last pre-quit checkpoint had
zero pending entries. The remaining 6,577 removals at close followed
the deaths of all live objects. No subscriber remained. Independent
sweeps deferred 61,411 visits with pending edits.

Of 11,020,048 writes or unchanged outcomes, 535,050 read mesh layouts.
Selective updates avoided 95.14% of those reads and 23.91% of appearance
reads against full reconstruction. The pre-cull reader and publication
check averaged 1.097 ms per display. These visits differ in content and
duration. Neither the counters nor that CPU measurement establish an
FPS gain.

### Boundaries before drawing

* **Rigged units.** Of the 952 unavailable pose visits, 488 occurred
  from 10:14:25 to 10:14:37 with zero volume births or deaths. Another
  432 occurred from 10:15:05 to 10:15:11 during a teleport. The final
  4,832,385 visits succeeded. The [reader](../../indra/newview/render_extract/record_frame.h)
  rejects an entire unit on missing pose inputs. Count actor, skin,
  joint and transform failures separately before transferring rigged
  draws. The original viewer kept all draws. The numbers cannot identify
  individual avatars or establish visible losses.
* **Lights.** Reported shadow coverage was complete, including zero
  incomplete point cubes and zero proxy misses. Independently, the
  [new light collector](../../indra/newview/render_extract/m5_world.cpp)
  rejected eight observations per affected sample in eight of 280 samples.
  Split invalid inputs by reason. The sample does not count distinct lamps.
* **Transparency.** All 41,970 alpha sequences passed their ordering
  check. In 94 of 141 reports, at least one command had a logical map
  without a GL name. This affected 1,350 of 47,736 sampled commands.
  [Threaded uploads](../../indra/newview/render_extract/m5_alpha.cpp)
  deliberately leave metadata unverified. Distinguish required maps from
  unused maps and pending resources before transferring transparent draws.

### One severe in-world stall

At 10:18:35 the viewer spent 1,011.479 ms in a single frame, including
977.612 ms in the main thread's network phase, 4.943 ms in shadows and
2.479 ms in extraction. The thread accumulated approximately one second
of CPU time. The [message loop](../../indra/newview/llappviewer.cpp)
decoded two packets and hit its 20 ms budget. It checks elapsed time
after dispatch returns. A slow handler can therefore exceed the budget.

The [region removal](../../indra/newview/llworld.cpp) log immediately
preceded this stall. The surrounding five-second checkpoint interval
recorded 8,945 volume deaths and no births. The [region destructor](../../indra/newview/llviewerregion.cpp)
synchronously calls [killObjects](../../indra/newview/llviewerobjectlist.cpp),
which also cleans the dead list while region references remain valid.
Measure dispatch, removal and cleanup separately before changing lifetime
rules. The phase counter cannot attribute all the time to one function
or to network latency. The other five severe intervals preceded world entry.

The [four-trip comparison](48-teleport-lifecycle.md) separates immediate arrival work from delayed region removal. [M5Sun](47-solid-sun.md) measures the removal steps in the viewer.
