<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 32 · Mesh construction in the resident viewer

[Design index](README.md) · [Static arena](31-static-arena.md) · [CPU measurements](evidence/mesh-build.json)

**Keep mesh geometry resident when only placement, pose or draw order changes.** The most promising main-thread result is a reduction in occasional long rebuilds. In the [accepted resident visit](24-residency.md), the measured construction work took 0.387 ms in the median frame, 6.191 ms at p95 and 26.599 ms at worst. Its mean of 1.477 ms was 2.35% of the mean frame interval. Optimizing this work alone cannot explain the gap between 62.807 ms per frame and the 40 ms moving budget.

These measurements concern the existing viewer at Monarch’s. The M5 arena has separate [driver and signed-out checks](31-static-arena.md). This study changes no viewer, assets, shaders, rendering settings or shadow policy.

## Where the CPU time went

The [reader](proof/mesh_build_profile.py) verifies the trace against the [resident receipt](evidence/resident-profile.json). It identifies the main thread from `FTM_FRAME`, keeps zones entirely inside each of the 546 complete frames and counts frames with zero work. Within a frame it merges overlapping intervals before taking the mean and linearly interpolated percentiles. Times include child zones and stalls. The columns below are milliseconds per frame, even for an operation invoked many times.

| Main-thread work | Enclosed calls | Mean | p50 | p95 | Max |
|---|---:|---:|---:|---:|---:|
| Selected volume construction, union | — | 1.477 | 0.387 | 6.191 | 26.599 |
| Group rebuild and active mesh update, union | — | 1.317 | 0.351 | 5.320 | 25.351 |
| `LLVolumeGeometryManager::rebuildGeom` | 5,542 | 0.985 | 0.282 | 4.043 | 16.691 |
| `genDrawInfo` | 88,672 | 0.703 | 0.185 | 2.835 | 15.507 |
| `genDrawInfo - allocate` | 13,947 | 0.036 | 0.014 | 0.106 | 2.021 |
| `LLFace::getGeometryVolume` | 36,582 | 0.476 | 0.089 | 1.911 | 14.205 |
| Active `rebuildMesh - gen draw info` | 3,889 | 0.332 | 0.046 | 1.534 | 9.149 |
| Nested `rebuildMesh - flush` | 3,889 | 0.325 | 0.038 | 1.524 | 9.122 |
| All `glBufferSubData` zones | 137,932 | 0.367 | 0.094 | 1.564 | 9.042 |
| `notify loaded meshes` | 356 | 0.042 | 0.000 | 0.249 | 2.021 |
| `LLSpatialPartition::cull` | 151,996 | 3.258 | 3.212 | 4.250 | 9.219 |

**Do not sum the rows.** Construction combines the two group intervals, `genDrawInfo`, face conversion, `LLVOVolume::updateGeometry`, `LLVOVolume::setVolume`, `LLVolume::createVolumeFaces` and `LLVolume::generate`. The table also gives separate context for all vertex-buffer subdata, notification and culling. Only work inside a selected interval contributes to the construction union. The measurement excludes idle checks outside these intervals, background decoding, GPU execution and other geometry systems such as terrain. It does not isolate a causal delay or predict an FPS change.

### Why the large counts need interpretation

* **The dirty check rarely admitted work.** Across the entire capture, including edges, [`rebuildMesh`](../../indra/newview/llvovolume.cpp#L6640) ran 5,097,658 times. Only 3,898 calls entered the body for a group with `MESH_DIRTY` and without `GEOM_DIRTY`, about 0.076%. Each active body called [`flushBuffers`](../../indra/llrender/llvertexbuffer.cpp#L1333). Those flushes occupied 177.851 ms of the 181.714 ms active total. The flush covers pending buffers and may include other producers. The calling group cannot be charged for each pending byte. An active check can even find no drawable requiring a rewrite.
* **A bucket visit can be empty.** The [group builder](../../indra/newview/llvovolume.cpp#L6601) visits eight material buckets for each of rigid and rigged geometry. The full trace contained 88,976 `genDrawInfo` calls and 13,988 allocation zones. The existing [buffer pool](../../indra/llrender/llvertexbuffer.cpp#L487) can satisfy an allocation from recycled storage. A [subdata zone](../../indra/llrender/llvertexbuffer.cpp#L1765) can split into several 65,536-byte writes. None of those counts determines the number of driver allocations or draws.
* **Octree travel is recursive.** [The viewer traversal](../../indra/newview/llvieweroctree.cpp#L1346) calls the [base visitor](../../indra/llmath/lloctree.h#L874), which recurses through the virtual function on each child. The 15,186,967 inclusive zones sum to 16.626 seconds because a child also occupies its ancestors' intervals. Use the separate union of [partition culls](../../indra/newview/llspatialpartition.cpp#L1470) to describe elapsed time there. That includes bounding and traversal for multiple views and passes. It cannot isolate the cost of one octree walk.

The [viewer statistics recorder](../../indra/newview/llviewerstatsrecorder.cpp#L222) logs mesh loads. [Repository counters](../../indra/newview/llmeshrepository.h#L948) cover traffic, requests, cache and backlog. Neither supplies the cause of an individual rebuild, exact edited bytes or a per-mesh wait for a draw. The trace contains CPU intervals for these particular viewer operations. It lacks a complete join from mesh request through visible pixels.

## What constructs a mesh

**Firestorm comparison.** The source oracle is `Firestorm_Release_7.2.5.81788` at `4ac201fdc56127de27de34567286885f4e75d194`. In that tree, `indra/newview/llspatialpartition.cpp` lines 663–679 dirty alpha order on a view change. `llvovolume.cpp` lines 5927–5944, 6462 onward, 6495 and 6632–6898 already contain group reconstruction, the alternative mesh refresh, buffer allocation and face conversion. `indra/llmath/llvolume.cpp` lines 5722–5881 include Mikk tangent construction and vertex-cache optimization. The [current optimizer](../../indra/llmath/llvolume.cpp#L5664) also reorders for overdraw and vertex fetch. Use the oracle to check appearance and ordering. These CPU costs were measured on the resident branch.

### Asset loading and skin bounds

The [mesh repository](../../indra/newview/llmeshrepository.cpp#L1065) creates two LOD workers. Even a compressed [cache hit](../../indra/newview/llmeshrepository.cpp#L2287) can require [constructing a volume and unpacking its faces](../../indra/newview/llmeshrepository.cpp#L2663). The [volume manager](../../indra/llmath/llvolumemgr.cpp#L93) already shares levels by volume parameters while the group remains referenced. A new asset cache must account for that existing reuse.

All 2,627 `LLVolumeFace::cacheOptimize` calls occurred away from the frame thread. The full capture accumulated 2.507 seconds there, with 0.167 ms median, 4.407 ms p95 and 54.411 ms maximum per call. Workers can overlap each other and the viewer. Expensive workers can delay asset availability. This trace gives no direct cost for waiting on a specific asset.

An earlier local study at `reports/mesh-decode-study-2026-11-20/report.md` examined 36,694 blocks at revision `5c2c989918`. In that offline workload, optimization consumed 87% of one-thread decode time. Two variants cut that stage by about 19% and 30% while matching all recorded faces. Recheck those ideas with today's remap stages, tangents, weights, face order and complete output before choosing one. The historical percentages cannot be applied to this visit.

There is a correctness risk at publication. Workers can calculate per-joint bounds when skin information is ready. [Main-thread notification](../../indra/newview/llmeshrepository.cpp#L5242) then [copies faces](../../indra/llmath/llvolume.cpp#L2819). [Face assignment](../../indra/llmath/llvolume.cpp#L5054) resizes vertices and [clears the bounds table](../../indra/llmath/llvolume.cpp#L6490) without copying those bounds. [Clearing](../../indra/llmath/llrigginginfo.cpp#L113) leaves the update flag unchanged. A destination previously marked clean can therefore require explicit invalidation before [regeneration](../../indra/newview/llskinningutil.cpp#L366). Test both first publication and replacement of a populated face. This is a source finding. The capture establishes neither a missed bound nor a visible defect.

Keep worker inputs private. The [mesh point counter](../../indra/llmath/llvolume.h#L1089) is a plain shared integer updated by [generation](../../indra/llmath/llvolume.cpp#L2103) and destruction. New worker jobs should accumulate their own counts and let the owner combine them. Publish the optimized topology, vertex streams and any joint bounds as one immutable revision. A late skin result may attach bounds only if it matches both the skin and geometry revisions.

### From object data to draw ranges

For a non-bridge group with alpha, a change greater than 0.64 in the length of the difference between two normalized viewing directions can [mark alpha order dirty](../../indra/newview/llspatialpartition.cpp#L682). [Rebuilding](../../indra/newview/llvovolume.cpp#L6057) accepts either geometry or alpha dirtiness, clears the draw map, detaches face buffers and can [force face conversion](../../indra/newview/llvovolume.cpp#L7106) for the other buckets too. The trace lacks reason codes, so the frequency of alpha-only rebuilds is unknown.

Inactive object and parent transforms and scale enter the [relative matrix](../../indra/newview/llvovolume.cpp#L2272). [Face conversion](../../indra/newview/llface.cpp#L2127) applies it to the positions and packs a texture slot into the fourth component. [Changing that slot](../../indra/newview/llface.cpp#L461) can mark positions for rebuilding. Matching assets placed at different locations can therefore yield different packed bytes. The current [arena sample](31-static-arena.md) consumes a position-only projection. True asset instancing needs object-local geometry before this conversion and a separate description of placement, shading and texture selection.

Two other costs merit targeted checks. The [all-face texture animation branch](../../indra/newview/llvovolume.cpp#L6363) can scan texture entries inside the face loop. [Mapped-range bookkeeping](../../indra/llrender/llvertexbuffer.cpp#L1598) scans previous intervals and accepts overlaps. Adjacent writes remain separate until [flush](../../indra/llrender/llvertexbuffer.cpp#L1886). Both can grow quadratically for the affected inputs. Measure iteration counts before assigning them a share of the timing.

Track LOD changes by origin. [Projector residency](../../indra/newview/llprojectorshadows.cpp#L2046) can [force the volume to level 3](../../indra/newview/llvovolume.cpp#L1886), then return control to the camera after unpinning. Changing that policy can affect visible objects as well as casters. Preserve both outcomes during migration and account for lamp-driven changes separately. Likewise, a [group rebuild](../../indra/newview/llspatialpartition.cpp#L330) can schedule another mesh check if the dirty bit remains set. Compare the revision consumed by the first rebuild with the one requested before suppressing later work.

## Recommended experiment

1. **Count why work was requested.** Record revisions for topology, LOD, face attributes, skin weights, material bindings, order, pose and bounds. Count requests, actual changes, bytes copied and uploaded, and outstanding work at each flush. Keep render-map order and bind transitions per pass. Use aggregate counters per frame to bound observer cost.
2. **Reuse immutable inputs.** Publish validated object-local streams once per asset revision, actual LOD and vertex layout. Retain the previous version through its last GPU reader. Keep pose palettes, placement and mutable face state separate. The [two recorded series](evidence/room-repeats.json) contained 4,677 and 7,603 successive mesh observations with changed pose and unchanged geometry. Capacity limits and missing draw order prevent a prediction of instancing yield.
3. **Change order without rewriting vertices.** First replay an alpha-only order change with opaque neighbours. Keep sorted and stochastic order, texture slots, cutouts, glow, UV animation and exact position arithmetic. Compare all attributes, indices, color and depth with the direct control. A true geometry edit during the same frame must survive any skipped refresh. Preserve classic avatar morphs, flexible volumes, animated children and direct glTF paths as separately tested producers.
4. **Measure and qualify.** Compare first load, a settled view, turning and movement. Track build p50 and p95, bytes transferred, worker queue age, time to usable LOD and main-thread waits. Recheck full-avatar coverage and the 512², four-read shadow path separately. Preserve the accepted viewer for comparison. No in-world change is proposed by this measurement.

## Reproduce locally

With the original private trace and the matching Tracy exporter, set `$trace` to the trace file and run from the checkout root.

```powershell
$exporter = 'build-vc180-m1/packages/bin/tracy-csvexport.exe'
python -B experiments/llrender/proof/mesh_build_profile.py $trace --exporter $exporter --verify
```

Omit `--verify` to print aggregate results for another capture with matching zone names. Use `--record` to refresh the pinned receipt. The script checks call counts and inclusive nanoseconds against a separate whole-trace export. No viewer or network connection is needed.
