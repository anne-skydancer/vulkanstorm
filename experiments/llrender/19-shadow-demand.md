<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Reducing the work of current-pose lamp shadows

**19 December 2026 · OpenGL 4.6 · codex/llrender-redesign**

Open `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-demand.exe` directly. The [startup receipt](evidence/demand-startup.json) pins the new executable, the earlier composite executable, the renderer layouts and the staged shader files. Keep Stochastic shadows active. No launcher, recording mode or change of preferences is required.

## Why this build exists

The [earlier composite run](evidence/demand-profile.json) yielded 148 complete display windows from 149. Average GPU frame elapsed time was 412.11 ms. Moving local shadow draws took 207.96 ms, fixed draws 29.36 ms and the composite raster and resolve 5.29 ms. The fixed interval reached 137.02 ms at p95. CPU preparation took 111.76 ms including 98.72 ms of posing. GPU and CPU elapsed times overlap.

On 75 displays with zero composite raster calls, 3,529 pose calls consumed 7.478 seconds of CPU elapsed time. Avoiding every one would remove 50.53 ms of posing per display averaged over all 148. This is a conditional calculation for those displays. Rejected publications can still need pose data, and the original profile has no per-person demand mask.

## What changed

1. **Collect the actual point draws before posing anyone.** The [main light loop](../../indra/newview/pipeline.cpp) collects eligible point boxes and fullscreen lights, preserving the original drawing order. The [composite pass](../../indra/newview/llcompositepass.h) checks all six faces, common lamp pose, current caster layers, floor reach and intersections before posing the union of required wearers and their attachments once. The empty union skips posing and upload. Off-camera casters remain eligible. The draw checks the same conditions again. Uncertain floor, material or geometry coverage keeps the detailed fallback.
2. **Submit less detailed geometry for the same shadow.** The [new filter](../../indra/newview/llshadowdemand.h) runs on the current posed blocks after the existing guarded face test. Both self and other avatars keep their detailed original geometry wherever it can affect receivers. No old pose is reused. Within a single compatible opaque depth run the [draw pool](../../indra/newview/lldrawpool.cpp) joins consecutive or overlapping index spans on triangle boundaries. It retains the full vertex range for the single-command fallback.
3. **Keep a fixed page when movement changed nothing.** The [motion journal](../../indra/newview/llshadowmotion.h) can match an unforced rigid bridge move to the associated partition event. The [snapshot](../../indra/newview/llshadowseatstate.h) checks ownership, reverse membership, transforms, bounds, materials, position and index streams for opaque geometry. The seat path remains separate. Two consecutive matching snapshots and identical reported bounds are required. Independent notifications, true movement, missing data or capacity limits preserve redraws. The demand executable allows up to 1 MiB per snapshot with 8 MiB of retained vector capacity per generation. The old log cannot identify which redraws would pass.
4. **Measure the trade.** The [Tracy reader](proof/demand_profile.py) keeps the CPU and GPU timelines separate, recognizes the split preparation scopes and rejects incomplete windows. The [paired replay](proof/demand_replay.py) tests the new native selector with the actual geometrical fallbacks. The two measurements answer different questions.

## Receiver bounds

Any contributing depth lies on the segment from the projection apex to a sampled receiver ray at receiver depth. The filter only lowers the depth reference. Bound the other endpoint by the physical lamp radius used for lighting, 1.5 times the authored radius, expanded for up to 25 mm of receiver displacement, the maximum blocker search or PCF radius and three coarse texel pitches. Include a virtual apex outside the physical sphere. For a valid wide projector, also expand each of the four authored beam planes. The cube face alone would admit geometry well outside the projector image. The test uses absolute pre-cancellation magnitudes for additional numerical slack.

Apply this only to matching, current 512-interior tiles. A changing pose, unsupported projection, short projector distance, low resolution, missing data or independent diagnostic replay keeps the earlier path. An inverted authored frustum disables the beam test. The additional test does not use a camera-distance threshold, a brightness threshold or a frame budget. The viewer keeps its existing sparse allocation and any pre-existing fallback under memory pressure. The interior, guards and sample count are unchanged.

## Measurements and checks

The [paired GPU evidence](evidence/shadow-demand.json) covers all six captured poses of one avatar, 179 lamp observations, 261 faces and 76,800,000 depth texels on an RTX 5070 Ti with driver 621.47. Each row covers the corresponding family of views per pose in one layered batch, with 144 timing pairs per family.

| Family | Fewer triangles | GPU median before | GPU median after | Faster pairs |
| --- | ---: | ---: | ---: | ---: |
| Point | 29.27% | 0.6821 ms | 0.4829 ms | 130 |
| Wide projector | 57.22% | 0.4248 ms | 0.2029 ms | 143 |
| Narrow projector | 0% | 0.0141 ms | 0.0147 ms | 62 |

The gated version submitted **56,109,303 of 95,502,207 triangles**, saving 41.25%. Forty-six projector faces kept the old selection because the projector distance was below 1 cm. Warm native selection and emission across the views rose from 0.426 to 0.508 ms median. Narrow projectors showed no gain. The replay excludes live traversal, uploads, command joining, alpha textures and other avatars. The opaque two-sided draws use recorded geometry with the original skinning arithmetic. It cannot predict FPS for a full venue.

All 33,792 changed nearest depths were outside the expanded receiver region. The closest was 0.262 m beyond it. The check unprojects each changed texel in double precision and independently tests the physical sphere and projected beam. It also draws the omitted blocks separately and reconstructs every reference depth from retained and omitted layers. This distinguishes unchanged receiver support from bitwise equality of the entire map. The [native fixture](proof/shadow_demand_test.cpp) retained 861,696 reachable witnesses, including high-altitude and displaced-apex cases.

- The six-face decision matched the previous draw test in all 262,144 occupancy, pending and layer combinations. Synthetic motion tests suppressed 199 of 200 stationary updates in each eligible category while preserving movement, edits and mixed notifications.
- The previous point, projector, off-axis and skinning controls were regenerated for the generic range selector. All original point and skinned depth hashes matched. The separate world-position skin cache changed 38,386 depths and ran slower. It stays out of the viewer.
- The original floor and lighting regressions passed. The composite receiver fixture matched all 20,224 fallback pixels exactly. Its 32,768 selected pixels stayed within 0.000718 absolute RGB error. In the caster fixture, ten texels differed by one vote across 224,430 receiver rays. The sparse fixture checked 66,289,664 depth and tint pairs plus 5,600 filtered samples. The avatar fixture covered 192 frames. The native body fixture matched six recorded poses in three root configurations.
- Cold and warm starts used one isolated blank profile and stopped at login. Both enabled the 512 interior, eight-sample, four-read path, 258 cache files and zero shader binary load failures. The 255 protected files and separate composite fragment were byte-identical to the previous staged build.

## In-world gate failed on 19 December

**The [live profile](evidence/demand-session.json) failed the 25 FPS minimum.** The log before attachment contains consecutive 64-display intervals averaging 433.69 and 320.62 ms, or 2.31 and 3.12 FPS. In the first interval the ground pass published 114 times, with 3,976 of 4,092 point checks failing on a pending face with no avatar. In the next interval the ground test failed on all 64 displays, with zero composite posing. The detailed path still submitted 182.50 million rigged triangles per update in that block.

Tracy captured 65.1 seconds starting at 05:37:17 UTC. The 255 completed Fast Timer frames averaged 252.21 ms, or 3.96 FPS. The fastest was 183.10 ms and p95 was 349.82 ms. The GPU join kept 255 of 256 display windows and rejected one incomplete frame. GPU frames averaged 252.45 ms.

| Measured GPU interval | Mean per matched display |
|---|---:|
| Current-pose local shadow draws | 93.02 ms |
| Fixed local shadow draws | 63.35 ms |
| Other shadow draws | 23.23 ms |
| Remaining elapsed time | 72.85 ms |

The moving passes included 66.14 ms in rigged simple geometry and 15.05 ms in rigged alpha materials. Fixed passes included 44.16 ms in nonrigged simple geometry. These are nested timings. The 96.08 ms outside the two local draw groups includes other work and submission gaps. Subtracting these intervals does not predict the result of disabling shadows. The entire frame needs attention to reach 40 ms.

Three full 64-update blocks within the capture provide separate counters. The detailed path rejected 59.71% of input rigged triangles and still submitted 123.20 million per update. Of 24,022 fixed draws, 21,315 had movement as their first dirty source. At least 16,421 were movement-attributed, repeated from the previous update and required before the new pose. The existing journal found 3,277 stationary candidates. The new ordinary-bridge test suppressed zero of 140 candidates. A combined special-object check rejected 581 snapshots. The counters cannot identify the responsible object or which individual condition failed.

The composite path performed zero pose calls and zero raster draws throughout the matched trace. All 192 logged displays missed floor support. The five-point detector needs four eligible static hits agreeing within 6 mm. Its current counters cannot distinguish missing, excluded and uneven geometry. The simplified floor pass is downstream of detailed shadow submission. Even when it publishes, the viewer has already paid for the detailed maps. This limits the value of improving the detector alone.

The next design must establish which receivers require detailed depths **before** dispatching geometry. Preserve whole-avatar self-shadowing and uncertain receivers, then measure whether simplified geometry can replace repeated submissions elsewhere. Associate dirty sources with the actual fixed pages they touch and separate the floor and movement rejection reasons. Retain the protected shader hashes, 512 interiors and four-read smoothing. This capture establishes performance failure. It does not establish visual acceptance or a controlled speedup over a different walk.

## Reproduction for developers

Use a staged M1 viewer with the previous qualified composite executable and matching symbols. The recorded room, Tracy profiles and offline GPU reader are private local fixtures. Build the [demand target](proof/demand.targets) using the same prebuilt dependencies as the composite viewer.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
$walk = 'reports/llrender/observations/20261218-183044-room'
foreach ($name in 'shadow_demand_test','shadow_ranges_test','motion_test') {
    g++ -std=c++20 -O3 -Wall -Wextra -Werror -I indra/newview "$p/$name.cpp" -o "$env:TEMP/$name.exe"
    if ($LASTEXITCODE) { throw $name }
    & "$env:TEMP/$name.exe"
    if ($LASTEXITCODE) { throw $name }
}
python -B "$p/composite_work.py" --test
python -B "$p/motion_walk.py" --test
python -B "$p/demand_replay.py" $walk
python -B "$p/demand_profile.py" --trace reports/llrender/observations/20261219-050158-composite-tracy/world.tracy
$props = (Resolve-Path "$p/demand.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/demand_startup.py" --prelogin --record
python -B "$p/demand_startup.py"
```

For a new local trace, use the same reader with `--trace` pointing to its file and `--against experiments/llrender/evidence/demand-profile.json`. A sibling `inside.log` beside `world.tracy` may contain complete counter blocks from the capture. The overall comparison is unpaired. The old trace and new trace cover different venue conditions.
