<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Point-light detail and animated casters

**Decision for the experiment** — Preserve the current pose, render the room and animated layers separately, and choose fine pages from the surfaces that receive light. Give the OpenGL path a graphics-only implementation. Keep the existing avatar visibility diagnostic independent of the shadow producer. M3 stays on hold.

The [next viewer experiment](10-avatar-receiver.md) changes the resolution assigned to whole-avatar receivers and measures the origin of fixed redraws during ordinary use. The quality executable below remains the reference for the two recorded walks.

The [Firestorm reference](01-oracle.md) governs ordinary lighting and projector behaviour. The point shadow and transmission extensions need their own geometric controls. All times here come from one RTX 5070 Ti on driver 621.47. The private sessions are independent walks. The counts never assume two walks took the same route.

## Ordinary launch and shadow coverage

Opening `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-quality.exe` directly must give the same current-pose shadow coverage as a recorded run on GL 4.6. Recording is optional. Only the diagnostic collects a second private rendering of the avatar. The [replacement executable](evidence/quality-policy.json) has passed offline controls. The owner subsequently confirmed a direct start and the viewer logged the intended policy. See [the in-world measurements](#direct-run-on-18-december).

The 23:01–23:04 UTC run on 18 December 2026 used the [rejected build](evidence/quality-rejected-startup.json) on GL 4.6. The owner reported renewed avatar flashing and broken lighting and shadows. The ordinary profile log survived. There is no matching per-display trace. The previous binary chose the old capped path when the launch environment omitted `VKSTORM_SCHEDULE`. That path could leave stale poses, drop casters beyond 24 per face and omit classic body geometry from the dynamic pass. Both previous startup tests supplied the recording flag. The log cannot establish the exited process's environment or attribute each reported defect.

The [admission policy](../../indra/newview/llshadowadmission.h) now selects grouped current-pose draws, all intersecting casters and separate body dispatch from GL capability alone. Modes 2 and 3 select recording detail only. The older bounded experiment remains in its pinned binary. The pool logs the effective policy even without recording. Missing point faces, failed repairs and incomplete overlays emit warnings.

The [offline regression](proof/quality_policy_test.py) checks ordinary and recorder environments, runs the compiled scheduler with both and rejects startup evidence missing the ordinary path. The synthetic pressure case admitted all 324 faces and 20,736 caster visits. All 254 staged GLSL files matched their sources. The GL [floor comparison](evidence/floor-vertices.json) reproduced the prior 720 rows byte for byte, including the known residual at 0.244 mm. These controls cannot establish what the new executable displays in a room.

## Direct run on 18 December

The ordinary launch started at 23:17:55 UTC. The staged executable hash matched the replacement build. The GL 4.6 log recorded `Local shadow policy current pose, all casters, grouped by lamp` at 23:17:57 and reached the world at 23:18:21. No shadow warning appeared through 23:25:13. Warning silence cannot establish pixel correctness or coverage for lamps with no usable faces. This owner session has no paired private avatar redraw. It stays separate from the isolated login checks.

The last observed teleport at the time of this sample finished at 23:18:51. After allowing a minute for loading, the six nominal ten-second reports ending from 23:20:01 to 23:20:52 were **7.8, 8.0, 7.6, 7.5, 8.0 and 7.0 FPS**. Median 7.7. These precede profiler attachment and miss the 25 FPS target by a wide margin. The viewer divides its recent display count by ten even if a report is delayed. There is no motion label.

A separate seven-second [local Tracy profile](evidence/quality-direct-cost.json) captured 32 CPU displays. The [analyser](proof/direct_cost.py) matched 31 to complete GPU frames and current-pose groups. It uses the geometry mask scope to identify local passes, then the grouped pose scope to separate avatar draws from fixed draws. It joins GPU zones by their enclosing CPU submission and rejects overlapping GPU spans. The 21,382 matched shadow passes split as follows.

| Shadow passes | Calls | Median calls per display | Median CPU ms | Median GPU ms |
|---|---:|---:|---:|---:|
| Local fixed scene | 8,209 | 258 | 69.56 | 63.63 |
| Local avatar layer | 13,052 | 420 | 55.40 | 58.71 |
| Other | 121 | 4 | 14.21 | 10.22 |

Each call is a `renderShadow` pass that can issue many GL draws. The medians are independent. GPU shadow passes averaged 139.62 ms out of 179.13 ms per profiled frame, about 78%. CPU and GPU intervals can overlap. Tracy recorded almost 86 million zones and affected throughput. Use the earlier ordinary readings for frame rate. The trace cannot distinguish a lamp move, resized face, invalidated static object or other fixed redraw request. Record those causes before relaxing any validity checks. Lower avatar triangle counts alone would leave the fixed work intact.

The private trace can be analysed again from the repository root with the prebuilt [GPU reader](proof/tracy_gpu.cpp).

```powershell
$p = 'experiments/llrender/proof'
$run = 'reports/llrender/observations/20261218-231755-direct'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
python -B "$p/direct_cost.py" "$run/direct.tracy" --exporter "build-vc180-m1/packages/bin/tracy-csvexport.exe" --gpu "$env:TEMP/zone-one/Release/zone_times.exe" --out "$run/direct-cost.json"
```

### Two longer walks on the direct launch

The owner reported subtler self-shadow defects and poor ground shadows from point lights. Both remain open. The ordinary session ended with a quit request at 23:35:26 UTC and a clean goodbye at 23:35:45. No shadow warning appeared in the entire session. The initial unrecorded walk cannot be reconstructed. With the owner's agreement, two subsequent client-only videos and six local Tracy profiles were saved before exit. The private videos include viewer UI and stay in the ignored observation folder.

The two clips contain 528 and 405 decoded frames. A brightness scan across the central view including the avatar selected changes for inspection. It includes the background and cannot segment individual receivers. In the first clip a light boundary advances across the back at 49.00–49.60 s near the terrace. In the second the legs are partly lit at 31.933 s, then both legs and much of the back brighten by 32.000 s near the pool table. The bright state persists through 32.933 s. Those transitions warrant testing for coarse shadow edges. Neither shows a one-frame brightening immediately followed by a return to the original level. The largest apparent reversals in the second clip at 17.4, 38.67 and 55.93 s coincide with foreground obstructions. At this cadence the videos can miss short events. No individual lamp, pose or face width is identified.

[Six timing segments](evidence/quality-walks.json) total 72.40 s, separate from the initial short trace. Each segment yielded one incomplete display, excluded by the same nesting checks. Means here are weighted by matched display count. A pass denotes one call to renderShadow. Intervals include any driver and submission stalls between timestamps.

| Route | Matched displays | Fixed passes per display | Dynamic passes per display | Fixed GPU ms | Dynamic GPU ms | All shadow GPU ms | Frame GPU ms |
|---|---:|---:|---:|---:|---:|---:|---:|
| Club to terrace | 269 / 272 | 196.3 | 325.6 | 51.30 | 38.23 | 98.27 | 132.69 |
| Main floor | 202 / 205 | 225.4 | 315.9 | 58.69 | 63.00 | 130.68 | 173.97 |

Over both sets, 251,605 shadow passes occupied 74.6% of measured GPU frame time. The main floor averaged fewer dynamic passes but more time per display in them. Neither the number of submitted triangles nor GPU execution alone can be inferred from these scopes. A fast path must address both the cost per pass and repeated requests for fixed depth. Keep the current-pose requirement and measure the causes of fixed redraw before changing invalidation. The six traces are named `area-1.tracy` through `area-3.tracy` and `main-1.tracy` through `main-3.tracy` in the same folder. Each can be analysed with the command above using a separate output path.

## Blocker distance and shadow edge steps

The [controlled GL study](proof/point_gap.py) loads the existing cube lookup unchanged. A lamp sits 4 m above a level floor. Every texel on the downward face holds a solid plane. No screen-space contact blocker, tint, distance fade or material response contributes. At normal incidence the gradient and normal offset vanish. With interior width N, the one-texel depth bias rejects a parallel blocker at gap h unless h exceeds 8 / (N + 2) metres. Testing 14 gaps per size, including a quarter millimetre either side of that boundary, confirmed it on the RTX 5070 Ti.

The second control moves a half-plane 300 mm above the floor in steps of one eighth of a projected texel. The [measured step](evidence/point-gap.json) is the largest movement of the 50% visibility crossing over 16 edge positions. The last column changes only the lookup, keeping identical depth samples.

| Allocated width | Interior | Viewer cutoff in mm | Viewer edge step in mm | Plane lookup edge step in mm |
|---:|---:|---:|---:|---:|
| 64 | 32 | 235.29 | 250.27 | 250.00 |
| 128 | 96 | 81.63 | 83.44 | 83.33 |
| 256 | 224 | 35.40 | 35.76 | 35.71 |
| 512 | 480 | 16.60 | 16.69 | 16.67 |
| 1024 | 992 | 8.05 | 8.08 | 8.06 |

At 64, even a solid blocker 200 mm above the floor left the receiver fully lit. The independent receiver-plane lookup caught that blocker and every tested gap above 1 mm. Its edge still moved by 250 mm on the same grid. Depth bias and spatial sampling therefore need separate remedies. These numbers establish a mechanism shared by fresh and cached maps. They do not measure a specific lamp from the walk or a curved avatar surface. Evaluate tighter receiver-plane depth checks together with fine page coverage and test for self-shadow acne before any viewer change.

## Native depth in the viewer

The previous [resize control](08-observations.md#point-light-detail-and-resizing) found 962,839 false shadows on unobstructed floor receivers after a simulated 64 to 256 enlargement. Repeated depths were being interpreted at the new spacing.

The [point face rules](../../indra/newview/llpointshadowgrid.h) allow relocation at the original width. A different width invalidates both fixed depth and dynamic footprint. [The viewer adapter](../../indra/newview/llprojectorshadows.cpp) omits such entries from repack copies, retains previous occupancy through classification and performs mandatory fixed fills before the current-pose groups and the independent reference. The lighting pass checks the actual drawn width. Projectors keep their previous policy. Existing world shaders, alpha, projection, transmission and filter code stay unchanged.

One pose supplies the lookup matrix for a point lamp. A fresh face under an avatar could cause a neighbouring face at an old pose to be treated as fully lit. On GL 4.6 a moving lamp or stale pose now requires a fresh fixed draw for each affected placed point face, including those without avatars. The [grid test](proof/point_grid_test.cpp) rotates the occupied face through all six positions and checks a failed draw and retry. A missing face can still read lit. Mandatory work can exceed the frame budget. The adapter has no GL completion result for a submitted fixed draw. The independent page model below addresses publication separately.

## Select and refresh detail

The [OpenGL replay](proof/point_virtual.py) takes the same pinned solid room geometry used for the [original quality study](evidence/point-quality.json). At 1024 × 640 it reconstructs all visible floor intersections within 0.25 mm of the broad slab. The three views contain 36 above-floor point-light observations with at least one receiver inside the influence sphere. The study excludes missing geometry, other receiver surfaces, attached or animated objects, blends, cutouts, screen contacts, tint and post-processing. It cannot attribute an individual video defect to a lamp.

1. Reserve six current 128 × 128 roots. Divide each 1024 × 1024 fine face into 8 × 8 pages. Every physical page has its own 16-texel guard on each side, for a 160 × 160 footprint. A 32-bit depth page costs 100 KiB. Anchor the raster viewport to the face, scissor the requested rectangle and copy the native D32F rectangle exactly. Translating the viewport to the storage slot had changed 42 visibility observations by over 0.00001.
2. Count the pixels that need each page, including adjacent faces in the seam band. A [Slang fragment pass](proof/point_feedback.slang) counts a batch of lamps in one fullscreen draw. The [three-slot readback](proof/point_feedback.py) polls with a zero timeout. Busy queues omit hints. Feedback affects priority only. A light or caster revision invalidates depth independently of the feedback clock.
3. Rank by receiver count and retain an incumbent through a 12.5% challenge margin. Use a [bounded pool](proof/point_residency.py) with explicit submission completion, disjoint writes, failure cancellation and a publication step. Under pressure blend complete fine and root visibility over four displays in **both** directions. A turning camera can reverse retirement without a pop. An invalidated page cannot fade using old depth.
4. On a new revision, reserve fresh storage for all six roots and redraw continuing pages before publication. Carry forward only the coverage weights and priority for the same logical light. Fall back to the current root if capacity or submission fails. This quality policy can temporarily require an extra bank and more than the ordinary draw budget. The test exercises one replacement per path. Production requires retirement fences on every bank or a current coarse fallback when all spare banks are busy.
5. The common room harness also compiles a separate tiled-light compute program. The new [GL path](proof/point_virtual_gpu.py) rejects a dispatch. The existing viewer's whole-avatar measurement still uses its own compute collector. Its timings include diagnostic overhead.

[Measured demand](evidence/point-feedback.json) matched the additive GL_POINTS control in all 45 batches, including reversed lamp order and shorter lists. Fifteen forced attempts against a full ring were skipped safely. Median / p95 times for the measured batches were 0.028 / 0.039 ms GPU, 0.029 / 0.047 ms CPU submission and 0.041 / 0.237 ms CPU retrieval after readiness. The slow reference took 0.701 ms GPU per lamp at median. The batched trial varies lamp count and measures the collector alone. The room replay also performs synchronous readbacks for independent comparisons. Neither timing predicts viewer FPS.

## Resolve and test the shadow

For every stored sample the [Slang lookup](proof/point_virtual.slang) intersects the texel-centre ray with the geometric receiver plane. It stops 1 mm short along the normal and compares reversed depth. It rejects invalid intersections, normalizes the remaining weights and interpolates visibility. The same calculation applies to the actual grid used after fallback. Within three fine texels of a cube edge, combine all contributing faces using a common level weight. Each face has at most 12 fine texels of lateral displacement, leaving room for the seam and bilinear endpoints in the native guard.

The hard control is four weighted comparisons. The area approximation uses a 16-tap blocker search and 24 disk samples using a radius of 8.05 mm. Its angular spread is proportional to the difference between average inverse blocker distance and inverse receiver distance. The estimator has finite search and filter support. The independent [CPU reference](proof/point_area.py) traces 64 different emitter positions through actual triangles for each receiver. These are visibility measurements before distance falloff, BRDF, tone mapping and contributions from other lamps.

| Grid | Hard disagreement with centre ray in edge band | Mean absolute visibility error against disk, hard | Same error, soft | Soft error in edge band |
| --- | ---: | ---: | ---: | ---: |
| 128 root | 25.103% | 0.02665 | 0.02671 | 0.28765 |
| 1024 virtual | 3.967% | 0.00445 | 0.00341 | 0.05332 |

The [full comparison](evidence/point-virtual.json) covers 5,221,386 receiver and light pairs, including 321,565 inside the boundary band. The 1,000 requested fine pages out of 13,824 possible pages reproduced full-resolution hard and soft visibility exactly. This is a count of pages over individual lamp trials. Actual pool size depends on concurrent demand, roots, guards, caster changes and frames in flight.

- In the [analytic controls](proof/point_virtual_controls.py), 655,360 tilted samples across all faces passed both self-shadow and a blocker 2 mm in front. At the off-centre 600 mm seam case, the worst filtered change across 0.02 mm fell from 22.11 to 0.116 percentage points. All 19,224 seam pairs stayed under a 0.3-point jump.
- A 3.906 mm strip at two metres survived all 513 rows. A half-width strip between sample centres disappeared on every row. At 0.1 m separation the 10–90% transition was 6.25 mm versus the analytic 0.284 mm. At two and three metres it measured 12.54 and 35.00 mm against 11.06 and 33.18 mm. Near-contact and subtexel silhouettes need additional sampling or a representation that preserves partial coverage.
- Three 28-display camera paths used the lamp with the most measured edge pixels per view, half the requested capacity, delayed slot reuse and a failed draw batch. They rechecked every original receiver at fixed world coordinates while deriving demand from the moving view. Immediate invalidation caused 42,021 changes larger than 0.25 on unchanged geometry. The [replacement trial](evidence/point-refresh.json) used one-display-old priorities and a spare bank. It eliminated those jumps through replacement and settled to zero change on the final three holds. Translating the lamps by (0.18, −0.07, 0) m tested genuinely changed depths. The outputs followed the new fine and root controls. Real light motion can change visibility by one.

## Animated casters

A virtual page avoids repeated work for an unchanged room. A moving sleeve can change the nearest depth at its previous and current positions. Reuse the static depth, then draw the current pose wherever a receiver can see either footprint. Retain the full-detail visible mesh. Skin once per pose and share the posed stream across lamps. Cull whole groups of triangles conservatively against the required light frusta. A single important silhouette can span many tiny triangles.

### Actual overlap

The [workload audit](evidence/avatar-load.json) measures 7,649,932 avatar visits to 1,254,974 active faces across 445,299 lamp updates in the exhaustive walk. That is 6.10 visits per face and 17.18 per lamp update. The same caster can visit several faces. In a separate selected subset of 4,976 current point faces from the earlier room walk, 2,986 admitted multiple avatars. Selection favoured faces near the observed avatar. Across all lamps and projectors, every one of the 3,956 recorded scheduler updates had at least one face with at least three admitted casters.

Keep the estimates for 60 avatars and four lamps per avatar separate from these observations. The older exhaustive stream lacks distinct caster–lamp pairs. Treat the proposed 91 ms and 3 ms crowd numbers as hypotheses. Do not extrapolate a frame time by multiplying a single-avatar benchmark by 60. The mixture of draw sizes, overlapping lights, culling, driver cost and the rest of the frame matter. Do not drop every lamp under an arbitrary percentage of the total. The cumulative missing contribution can exceed that percentage by a large margin.

### Shadow mesh trial

[Six recorded poses](evidence/avatar-proxy.json) of the inferred camera-followed avatar cover 142 admitted lamp views at 512², including 86 point faces. At tick 17, 1,082,773 of the 1,580,412 recovered triangles have zero base alpha. Keep a complete opaque control and a second opaque control using all 497,639 triangles with nonzero base alpha. Treating the zero-alpha triangles as solid changes visibility by itself. Neither interpretation includes texture discard, transmission or the full live casting policy.

The [replay](proof/avatar_proxy.py) uses the [bundled meshoptimizer](proof/proxy_reduce.cpp) per part. It caches the reduced index list for each part across poses. It never uses an old posed vertex buffer. A change to object generation, face, input vertices, joint data or index topology requires new indices. The first sample builds 463 active parts. Subsequent samples reuse 457 to 461. This is a private in-memory proof. No avatar content enters the repository or a shared disk cache.

Every trial draws both windings using the same conservative 128-triangle cluster test and one layered indirect submission. Timings are GPU median and p95 over 96 measured submissions per variant, with four warmups per pose. Each submission clears and draws the **entire admitted lamp set for that pose**. Skinning, pose solving, simplification, CPU culling, uploads, readbacks, shadow evaluation, the rest of the scene and presentation are excluded.

The full nonzero geometry supplies all receivers from six enclosing views along the avatar root axes, with local −X used as the rear convention. All 699,386 covered receiver samples across the six poses contribute where they project onto admitted point faces. This produces 5,752,333 hard-shadow comparisons including 1,193,957 rear comparisons. Both inputs use the exact same receiver, nearest texel and axial bias of half a face texel plus 1 mm. A flip means the binary visibility decision changed. These views isolate geometry sensitivity. They cannot establish final colour or temporal flashing in the viewer.

| Caster policy | Mean triangles | GPU median / p95 ms | Changed body tests | Changed rear tests |
| --- | ---: | ---: | ---: | ---: |
| Complete opaque sensitivity control | 1,596,309 | 2.908 / 4.112 | 1.507% | 0.225% |
| Nonzero reference | 513,572 | 0.904 / 1.753 | 0 | 0 |
| Topology constraints, target 50k | 85,253 | 0.181 / 0.380 | 4.507% | 4.334% |
| Aggressive, target 50k | 44,007 | 0.111 / 0.221 | 8.136% | 7.471% |
| Aggressive, target 20k | 15,669 | 0.071 / 0.108 | 13.793% | 13.013% |
| 10 mm error setting | 86,212 | 0.163 / 0.212 | 2.679% | 2.984% |
| 1 mm error setting | 121,416 | 0.217 / 0.314 | 0.297% | 0.369% |
| Preserve body and non-opaque parts, topology constraints | 329,934 | 0.516 / 0.814 | 0.147% | 0.257% |
| Preserve body and non-opaque parts, 1 mm | 331,001 | 0.509 / 0.636 | 0.124% | 0.220% |

**Reject a uniform triangle quota.** Even the 1 mm setting changed 17,063 decisions, including 4,406 on the rear. Among point texels covered by both versions, 134 moved by over half a texel pitch in axial depth. A simplifier's error metric in the first recovered pose cannot certify deformed silhouettes or depth. The protected 1 mm case still changed 7,121 decisions. Keep full-detail self shadows during qualification. Test simplified casters first on distant receivers, gated by measured per-part and per-pose errors at the actual light projection. Preserve authored opacity boundaries, joints and thin parts. A missing acceptable proxy uses exact geometry. A previous frame's depth cannot replace current geometry.

### Position arithmetic

The [standalone compiler and driver check](evidence/position-contract.json) reproduces a real loss of rounding control with Slang 2026.17-25-gc7954ebd1. Annotating a returned vector or position member protected the intermediate multiply and add in emitted GLSL but lost protection on the final pair, including with precise floating-point mode. The driver produced −2⁻²⁶ for an expression whose separately rounded result is zero. A named precise local worked on this fixture. Invariance across programs is a separate requirement.

For the generated GLSL fixture, insert the following declarations separately after the version header. All six variants passed the driver and glslang contract. In this toolchain, combining both qualifiers into one declaration lost the final pair again.

```glsl
invariant gl_Position;
precise gl_Position;
```

Check the output decoration and all arithmetic dependencies in every new position producer. Direct Slang SPIR-V with precise mode protected the four operations but still lacked the invariant decoration. This [fixture](proof/position_contract.py) is a compiler regression test. It does not rewrite existing viewer code or establish the cause of an in-world flash.

## Reproduce

Run from the repository root with the provisioned Windows toolchain. The existing private packets stay in the ignored reports directory. The GPU runner uses the installed driver and the avatar benchmark requires layered vertex output. Exact verification excludes timings. The disk reference is expensive.

```powershell
$p = 'experiments/llrender/proof'
$obs = 'reports/llrender/observations'
$walk = "$obs/20261218-183044-room"
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
& "$p/schedule_test.cmd"
python -B "$p/quality_policy_test.py"
g++ -std=c++20 -Wall -Wextra -Werror -O2 "$p/point_grid_test.cpp" -o "$env:TEMP/point_grid_test.exe"
& "$env:TEMP/point_grid_test.exe"
python -B "$p/point_area.py"
python -B "$p/point_gap.py" --verify
python -B "$p/point_residency_test.py"
python -B "$p/point_virtual.py" $walk --verify
python -B "$p/point_feedback.py" $walk --verify
python -B "$p/point_refresh.py" $walk --verify
python -B "$p/avatar_load.py" "$obs/20261218-180721-room" $walk "$obs/20261218-190745-complete"
python -B "$p/proxy_reduce.py"
python -B "$p/avatar_proxy.py" $walk --verify
python -B "$p/position_contract.py" --driver
python -B "$p/complete_walk_test.py"
python -B "$p/quality_work.py"
```

For the optional [comparison plot](proof/point_plot.py), run `point_quality.py` and `point_virtual.py` with the same room folder and the extra arguments `--private "$walk/point-quality"` and `--private "$walk/point-virtual"` respectively. Then run `python -B "$p/point_plot.py" $walk`. It selects the pressure lamp per pose and maximizes ground-truth edge coverage over a 10-pixel grid. It writes the numerical visibility plot to the private point-virtual folder. The first column uses a controlled coarse map with the viewer filter. The live width of those lamps at those exact moments is unknown.

The [optional capture launcher](proof/quality-capture.cmd) sets recording mode 3 in the child. This adds counts of unique admitted casters and caster–lamp pairs per display, separates point visits and measures fixed repairs. A GL primitive counter covers the dynamic overlay interval, excluding private reference redraws. A busy timer ring or unavailable counter leaves a missing observation. No raw avatar identities enter these counters. The [reader](proof/quality_work.py) reports missing observations separately. A failed fixed repair fails the capture. The existing unpaired-display and whole-avatar checks still apply.

The offline pin covers the executable, previous exhaustive binary and entire staged GLSL set. A changed build needs a new reviewed pin. The check-only command reports pending startup checks without opening the viewer. Before an attended capture, the launcher runs any missing initial checks with isolated profiles, no saved credentials and automatic login disabled. The Windows viewer logged a parse warning for the requested loopback login argument, so it cannot be relied on for isolation. One start clears the recording environment, then two recorded starts exercise cold and warm caches. All three must log the current-pose policy. The direct run must leave no packet stream. The following commands show how to perform these startup checks independently.

```powershell
$props = (Resolve-Path "$p/quality.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/observe.py" --quality --runs 2 --burst 2
$starts = Get-ChildItem $obs -Directory -Filter '*-quality-login' | Sort-Object Name | Select-Object -Last 1
python -B "$p/schedule_capture.py" --quality --qualify-starts $starts.FullName
& "$p/quality-capture.cmd" --check-only
```

The in-world gate is one manual login with the launcher, enough time to finish loading, and any walk under the venue lights with the avatar visible from behind. Exit normally. The launcher drains and analyses the session locally. It checks the native-grid fix, the current whole-avatar path and real workload. It cannot certify the offscreen filter or simplified meshes. Keep the 25 fps moving floor and 30–35 fps goal for a separate representative run without exhaustive redraws.
