<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 21 · Projector depth, grazing receivers and attachment stability

Launch **`vulkanstorm-grid.exe`** directly in the staged RelWithDebInfo directory. Keep its filename. The prior **`vulkanstorm-proxy.exe`** remains available there as the measured control. The [startup receipt](evidence/grid-startup.json) pins both executables, the integrated shader source and the protected assets. The experimental lamp path requires Stochastic shadows and projector detail. The ordinary cold and warm starts activated all three programs. The separate Legacy start bypassed the private programs. All three reached login and exited cleanly with isolated profiles. The new executable still needs a live comparison.

## What the previous viewer showed

The earlier [proxy viewer](20-proxy-lamps.md) ran in a crowded venue on 19 December. The 84.97 s window recording has 1,269 variable-rate pictures. The camera followed the wearer at the start through about +13.9 s and returned around +81.5 s. Review included the head, shoulders, back, arms, dress, legs and feet when in frame. The free-camera interval shows the room and distant avatars. The largest broad sweeps over the back are around +1.1–1.8 s and +4.3–5.3 s. A smooth white highlight on the dress after camera return changes to fine sparkle around +84 s. Neither a change in illumination nor texture detail alone proves a shadow failure. There is no per-pixel light ID or paired reference for this walk.

Dark diagonal bands crossed the wood and gold trim beside the tree near +39 s. A second panel beside a statue showed repeating triangular marks near +53 s. The recording establishes the pattern. It cannot distinguish an authored occluder, the projected image, depth errors or a contribution from another pass. Recordings, names, chat, logs, traces and private geometry stay local.

## Two independent depth failures

The [wall experiment](proof/projector_wall.py) runs the full local-light receiver on a 4 × 2 m wall without obstacles. Both the shared and original private programs read the same physical D32F atlas. An empty moving layer reproduced the shared receiver bit for bit. Each case checks all 32,768 pixels. The [GPU results](evidence/projector-wall.json) report both the number below half visibility and mean lost light.

| Incidence and grid rotation | Stored → sampled width | Earlier pixels below half | Corrected native grid |
|---|---|---:|---:|
| 45°, 0° | 64 → 256 | 8,248 | 0 |
| 65°, 0° | 64 → 256 | 9,722 | 0 |
| 65°, 30° | 64 → 256 | 8,469 | 0 |
| 85°, 30° | 64 → 64 | 4,843 | 0 |
| 85°, 30° | 256 → 256 | 85 | 0 |

A 64-wide guarded tile contains 32 interior texels. Enlarging it to a 224-texel interior repeated each old sample over seven new rays per axis. The new [allocation rule](../../indra/newview/llprojectorgrid.h) preserves the entire producer footprint including the guard and matching transmission. A later draw may increase detail. The lookups and dirty volume follow the actual grid. A shrink that discards the producer requires repair before use. A failed side withholds the projector shadow as a unit until repair succeeds. The existing point cube rule stays in force. The `under` counter measures available receiver detail at the start of scheduling. Extra allocation cost still uses storage dimensions.

Even a fresh grid lost light near grazing incidence. The old opaque lookup attenuated the receiver slope while texel depths diverged rapidly across a sloping plane. At 85° the 512-interior control lost 18.65% on average. A [Slang module](shaders/receiver_plane.slang) now keeps the lit-side plane estimate until near tangency, bounding extrapolation by the sample radius and bilinear footprint. Only the private opaque local comparison uses it, including point cubes, wide projectors and narrow projectors. Tint keeps the original gradient. No shared GLSL asset changes. The test deliberately reintroduces the bad resize and still fails with the new receiver alone. Correctness requires both changes.

All six cube bases and a perspective projector passed four angles with a clear wall and a solid sheet 10 cm closer along its normal. A half-plane test checked both sides away from the penumbra. Separate controls covered contact, transmission and the combined moving and fixed layers. These tests do not establish precision on discontinuities, every seam, thin near-contact blockers or the exact room materials. The 24-texel slope cap and 0.045 cosine transition are bounded experimental choices.

## The wearer's caster

The fitted wearer changed from 42,803 triangles per update in early blocks to 36,050 in the distant view. The camera-selected mesh was also selecting the fitted topology. The [fit cache](../../indra/newview/llproxyfit.h) now retains a reduced set of immutable bind positions and influences, promotes a better available fit and applies the current pose or rigid transform every display. The camera cannot downgrade an established fit merely by backing away. Alpha eligibility, attachment identity and live bindings still matter. Editable local meshes follow the current source. No full creator draw or older pose is substituted.

[Native tests](proof/proxy_fit_test.cpp) include 120 LOD swaps, delayed promotion, independent copies, malformed inputs and capacity. The existing 24 MiB vector budget, 49,152 emitted attachment triangles and cold-work limits still apply. The classic body and distant crowd remain separate approximations. A skipped attachment can leave a silhouette incomplete.

## Cost of the previous executable

The [Tracy reader](proof/proxy_profile.py) and [aggregate](evidence/proxy-profile.json) use complete scopes. The independent 75 s trace contains 1,167 completed Fast Timer frames averaging 64.12 ms (15.60 FPS), median 57.03 ms and p95 114.39 ms. Only 106 met 40 ms. The first ten seconds by frame start averaged 82.13 ms (12.18 FPS). All 122 exceeded 40 ms. The prior detailed walk averaged 3.96 FPS on a different route and workload. No isolated speedup or frame rate for the new build follows from that comparison.

The grid candidate has additional on-demand CPU scopes for wearer and crowd geometry, range bounds, geometry upload, state save and restore, and each face submission. Geometry includes attachment traversal, fitting and posing. Bounds follow each successful emission. The lamp remainder includes culling and publication. Keep the existing parent and GPU zones for cross-build analysis. The old trace has no child observations for this split. [Chapter 22](22-renderer.md) reports isolated pose and batch experiments.

| Disjoint GPU time across 1,168 matched displays | Mean ms |
|---|---:|
| Fixed local shadows | 10.04 |
| Detailed local moving shadows | 0.00 |
| Other shadow draws | 15.53 |
| Proxy depth and coverage | 3.37 |
| Deferred lighting excluding proxy raster | 19.97 |
| Deferred geometry | 5.46 |
| Remaining intervals | 9.84 |

There were 31,144 fixed local draws and 4,525 other shadow draws, 26.66 and 3.87 per display. Of the fixed GPU time, simple draws account for 7.24 ms and alpha 2.67 ms. The corresponding other-shadow costs were 7.68 and 6.08 ms. Post-deferred geometry averaged 7.30 ms inclusive and probe updates 3.24 ms inclusive. A probe can contain world passes. Never add nested totals to the table.

Fixed CPU scopes averaged 8.96 ms, other shadow scopes 6.83 ms and pose plus upload 9.20 ms. The 7.42 ms proxy submission spans three parents. Of the 16.84 ms in local lights, 4.24 ms was proxy submission. Projectors and fullscreen lights contain the other 2.18 and 1.00 ms respectively. Elapsed CPU can include driver waits and overlaps GPU execution. Removing all 10.04 ms of fixed-local GPU work in isolation would leave 54.16 ms, about 18.5 FPS. This arithmetic illustrates scale. The actual change depends on submission stalls and overlapping work.

Seventeen full 64-update log blocks inside the trace contained 28,868 fixed calls. Wide projectors accounted for 28,121, lamp changes for 26,669 and 27,372 repeated a tile drawn in the preceding display. These classifications overlap. No old rigged-range submissions, stale proxy publications, incomplete point cubes or missing requested pages were reported. The own caster appeared in every block. The counters cover scheduling and submission, with no visibility guarantee for a particular receiver.

The [independent motion replay](proof/lamp_motion.py) finds 1,628 stationary wide-projector pairs and 40 origin changes in the first [older census series](evidence/lamp-motion.json). Five five-face lamps moved per interval for eight intervals. In the second series the count varied. A room with stationary furniture still needs updated light-space depth for moving emitters. Reuse unchanged fixed pages, intersect the union of all consuming views before scheduling moving lights and preserve full groups on first use. Neither suppressing pose updates nor postponing one side is safe. The old poses and latest trace cannot be joined by lamp ID.

## Reproduction on the development machine

Use the staged Autobuild tree from [chapter 20](20-proxy-lamps.md), including the previous controls, local Slang and MSVC toolchain. The viewer itself needs no script.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (New-Item -ItemType Directory -Force .fixture-tmp/m01).FullName
python -B "$p/proxy_build.py"
python -B "$p/grid_build.py"
python -B "$p/projector_wall.py"
python -B "$p/proxy_admission.py" --test
python -B "$p/proxy_profile.py" --test
& "$p/proxy_fit_test.cmd"
g++ -std=c++20 -O2 -Wall -Wextra -Werror "$p/projector_grid_test.cpp" -o "$env:TEMP/projector_grid_test.exe"
& "$env:TEMP/projector_grid_test.exe"
$props = (Resolve-Path "$p/grid.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/grid_startup.py" --prelogin --record
```

For another trace, supply the directory of exports described in the Tracy reader. The motion replay takes the two private room packet directories as positional arguments. Use `grid_startup.py` without arguments to verify an existing receipt. Live verification needs one ordinary crowded-room visit after loading, without a prescribed route. Record shadow continuity on the entire moving wearer and room, contact, light cones, fixed-group repairs and complete frame pacing.
