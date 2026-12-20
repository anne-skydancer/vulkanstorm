<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 34 · M5 frame pacing and the first signed-in measurement

Launch **`build-vc180-m1/newview/M5Stalls/RelWithDebInfo/vulkanstorm-m5-stalls.exe`** directly. Use a normal visit. The display owner records slow frames in the ordinary local viewer log. No script, timer, video, repeat route or always-on Tracy connection is required. Leave the protected M5.3 and resident binaries available as controls. The new build changes measurement only. In-world timing and visual acceptance of this binary remain open.

## Two different slowdowns

The [Rooftops visit](evidence/m5-rooftops.json) was recorded by M5.3 on December 19, UTC. A nominal FPS report divides the number of displays by ten. It cannot provide a frame maximum.

* Around 23:43:04, sampled geometry rose from 353 draws and 5.91 million indices to 2,321–2,333 draws and 38.8–39.6 million indices. Alpha triangles rose from about 335,000 to 2.24 million. The reports fell to 12.4–12.7 FPS.
* From 23:43:39 through 23:44:19 the sequence was 32.6, 17.8, **1.8**, 7.3, 21.0 FPS. At the bottom the viewer counted 18 displays. One 64-update local-shadow block extended over 21 seconds. The named shadow stages averaged 6.95 ms CPU and 5.13 ms GPU per timed update with separate denominators. Averages can hide outliers. Geometry was sampled in adjacent pairs every 300 world displays and missed the trough.
* The 23:43:10 Windows snapshot showed just 600,952 KiB of available commit with 19,489,664 KiB of RAM still available. At 23:44:11 available commit was 2,734,232 KiB and the limit had risen. Neither snapshot covers the slow block. GPU evictions rose during it, with larger bursts elsewhere. The shadow pool retained 61 slabs. These observations cannot establish paging or a GPU stall.
* Across the visit 115 alpha samples had consistent pass counts and the last cumulative stream reported 34,200 accepted, zero rejected. Texture metadata was unverified, with 2,692 sampled draws reporting at least one zero texture name, including possible list holes. Of 10,077 static ranges, 8,954 were retained. The private position pass completed 212 batches, 164 without uploads. Sample reuse cannot establish final colour equivalence.

The [separate M5.3 Tracy capture](evidence/m5-stalls-trace.json) was taken later at another venue. In 976 complete CPU frames the mean was 40.58 ms, p95 58.15 ms and peak 119.06 ms. Only 2.15 ms of that peak was inside the measured M5 scopes. No one-second frame or gap occurred. In 975 matched GPU frames the five stochastic transparency stages took 19.46 ms on average, including 15.62 ms for accumulation and 0.47 ms for the M5 measurement. The GPU timings overlap CPU work. This trace gives a throughput baseline and cannot attribute the earlier stalls.

## How to read a stall

[Frame accounting](../../indra/newview/render_extract/m5_stall.h) follows the main loop, including frames that never present. [Logging](../../indra/newview/render_extract/m5_stall_log.h) belongs to the selected display. It adds no GPU query, readback or fence. No worker holds a pointer into the display thread's frame.

* `M5 interval` records a 100 ms wall interval or inter-frame gap, the last three frames and one following frame when available. Overlapping records are emitted once. Smaller triggers have a one-second reporting interval. Every interval at or above one second gets its own trigger, even back to back. Use frame IDs to order the history. Timestamps on preceding rows refer to emission. Filter on `world`, `focus` and `presented` before comparing runs.
* Each phase is written as `name/microseconds/entries`. Nested work is charged once to the innermost scope. `other` includes the unspecialized parts of the loop. The sum matches wall time up to integer truncation. `gap_us` excludes the previous reporting interval. Main-thread `cpu_us` is coarse kernel and user accounting. A long wall interval with little CPU can include waits or descheduling. A zero value alone proves neither.
* `pending` counts unretired submissions after acquisition. Queue lengths for geometry, spatial groups, GL work and textures are summed at entry to each invocation. Repeated passes can see the same entries. `texture_pops` and `down_pops` count dequeues. `loaded_meshes` counts the local batch after the queue swap. `roots` counts attempts and `past_throttle` counts admissions after the positive throttle reached zero. `network_budget_us` records the incoming budget and `network_limit` counts early stops. Draw and light counts refer to the extracted world.
* `M5 pressure` pairs the most recent memory baseline with a fresh reading before emitting the event. The baseline refreshes at frame entry after 500 ms, so a long gap can precede both readings. Faults include soft faults. `M5 stalls` summarizes all intervals every 300 frames and on close. `max_reporting_us` measures peak end-of-frame reporting time, excluding the timing scopes and entry probe. A permanent hang cannot emit its unfinished interval.

## Bounded work for the integration

At 25 FPS a frame spans 40 ms, at 30 FPS 33.3 ms and at 35 FPS 28.6 ms. These are whole-frame limits. CPU submission and GPU execution can overlap. Use the existing [architecture budgets](02-architecture.md) across the entire frame. Reserve time for ready visible work, input, current poses and presentation before admitting elective work. Stop between complete units. A long frame must not grant unlimited catch-up work to the next one.

| Observed source behavior | Test against a stall |
|---|---|
| [Network processing](../../indra/newview/llappviewer.cpp) starts at 20 ms and can grow to 1 s under sustained backlog. | Check decoded counts, limit hits, budget and exclusive network time together. |
| [Cache admission](../../indra/newview/llviewerregion.cpp) tests time only on the root that decrements the throttle to zero. A fast initial batch can leave the remainder unchecked. [Cache restoration](../../indra/newview/llviewerobjectlist.cpp) can also sort avatar visibility per restored entry. | Compare visibility and admission times with candidate count, attempts and work past the throttle. Retain pending work before changing scheduling. |
| [Pipeline geometry](../../indra/newview/pipeline.cpp) visits the entire priority drawable list despite the time argument. Visible groups rebuild during sorting. Priority rebuilding also drains [loaded mesh batches](../../indra/newview/llmeshrepository.cpp). | Separate drawable work, visible groups, priority groups, mesh notifications and queued GL work from shadow rendering. |
| [Texture downscaling](../../indra/newview/llviewertexturelist.cpp) restarts its timer and can exceed the target to relieve memory pressure. | Check texture queue depths and pops, available commit, working set and forced readback time. |

Select the first scheduling change using slow-frame evidence. Bound deferred preparation by elapsed time, bytes and jobs, keep backlog age and carry unfinished work across frames. Batch compatible ready draws through the arena without reordering transparency. Preserve the visibility of required lamp shadows and publish pose, caster and receiver state together. Verify queue recovery, p95, p99, worst frame and missed or stale shadows alongside mean FPS.

## Post-M5 visual checks

The [two recordings](evidence/m5-candles.json) span 471 and 617 video frames at 30 Hz. In the first clip at +0.100, +0.133 and +0.167 seconds the snow strip under the candles changes from 57.12 to 133.14 to 57.19 in decoded 8-bit luma. All 92 jumps of 40 or more units have the same direction on the paving below. The Legacy control has 22 such jumps, with no samples below 70 versus 314 in the first. The crops, frame rates of the viewer and animation times differ. The measurements describe recorded output only.

The viewer logged the Legacy shadow bypass at 00:08:21 UTC between clips and restored virtual shadows at 00:09:35. Eight-sample stochastic transparency was active in both. The first clip's ten reported shadow blocks had zero missing or incomplete requested faces and zero stale, failed or fallback counts. A lamp dropped before making a request need never enter those counters.

A [source-based counterexample](proof/m5_candles.py) uses a white 5 m bulb at unit scale. A change of intensity byte from 21 to 20 changes squared linear RGB from 0.020346 to 0.018454. The [shadow candidate](../../indra/newview/llprojectorshadows.cpp) must reach 0.02 and the [main light loop](../../indra/newview/pipeline.cpp) requires only 0.001. The bulb can lose all six shadow faces and keep illuminating a blocked receiver. These are hypothetical inputs. The clips contain no emitter properties.

For a fixed blocker repeat 21 → 20 → 21 and sweep radius across 2.5 m independently. Compare lamp selection, six-face readiness, unshadowed irradiance, fixed depth, tint, proxy and contact visibility before and after transparency. A [shadow lookup](../../indra/newview/app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl) can return fully lit. A [point-light discard](../../indra/newview/app_settings/shaders/class3/deferred/pointLightF.glsl) skips the lamp contribution. A [zero-coverage alpha discard](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticCompositeF.glsl) leaves the existing lit destination in place. These cases have different signatures.

For the moving avatar compare the entire silhouette at opaque depth, current alpha coverage, temporal resolve, composite and final AA. Hold sample masks and animation time fixed when testing history rejection. The [M5 measurement](shaders/alpha_measure.slang) has no discard. The [existing history path](../../indra/newview/app_settings/shaders/class1/deferred/stochasticResolveUtilF.glsl) uses camera reprojection. Skinned motion can invalidate it. A common cause of the two artifacts remains unproven.

### After integration · pulsing shadow edge on the wooden floor

The [08:36:12 recording](evidence/m5-floor-light.json) has two different
time scales. The slow change in illumination from clouds is intentional.
The defect to investigate is a repeated leftward crawl and rightward
reset of a shadow boundary. Averaging the first and last second hides it.

On each frame, average rows 425 through 959 and normalize the edge to its
lit and shaded flanks. Track the interpolated 50% crossing. The clip has
54 resets, spaced 9 to 11 video frames apart, averaging 0.325 s (about
3.1 Hz). The median excursion between resets is 1.97 video pixels. Four
step thresholds from 0.55 to 0.75 pixels gave the same count. The 30 Hz
video cannot establish the frequency of a process on the GPU.

The original strip measurements below describe the intended cloud fade.

| Time in clip | Lit strip | Shaded strip | Difference |
|---|---:|---:|---:|
| 11.67 s | 56.78 | 50.75 | 6.03 |
| 14.90 s | 70.61 | 50.75 | 19.86 |

These are mean decoded 8-bit luma values. Across all 533 frames the shaded strip
spanned 50.69 to 50.76. The largest adjacent change in strip difference was
0.51. The estimated half-contrast edge moved from x = 126.54 to 129.05
between the first and last second. Wood grain and changing contrast affect
that estimate. The brace above the boards tracked the lit strip (r = 0.998).
Fitting the lit strip's time series separately to the mean of each of 1,400
tiles, allowing each its own gain and offset, explains 99.28% of their summed
temporal variance. This describes the encoded image. It cannot identify a
lamp or measure physical light intensity.

Five shadow coverage reports stamped from 08:35:54 through 08:36:12 UTC
counted 109,440 requested faces with zero missing or incomplete. The work
reports showed zero failures, stale results and fallbacks. The cumulative
slow and severe counts stayed unchanged between reports. These are aggregate
report times. They cannot establish visibility at an individual pixel or
account for lights excluded before selection.

**First test after integration.** Preserve cloud motion. Follow the edge
at display cadence before and after the shadow history resolve, then before
and after final AA. Log the light identity, depth, fractional shadow texel,
cascade transform and jitter phase. Freeze just the light direction and
repeat. This distinguishes a texel crossing from changes introduced by a
later stage. Neither cause is established by the video.

Include a static opaque structure under an overcast sky alongside the
moving avatar in the silhouette check. The owner observed aliasing on
both. Check opaque coverage and final AA edge and blend weights before
attributing the symptom to an early fragment exit. A shared cause with
the floor pulse remains unproven.

Recheck the [measurements](proof/m5_floor_light.py) with
`m5_floor_light.py <original-mp4> <session-log>`. The recording and log
remain local.

### After integration and mesh presentation · 20 December follow-up

Keep both owner recordings with the [M5Fresh visit](evidence/m5-fresh-world.json)
for review once the renderer and mesh presentation are integrated. The
files remain local. Both are 2558 × 1438 H.264 at 30 Hz. The name records
the end of the clip to within a second. Use the container creation time
for approximate alignment. Viewer display intervals and video frames have
different cadences.

| Screen Recording 2026-12-20 | Creation time UTC | Frames | Duration | SHA-256 |
|---|---|---:|---:|---|
| 093634.mp4 | 09:35:29 | 1,930 | 64.333 s | `edf3fc07bb92ebc314a110bba03d25597f52fd2e4b207a7494cca6f921335bc3` |
| 094258.mp4 | 09:39:17 | 6,619 | 220.633 s | `7a0d14b2e34d4bfc1f62f6b4dd176a187b6f4ec1eccc7652b7963a255b236f4e` |

The second recording spans a teleport arrival around +71 s. Its final
seconds overlap the two [projector coverage reports](46-media-records.md#separate-observations)
around +208 s and +220 s. Each report covers 64 updates. These times
are navigation aids only. Review both recordings in full before relating
any visual event to a counter, an earlier clip or a specific pass.

## Verification

The [signed-out receipt](evidence/m5-stalls-viewer.json) covers the isolated RelWithDebInfo build, 256 pinned shader files, 90,848 bit-exact measurement comparisons, cold and warm method 2 with detail 2, separate Legacy bypass and six resize comparisons. Default startup could select Legacy under load, so the mode test uses a scratch GPU bootstrap. The embedded login panel and caret varied. Outside both regions each capture differed by one code value at one pixel. This does not certify the in-world image.

The [controlled sleep](proof/m5_stall_check.py) applies only to a new signed-out scratch profile. It recorded all nine one-second intervals separately. Two adjacent post-startup frames attributed 1,050.361 and 1,050.047 ms to the requested 1,050 ms background sleep. Maximum measured reporting time was 148 µs in that test. The normal executable has no injected delay.

For maintainers, use the [local runner](30-viewer-device.md#repeat-the-local-checks) including its separate signed-out stall check. Reproduce the anonymous aggregates with `m5_visit.py <session-log> --verify`, `m5_alpha_profile.py <trace-exports> --stalls --verify` and `m5_candles.py <first-mp4> <legacy-mp4> <session-log>`. The original videos, log, Tracy data and scratch screenshots stay out of version control.
