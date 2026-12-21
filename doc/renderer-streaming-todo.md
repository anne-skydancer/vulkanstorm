<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Renderer TODO for scene preparation and asset streaming

Use `vkstorm-release` at `4030a94df6e` as the integrated baseline. The goal is to keep movement responsive while a region loads, without losing avatars, attachments or pieces of a build. One owner should decide which completed changes become visible per display. Every dependent view should consume the same complete revisions.

## Integration sequence

The branch `codex/llrender-m2-m7` starts with both the projector near-plane correction (#699) and the worn-alpha correction (#700). Keep the seven reviews cumulative. Each review owns its own regression checks. Capture the integrated result for one owner-assisted qualification.

| Review | Responsibility | Check at the boundary |
| --- | --- | --- |
| M2 | Device lifetime and texture publication | Worker completion, memory accounting, stale work and shutdown |
| M3 | Scene comparison | Repeatable scene, pass order, depth, pose, transparency and coverage |
| M4 | Mesh and world delivery | Asset fan-out, stale instances, requested detail and first reveal |
| M5a | Scene publication | One producer before consumers, with immediate removals and current poses |
| M5b | Viewer integration | Normal display, auxiliary views, transition, resize and shutdown |
| M6 | Bounded streaming | Shared admission, fair progress, queue pressure and measured cost |
| M7 | Lamp isolation | Independent point and transmission controls, pending detail and complete maps |

This list defines the integration order. The original milestone acceptance criteria remain applicable. Mark a task complete only after its implementation and checks agree. Finer virtual pages (M8) and retirement of the remaining legacy OpenGL callers (M9) follow separately.

The [integration report](renderer-m2-m7.md) maps each review to the live code and executable checks. The checklist below describes the baseline and the remaining acceptance work. Links with line numbers point to the baseline commit.

## What the earlier trace establishes

The Windows RelWithDebInfo candidate `8902be37396` preceded the teleport integration. A six-second arrival trace contained only four complete CPU frames spanning 834 ms. The comparison used 341 complete frames from an earlier settled visit to the same landing point with the same binary. The visits were unsynchronised.

| Display thread scope | Arrival mean in ms | Settled mean in ms |
| --- | ---: | ---: |
| Cached object updates | 23.07 | <0.01 |
| Geometry update | 16.63 | 0.24 |
| Priority group rebuilds including mesh repository | 40.01 | 0.35 |
| Image update | 7.14 | 1.89 |
| Four disjoint scopes combined | **86.85** | **2.48** |
| Whole frame for context | 208.52 | 40.26 |

These elapsed times include waits. The sample identifies a burst and where to investigate. It cannot establish normal percentiles, savings or performance of the merged release. Keep nested and concurrent timings separate.

## 1. Patch object admission across regions

- [ ] Share one remaining count and absolute deadline across regions per display. Stop on either limit. The [region loop](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llviewerregion.cpp#L1499) copies the count and checks time only when it reaches zero. Include [candidate scans](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llviewerregion.cpp#L1389), failed attempts and child expansion. One frame made 1,240 cached update calls across two regions. The trace did not record the throttle state.
- [ ] Preserve the [startup and grace policy](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llviewerregion.cpp#L1693), zero and disabled modes, urgent updates and self-region priority. Give old neighbouring work a turn. Keep [retirement and teleport arrival](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llappviewer.cpp#L6249) separate from the [ordinary update](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llappviewer.cpp#L6360). Revalidate deferred entries against the [region instance](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llworld.cpp#L1096) and object identity after each yield. Temporary lists are cleared.
- [ ] Test an early Nth item, an expensive first item, a stationary camera, parent arriving after child, removal, teleport and identifier reuse. Verify eventual delivery and zero resurrection after retirement.

## 2. Redesign resource admission across producers

- [ ] First synchronize [texture counter reads](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/llrender/llimagegl.cpp#L168) with [allocation updates](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/llrender/llimagegl.cpp#L72). Test concurrent allocation, statistics and release. Audit explicit mip chains and compressed formats before interpreting estimated memory. A later low of 284 MiB available system commit does not establish paging during the burst.
- [ ] Reserve CPU bytes, GPU bytes and queue capacity before dispatch. Transfer each charge through decoding, staging, upload, residency and retirement. Count shared pages once. Preserve the [512 MiB geometry arena](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/llrender/llgeometrydevice.cpp#L50), [bounded reclamation](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/llrender/llgeometryarena.h#L135), palette and indirect rings, lamp caps and texture eviction.
- [ ] Slow speculative requests first. Guarantee bounded progress for older or oversized units. Test refusal, cancellation, delayed fences, stale device epochs, shutdown and recovery. Balance every reservation and release GL objects on the owning context.

## 3. Redesign scene publication before drawing

- [ ] Prepare replacement groups, linksets and wearers away from the active draw map. The builder [clears the map](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llvovolume.cpp#L6147) before [swapping individual layouts](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llvovolume.cpp#L7474). Retain complete geometry, draw references, materials, coverage, bounds and caster revisions through the [last reader's fence](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/llrender/llgeometrygl.h#L25).
- [ ] Publish a complete unit at the outer display boundary. Apply current transforms and pose every frame. Apply visibility revocations, deaths and detachments immediately. Keep the cloud until [requested worn detail](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llfirstmesh.h#L28) is ready. Keep the current unit visible during later replacements.
- [ ] Audit selection, tools, debug views, probes, impostors and delayed rebuilds. Inject failure after each build step. Verify no partial or stale unit appears, no move waits behind mesh work and no view observes mixed revisions. Preserve one shared allocation, ordered fallback, 32 alpha and 64 solid commands per batch, and reflection probe pacing.

## 4. Redesign mesh completion delivery

- [ ] Separate [request scoring](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llmeshrepository.cpp#L5093) from [worker completion](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llmeshrepository.cpp#L3652) and [instance delivery](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llmeshrepository.cpp#L5242). Coalesce changed priorities once per scheduling interval. Bound elapsed time, bytes and waiting instances. Honour the [5% geometry allowance](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llviewerdisplay.cpp#L837) in [drawable updates](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/pipeline.cpp#L3136).
- [ ] Resume large fan-outs by stable identity. Recheck asset, detail, revision and lifetime after yielding. Never hold a lock, iterator or borrowed volume across a yield. Scheduling delay must consume no network retries.
- [ ] Deliver one asset to thousands of instances alongside a small visible asset. Reverse mesh and skin completions, cancel, detach and reuse IDs. Verify fairness, coherent publication, repaired tangents and face parity against the 2,000-face control.

## 5. Optimize texture streaming within the current backend

- [ ] Share the [2–5 ms slice](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llviewerdisplay.cpp#L947) across cache, fetch, creation and callbacks. The [minimum allowances](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llviewertexturelist.cpp#L860) can extend a spent budget. Account for [pressure downscaling](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llviewertexturelist.cpp#L1195) and emergency progress explicitly. Fast-cache work averaged 5.10 ms inside the 7.14 ms image update.
- [ ] Stage eligible reads off the display thread. Preserve refcount-based eviction, decoding, [upload synchronization](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/llrender/llimagegl.cpp#L1832) and synchronous fallback. Publish the accepted texture, pick mask, alpha coverage and material revision together. Discard stale completions and retain the previous usable mip.
- [ ] Test cold and warm caches, stalled uploads, worker refusal, media, equal-format alpha changes and shutdown. Measure first usable and requested mip times, queue age and bytes in flight.

## 6. Redesign the boundary between the scene and shadow views

- [ ] Move [global priority work](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/pipeline.cpp#L3110) out of [shadow sorting](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/pipeline.cpp#L11632). Shadow calls enclosed 37.09 of 40.01 ms of priority work. That nesting alone cannot establish duplicate geometry rebuilds or GPU cost. Measure total work as well as its attribution.
- [ ] Keep per-view culling, sorting, off-camera casters and map writes. Forward [new lamp detail requests](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llprojectorshadows.cpp#L1753) to the next preparation phase. Preserve pin lifetime. Invalidate old and new bounds, material cutoffs and alpha changes when publishing. Mark only rendered revisions current.
- [ ] Permute view order and inject pending grid changes, eviction and moving wearers. Require zero global deliveries, unrelated flushes or scene rebuilds inside consumers. Keep complete cubes and [coherent grids](https://github.com/anne-skydancer/vulkanstorm/blob/4030a94df6e4acdc01c99ffa6a9a908139dfcad1/indra/newview/llprojectorgrid.h#L93), fixed and moving separation, 512 × 512 interiors, eight coverage samples, four reads, current self-shadowing and Legacy mode.

## Implementation and acceptance

1. Capture the integrated baseline first. Flag existing C++20 use by file before editing. Start with the admission and counter patches. Build reservations and publication together, then connect mesh and image delivery before isolating consumers.
2. Exercise one shared mesh, a worn attachment and a coverage-changing texture under pressure. Extend the [mesh](../scripts/tests/mesh_submission.py), [texture](../scripts/tests/test_texture_streaming_fixes.py), [palette](../scripts/tests/renderer_palette_gl.py), [shadow ownership](../scripts/tests/test_renderer_shadow_ownership.py) and [point-light](../scripts/tests/point_shadow_gl.py) tests. Keep detailed probes out of release.
3. Compare cold and warm arrivals, turns, walking, crowded and build scenes, teleport and delayed teardown. Record CPU and GPU intervals separately, median, p95, p99, worst frame, peak memory, oldest queued item and time to full detail. Report time over 40 ms (25 FPS moving target) and 50 ms (20 FPS release floor), plus progress toward 60 FPS standing with about 60 avatars at the default tier. Reject any change that leaves a persistent backlog.
4. Compare the integrated build with its release baseline in the same scenes. Preserve fixed projection shaders, floor coverage, whole avatars, alpha edges, cloud shade, caster transitions and fallback rendering. Use Firestorm 7.2.5 for shared behaviour and the accepted viewer for extensions. Finish with one combined owner-assisted in-world Release check.
