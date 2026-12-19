<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Continuous point shadows and 512² avatar shadows

**19 December 2026 · codex/llrender-redesign · experimental viewer**

Open `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-virtual.exe` directly. No launcher or recording flag is required. Use Stochastic with local shadows enabled. The [startup record](evidence/virtual-startup.json) pins the binary and the entire shader set. The previous projector executable remains available. The [first in-world walk](#first-in-world-walk) passed the recorded coverage checks and failed the performance target. Visual acceptance is open.

## Why walking past a light could change its shadow

The old point selector ranked bulbs by eye distance. A bulb that dropped from sixteenth to seventeenth lost all six shadow records. Deferred lighting could still draw the bulb through an unshadowed path. A separate distance and view dependent policy changed the sampling grid. A physical 512 square with 16 texels of border per side has only 480 useful samples. A 64 square has only 32.

[Replay](proof/virtual_replay.py) uses 1,719 recorded eye positions and two versions of the scene. The first carries forward the last available room census. The second keeps the final room fixed for the entire walk. These are selection simulations. The [evidence](evidence/virtual-replay.json) keeps the historical submissions separate.

| Scene used for replay | In-range evictions with nearest 16 | New in-range evictions | New peak bulbs |
| --- | ---: | ---: | ---: |
| Twelve room samples held between updates | 209 | 0 | 106 |
| Frozen final room | 208 | 0 | 106 |

The first simulation covers 166,470 required lamp and display pairs. Ranking omitted 140,931 of them. The updated rule kept all of them. This establishes that camera motion alone could trigger the defect. It does not identify a particular pixel in a recording.

## What the viewer does

* [Selection and rendering](../../indra/newview/llprojectorshadows.cpp) on GL 4.6 retain every eligible nearby bulb through the existing range hysteresis, measured from the lighting sphere of 1.5 times the authored radius. The viewer still excludes attachments, bulbs below 2.5 m radius and linear colour magnitude squared below 0.02. The viewer's general local light count, the reach fade and the pre-4.6 policy remain separate constraints.
* A virtual address is a lamp and face. The display thread maps each address to a [physical slot](../../indra/newview/llshadowpagetable.h). A point lamp claims all six slots together. A 544² physical face holds a 512² interior and 16 real guard texels on each edge. The camera can no longer trade a resident face for a smaller one by moving closer or looking away. A [complete cube](../../indra/newview/llpointshadowgrid.h) must have six ready faces compatible with the newest drawn transform on both the box and fullscreen lighting paths.
* Static geometry and current avatar poses share the same coordinates, depth comparisons and existing bilinearly weighted PCF. For projectors, guarded faces meeting padded caster bounds, the light sphere and the authored beam request the same detail. The wearer also keeps the existing receiver hold. A narrow projector needs 512² without a border. Changing storage invalidates the old projection and requires a fixed draw before composition, including the first display after a caster leaves. Static depth remains separate from the live avatar layer. The earlier floor, precision, projector group and full-pose fixes remain in the build. No new compute dispatch or shader change is needed.
* [Windows sparse storage](../../indra/newview/llshadowpages.h) uses GL_ARB_sparse_texture. The virtual extent on this machine is 32,768². The lower 8,192² square holds the dense projector pool. The other addresses are backed in groups of 4 × 4 slots. A 2,176² allocation is divisible by both the D32F 128 × 128 and RGBA16 128 × 64 hardware pages. Static and live depth and transmission all need backing before placement. Empty groups can be returned. Failed releases quarantine the group. Repacking the dense square leaves the virtual faces alone. The optional private avatar replay mirrors the live address layout in separate depth storage.
* The physical budget includes the dense square and is capped at half reported VRAM or 8 GiB, whichever is smaller. This machine admits 976 slots. Unsupported devices, a failed sparse setup or excess demand can use the adaptive dense allocator at lower detail. This is a limit of the candidate. At complete exhaustion or a failed draw there can still be missing shadows. The page unit here is a full face. Finer receiver-driven tiles and equivalent sparse storage on other platforms remain future work.

## Checks and limits

The [capacity estimate](evidence/virtual-replay.json) uses 24 separate room censuses. Counting all six faces per nearby in-range bulb plus projected avatar intersections gives a peak of 817 with beam and radial tests and 854 when including guarded projector intersections before those tests. Unknown bounds, held records, moving objects and changing scene membership can change demand. The 854-face envelope uses 54 physical groups plus the dense square, 7,747,141,632 bytes. Desktop textures, scene assets, optional diagnostic buffers and driver overhead are additional.

* [CPU fixture](proof/virtual_pages_test.cpp) exercised 118 complete bulbs and 146 projector faces, release, reuse, a failed cross-group allocation, quarantine and all six publication checks. The existing grid, 708 receiver layouts, wide projector, scheduling, timer and avatar diagnostic controls passed.
* [Sparse GPU fixture](evidence/virtual-gpu.json) on the RTX 5070 Ti and driver 621.47 checked 66,289,664 depth and tint texel pairs and 5,600 filtered samples. It exercised an occluder in the live layer, restoration from static depth, guard isolation, decommit and reuse. It samples the viewer's gather and transmission helpers. Full in-world filtering and the appearance of the walking avatar remain unverified. Two earlier hidden-context starts failed before the sparse calls. The recorded run and its verification completed.
* The first full-capacity direct readback stopped at a comparison failure before the fixture recorded the precise address. After adding address diagnostics, five consecutive runs passed, including the [recorded direct result](evidence/virtual-peak.json). A [separate framebuffer clear and readback](evidence/virtual-peak-raster.json) also passed. Each checks 13,680 values across 854 slots and the dense square. The first discrepancy remains unexplained. These tests run isolated from world assets and establish no FPS figure.
* The isolated 840-object viewer passed direct, recorded cold and recorded warm starts with temporary empty profiles, resizes and clean exits. All 254 GLSL files and the generated shadow vertex file matched the prior projector build. Firestorm 7.2.5 remains the ordinary lighting oracle. Virtual point maps and coloured transmission have their own acceptance tests.

## In-world check

Allow the venue and avatar to load fully. Walk naturally past the floor lamps, watching the ground and the whole avatar, especially the back. Check the projected canopy through several cycles if it is in view. No specific path or time limit applies. A stationary caster should keep casting as the light moves between the box and fullscreen draw paths. Illumination can change as a receiver moves through the light.

The ordinary viewer records anonymous `VirtualCoverageV1` blocks every 64 active shadow updates. Bulbs and requested faces are summed over the block. Incomplete counts missing or incompatible cubes. Dense tracks requests that fell back to the adaptive allocator. Missing counts unusable requested faces. Peak slabs reports the highest simultaneous backing count. Inspect these with `ShadowWorkV1` and `WidePoseSampleV1`. A clean counter block cannot prove image correctness. An ordinary launch records no video.

## First in-world walk

The direct launch on 19 December 2026 ran from 02:02:47 to 02:06:45 UTC and shut down cleanly. The viewer logged the current-pose policy, wide projector completion, precision correction and 976 virtual slots. [The anonymous measurements](evidence/virtual-walk.json) retain the full timeline. The area boundaries are absent from this log.

Twenty complete 64-update blocks contained 83,716 point light observations with zero incompatible or missing cubes and 610,111 requested face observations with zero missing faces or dense substitutions. The peak of 58 out of 61 groups corresponds to 7,821.75 MiB including the dense square. That is a backing calculation. Actual total VRAM occupancy and device page faults were not measured. The last 48 updates have work counters only. All 1,328 active updates reported zero stale layers, pose fallbacks, receiver shortfalls and failed fixed draws. Twenty end-of-block samples found 19 partial wide projector groups and recorded 44 face repairs with zero groups left incomplete.

There is a coverage distinction for animated casters. The complete blocks recorded 294,191 successful avatar-layer face draws and 267,824 avatar-occupied faces in the virtual request set. The difference of 26,367 is outside that set. All point faces request virtual storage. Projectors use a narrower beam and range test to request detail than the geometric overlap test used to submit casters. The log gives neither the actual widths of those extra faces nor their visible contribution. It also lacks a paired avatar reference, pixel captures and per-light identity. Visual continuity, edge quality, the phantom pattern and the lighting across the avatar's back still require separate evidence.

The first three complete blocks after point demand reached 105 and the final three complete blocks each cover 192 updates and 189 GPU timings. These are elapsed intervals on the GPU timeline and can include submission gaps.

| Mean per active update | 02:03:40–02:04:01 | 02:04:55–02:06:13 |
|---|---:|---:|
| Tracked point lights | 105.0 | 110.4 |
| Avatar face draws | 348.5 | 466.8 |
| Fixed face draws | 170.8 | 236.4 |
| Avatar layer GPU ms | 27.2 | 229.7 |
| Fixed scene and repair GPU ms | 42.2 | 70.2 |
| Total local shadow GPU ms | 69.4 | 299.9 |

During the late window, 38,359 of 45,380 fixed face redraws repeated a draw from the preceding frame. The first recorded cause for 38,817 was a movement notification. The [notification](../../indra/newview/pipeline.cpp#L3298) precedes the move-list check. It cannot establish an actual caster change. The [dirty feed](../../indra/newview/llshadowdirtyfeed.cpp#L308) explicitly excludes avatars and attachments from normal fixed updates.

For comparison, only full work blocks inside 61–196 seconds after the final teleport were used from both the earlier receiver walk and this walk. Mean shadow GPU time rose from 71.7 to 248.8 ms, with 95% of the difference in the avatar interval. Reported median FPS went from 9.75 to 3.0. The viewer divides recent displays by a nominal ten seconds. These were different walks with different loading and caster populations. The result identifies a stage, without attributing the difference to sparse storage, resolution, any specific avatar, or any particular light family.

Next measure depth restoration and copying separately from caster rendering, split caster visits and submitted primitives by lamp type, and check how many movement notifications change the contents of a fixed face. Preserve the current-pose and full-cube requirements throughout.

Reproduce the anonymous aggregation locally with the two private logs kept under the ignored observation directory.

```powershell
python -B experiments/llrender/proof/virtual_walk.py reports/llrender/observations/20261219-020247-virtual/Vulkanstorm.log reports/llrender/observations/20261219-002159-receiver/Vulkanstorm.log
```

## Repeated triangle processing

The [point face replay](proof/triangle_repetition.py) isolates the effect of projecting one already posed avatar into multiple light views. It takes the six earlier recovered poses from ticks 12–17, selects nearby point lights with the new sphere rule at each census, then tests all six guarded frusta against the padded bounds. This gives 86 light and pose pairs and 138 candidate faces. The [GPU results](evidence/triangle-repetition.json) count primitives and vertex invocations separately from elapsed queries on the RTX 5070 Ti. Each pose uses five warmups and 24 timed repetitions per variant in rotating order. All variants clear the complete layered depth target.

| Work per pose | Submitted triangles across six poses | Median GPU ms per pose |
|---|---:|---:|
| Clear only | 0 | 0.047 |
| First face | 3,081,433 | 0.076 |
| First four faces | 12,325,732 | 0.149 |
| First sixteen faces | 49,302,928 | 0.528 |
| One call per candidate face | 70,726,323 | 0.770 |
| One multi-draw covering all faces | 70,726,323 | 0.769 |
| One instanced draw covering all faces | 70,726,323 | 0.769 |
| One multi-draw after rejecting out-of-frustum clusters | 43,571,595 | 0.571 |

The first three face subsets are scaling controls. The four complete variants matched every one of 40,839,168 D32F values, including guard bands. Rasterizing only the rejected clusters produced zero coverage. Bounds for consecutive groups of 128 triangles removed 38.4% of submitted triangle instances, with 25.8% lower median GPU time than dense multi-draw. That still leaves 14.14 submissions per source triangle on average across distinct views. Only 107 of the 138 faces received any depth. Empty output alone is insufficient to reject a face in advance.

The proof uses the full geometry of parts with nonzero base alpha and treats both windings as opaque. It excludes live texture discard, transmission, skinning, other avatars, fixed-depth copies, submission setup and receiver shading. The NumPy cluster builder alone took 18.77 ms median per pose. A faster production implementation must demonstrate end-to-end savings including that work. These are isolated projection costs. They do not apportion the 229.7 ms avatar interval from the later walk. The [earlier simplification trial](09-point-quality.md#shadow-mesh-trial) measures the additional visibility errors of reducing actual mesh detail.

The viewer caches [joint matrices](../../indra/newview/llvoavatar.cpp#L11398) while [rigged shadow draws](../../indra/newview/app_settings/shaders/class1/deferred/shadowSkinnedV.glsl#L32) still deform the vertices for each view. A useful next test would share current deformed positions and measure copy, skinning, projection and cluster preparation separately. Classic body skinning, attachment opacity and the order of arithmetic at high elevation need explicit checks.

Reproduce on the same machine with the earlier private geometry packets and the M1 environment below.

```powershell
python -B experiments/llrender/proof/triangle_repetition.py reports/llrender/observations/20261218-183044-room
```

## Reproduction on the development machine

From the checkout root with the existing configured M1 build and private room packets, run the following PowerShell sequence. The large capacity fixture checks available VRAM before allocating and should run with the viewer closed.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
g++.exe -std=c++20 -Wall -Wextra -Werror -O2 "$p/virtual_pages_test.cpp" -o "$env:TEMP/virtual_pages_test.exe"
& "$env:TEMP/virtual_pages_test.exe"
python -B "$p/virtual_replay.py" reports/llrender/observations/20261218-180721-room reports/llrender/observations/20261218-183044-room
python -B "$p/virtual_gpu.py" --verify
python -B "$p/virtual_peak.py"
python -B "$p/virtual_peak.py" --raster
python -B "$p/avatar_test.py"
python -B "$p/shadow_work.py" --test
python -B "$p/quality_policy_test.py"
$props = (Resolve-Path "$p/virtual.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/virtual_check.py" --prelogin
```
