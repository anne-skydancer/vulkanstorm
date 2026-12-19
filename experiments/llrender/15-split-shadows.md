<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Static virtual shadows and moving avatar silhouettes

**19 December 2026 · OpenGL 4.6 experiment · codex/llrender-redesign**

Cache the room in light space. Cache each avatar's shadow **indices**, animate the referenced vertices with the current pose and combine depth before filtering. Keep the visible mesh and its lighting model intact. Use 512 × 512 useful samples with a 16-texel guard on each side. The two Slang modules run in a standalone GPU replay. The separate viewer build tests only stationary invalidation. It retains all protected viewer shaders and full avatar geometry.

## Why the 3.7 FPS viewer failed

The [direct launch log analysis](evidence/reuse-session.json) covers ten complete 64-update blocks. The last three complete blocks ran from +107 to +160 seconds. The median of six FPS reports in that interval was 3.65. Of 192 updates, 188 had timestamps. Intervals include gaps while the CPU submits work. The CPU and GPU intervals overlap.

| Late interval | Per update |
| --- | ---: |
| Fixed calls | 263.38 |
| Moving calls | 529.12 |
| Rigged triangles before rejection | 294.59 million |
| Rigged triangles still submitted | 198.79 million |
| GPU interval for fixed work | 126.75 ms |
| GPU interval for moving work | 110.53 ms |
| Local shadows together | 237.28 ms |

At 25 FPS the **whole frame** has 40 ms. Removing either interval alone cannot reach that budget. Of 50,569 fixed draws, 45,498 repeated the same tile from the previous frame and 43,737 reported a movement notification as the first dirty source. These counters do not identify the individual prim. At least 38,666 draws satisfied both conditions. Of the fixed interval, 125.65 ms occurred while preparing the moving passes. The atlas hit 61 slabs and 8,427 face requests used the dense path. Presence of all requested faces does not establish uniform resolution under pressure.

## When the room should redraw

A light-face root stays valid across camera motion and changes in avatar pose. Rebuild when its fixed contents, projection, owner or backing change. Real movement damages both the old and new footprints. Opacity, texture, mesh or detail transitions are content changes. A page evicted from memory cannot be reused until repopulated. For an unchanged resident page, fixed geometry should rasterize once.

The viewer still schedules movement on a seat's parent while a sitter animates. The forced root update can enqueue a spatial bridge even at zero displacement. The in-group partition callback then reports an edit. The [motion journal](../../indra/newview/llshadowmotion.h) identifies this case by recording the originating call scopes. It preserves all existing scene and octree updates.

- Only the sparse path enables this experiment. Match the forced bridge update with an in-group partition notification and validate the [complete rigid seat](../../indra/newview/llshadowseatstate.h) at the next display boundary.
- The previous and current snapshots must agree byte for byte, including object identities, transforms, geometry, material inputs, membership and sitter identities. Ignore the sitter's animated pose. Require every reported extent to agree exactly. Independent edits, ambiguous events, extra partition changes, invalid snapshots and capacity failures remain dirty.
- Replay prior and pending extents on a coordinate shift. Unknown off-thread changes still dirty everything. The [journal tests](proof/motion_test.cpp) include equal-bounds rotation, a one-ULP excursion, bridge replacement, shifts, independent edits, a second partition event and saturation. A stationary control suppressed 199 of 200 frames.
- [StaticMotionV1](proof/motion_walk.py) counts examined, paired, validated, unchanged and stationary roots. It separately counts volumes intersecting suppressed events alone and those also hit by retained edits. These are potential invalidations. Only measured draw counts and intervals can establish actual savings. The original walk cannot tell how many of its notifications came from seats.

The [startup record](evidence/motion-startup.json) pins the staged `vulkanstorm-motion.exe`, prior executable, all 255 protected shader files, layouts, direct launch and cold and warm cache tests. These isolated runs stopped before login. No in-world speed or appearance claim follows.

## What survives motion

The [incremental replay](evidence/pose-damage.json) freezes 26 point faces and 15 wide-projector faces in world space. Restore fixed depth on the union of old and new projected damage, then redraw every current overlapping caster, including stationary casters revealed by a removal. The 72,800,256 D32F values matched a full redraw. Just 1.855% of the 32 × 32 pages needed restoration across the five transitions. All 4,269 matched index blocks changed. Another 36 left and 36 arrived. Temporal retention saved zero triangle submissions beyond the spatial test. Tighter spatial rejection cut 58.01 million submissions to 32.31 million. Drawing separate dirty rectangles brought the count back to 33.98 million. These poses are sparse samples. Consecutive live frames may have different reuse.

In a [second replay](evidence/skin-cache.json), transform feedback cached every posed vertex once. Relative to 0.676 ms median for ordinary GPU skinning, cached world positions took 0.779 ms and changed 38,386 depths, including 11 coverage changes. Caching weighted matrices preserved every depth bit and took 0.876 ms. Neither path earned integration on this GPU.

### Separate caster and receiver detail

[avatar_shadow.slang](proof/avatar_shadow.slang) projects a shadow-only index stream over current skinned positions. The [topology builder](proof/avatar_proxy.py) reduces each part independently, invalidating the cached index list on changes to its source streams. The millimetre parameter is an absolute simplifier error target for the first recovered shape of a part. Animation can exceed that target. Texture cutouts, hair, cloth, translucent sheets and independent body shapes still require separate qualification. The full-detail receiver never switches topology.

[Actual opaque skinning replay](evidence/split-skin.json), with the original viewer function bodies, native range selector, full-array clear and layered indirect batch. One linked avatar in six poses, 138 point faces, 86 lamp observations. Each pose has five warmups and 24 timed repetitions per method on an RTX 5070 Ti, driver 621.47.

| Shadow geometry | Mean active triangles | Submitted across all poses and lights | GPU median / p95 per pose | Lost / gained occupied texels |
| --- | ---: | ---: | ---: | ---: |
| Original | 513,572 | 50,933,245 | 0.692 / 1.010 ms | 0 / 0 |
| 1 mm target | 121,416 | 12,293,850 | 0.226 / 0.643 ms | 97 / 36 |
| 2 mm target | 100,497 | 10,196,345 | 0.197 / 0.507 ms | 159 / 88 |

Native spatial selection matched the dense rendering of **each** topology. The 1 mm topology changed 44,830 depths where both covered. The draw-command count barely moved, from 46,559 to 46,520. That matters for the live CPU cost. These measurements exclude simplification, uploads, CPU submission, materials, other avatars and receiver shading. Neither these timings nor a scaled triangle count predict viewer FPS.

## Filtering contract

[static_vsm.slang](proof/static_vsm.slang) tests the mapping from a virtual light face to a guarded physical root, plus owner, projection and fixed revisions. [split_shadow.slang](proof/split_shadow.slang) requires a composite published from that same fixed snapshot and the current caster-set and pose revision. A negative probe result requests repair. It cannot be used as visibility. The proof models whole guarded roots. The viewer's allocator and sparse backing remain separate.

1. For a changing face, restore the fixed depth, then rasterize current casters using reversed D32F and GREATER. The nearer blocker wins at each texel. Filter the resulting comparisons once. Two independently filtered half-shadows covering opposite halves of a footprint must give zero light. Multiplying their averages would leak 25%.
2. With a constant receiver depth, group the positive cubic B-spline weights in pairs on each axis. Four hardware bilinear shadow comparisons cover the 4 × 4 footprint. The [control](proof/split_filter.py) checks directly against 16 independent CPU comparisons. One fixed build survived 100 updates and removals, with all 59,187,200 values checked across both layers. All 14 invalid publication controls requested repair.
3. For a sloped plane, one comparison depth across the footprint can shadow the receiver itself. Reversed projected depth varies affinely in projected coordinates for a plane. Fetch four quadrants with four raw depth gathers and compute the receiver depth at each of the 16 centres. Exclude taps outside the depth interval and renormalize. The two outputs of this proof use the same taps for bilinear and cubic weights. The measured gather pass includes both results.
4. Keep comparison bias and geometry identical when comparing kernels. On the synthetic diagonal, visibility variation along the true edge fell from 75.0 to 36.0 percentage points with cubic filtering. The mean 10–90% transition widened from 0.93 to 1.46 texels. The half-visibility edge moved from 0.230 to 0.184 texels RMS error. Small hardware weight quantization reversals reached 0.044 percentage points. All measured curves crossed each tested threshold once.

## Check the shape on both sides of the comparison

### Recovered floor

[Reproduce](proof/split_floor.py) the [floor comparison](evidence/split-floor.json) at 1,024 × 640. Use all 5,221,386 in-range light and floor pixel pairs from three historical room views, 36 lamp observations. Each cube face is newly rendered. The floor is known, with a 1 mm vertical offset for all methods. Centre rays test blocker placement. A separate 64-ray disk estimates area visibility. The disk radius of 8.05 mm is a test parameter. Firestorm 7.2.5 does not define this extension.

| Filter | False shadows on empty floor | Centre classification error | Mean absolute visibility error near disk edges |
| --- | ---: | ---: | ---: |
| Shared depth, bilinear | 1,379,797 | 17.4670% | 19.82 pp |
| Shared depth, cubic | 1,385,455 | 17.5654% | 22.26 pp |
| Per-tap plane, bilinear | 0 | 0.4984% | 11.54 pp |
| Per-tap plane, cubic | 0 | 0.4604% | 14.47 pp |

The shared-depth controls deliberately use the same small offset. Their failure is a property of that experiment. The live viewer has other bias and filtering logic. These results cannot attribute a specific incident in-world.

The [plotter](proof/split_plot.py) chooses one lamp per view by its reference edge count. It then finds the densest 208 × 150 edge crop, identical across all four columns. The native output has one pixel per receiver sample. The 2× output repeats each source pixel in a 2 × 2 block. The plotter checks all 12 panels against the original visibility data. The stripes in view 1 come from comparing a sloping receiver with a common reference depth. View 2 shows the residual uneven contour on the bilinear diagonal at native size. The cubic result softens it but spreads small shadows. The disk reference remains sampled on the same screen grid.

### Full avatar

[Slang replay](proof/split_shadow.py) and [results](evidence/split-shadow.json). Each pose redraws the original mesh from six directions at 544 × 544, including a dedicated rear view. For each of 789,487 covered pixels, unproject the surface and fetch its actual primitive ID. Use the full triangle's normal to compute the depth change across light texels. Bias the parallel plane by half an axial texel plus one millimetre at the centre. This is a geometric test. It excludes normal maps, transmission, light power, BRDF, tone mapping and texture alpha. It does not measure continuous temporal stability.

There are 10,029,568 avatar-light comparisons, including 2,083,881 from the back. A separate 256 × 256 test grid spans four metres below the avatar and contributes 4,683,716 pairs. This synthetic ground isolates the avatar silhouette. Scenery does not hide any of its errors. In 57 near-grazing avatar queries the projected plane had no complete usable kernel. Those used the common-depth result for every candidate including the full control. No ground query needed that fallback.

The table reports the share of pairs where visibility changes by more than ten percentage points against the full mesh with the **same per-tap cubic kernel**. The ground denominator here includes only samples where at least one result is below 99% visibility. Thousands of fully lit ground pixels would otherwise dilute the error.

| Reduction | Whole avatar | Back | Shadowed ground | Avatar differences above 50 pp |
| --- | ---: | ---: | ---: | ---: |
| 1 mm | 0.483% | 0.589% | 0.327% | 282 |
| 2 mm | 0.975% | 1.048% | 0.533% | 880 |
| 4 mm | 1.877% | 2.027% | 1.030% | 2,133 |
| 50k triangle goal | 7.533% | 6.755% | 10.711% | 66,134 |
| 20k triangle goal | 13.136% | 12.309% | 17.840% | 185,144 |

The topology-preserving reducer may exceed its goal. The two count-only configurations actually averaged 85,253 and 61,997 triangles. The 1 mm candidate's full-avatar mean absolute difference was 0.141 percentage points and the rear mean was 0.172. It produced 63 rear differences above 50 pp and zero on the ground. At matched 1 mm geometry the per-tap bilinear method yielded 10,243 large avatar differences and 168 on the ground. It had fewer moderate differences. Cubic spreads the changes while reducing many of the largest peaks. Neither comparison proves that the underlying lighting is physically correct.

The receiver probe reported 0.0300 ms per million bilinear queries, 0.0305 ms per million paired cubic queries and 0.0352 ms per million raw-gather queries producing both corrected outputs. These are elapsed times normalized from repeated rear-view vertex probes with cached SSBO streams. They exclude preparing geometric planes and real fragment shading. They cannot establish production filter cost.

### Decision

Carry the **1 mm shadow topology and receiver-plane comparison** forward. This is the least aggressive reduced geometry tested here and already removes 75.86% of submitted triangles in the skinned trial. The 2 mm target saved another 0.028 ms median while more than doubling the fraction of avatar differences over ten points. Keep both filter kernels available in the experiment. Cubic is attractive for suppressing steps and large proxy differences. Bilinear follows this small disk more closely. Avoid swapping kernels based on camera distance.

Keep the Slang replay outside the viewer until the reduced index path preserves part boundaries, alpha masks, pose ownership and buffer lifetime on real draws. Measure reuse of batched submissions and fixed invalidations separately. Preserve the full-mesh path on missing or invalid topology. The tests do not license a light cap, an old pose, a lower grid resolution, an unshadowed fallback or a change to the protected shaders.

## Sources and application

- [GPU Gems, chapter 11](https://developer.nvidia.com/gpugems/gpugems/part-ii-lighting-and-shadows/chapter-11-shadow-map-antialiasing) motivates filtering visibility comparisons. [Chapter 12](https://developer.nvidia.com/gpugems/gpugems/part-ii-lighting-and-shadows/chapter-12-omnidirectional-shadow-mapping) covers the multiple projections needed by point lamps.
- [Sigg and Hadwiger, GPU Gems 2, chapter 20](https://developer.nvidia.com/gpugems/gpugems2/part-iii-high-quality-rendering/chapter-20-fast-third-order-texture-filtering) gives the positive B-spline pair factorization. The shadow-specific adaptation and slope controls above test its limits. [GLSL textureGather](https://docs.gl/sl4/textureGather) defines the four-texel order used by the corrected implementation.
- [GPU Gems 2, chapter 6](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-6-hardware-occlusion-queries-made-useful) motivates keeping visibility scheduling independent of synchronous query waits. [GPU Gems 3, chapter 2](https://developer.nvidia.com/gpugems/gpugems3/part-i-geometry/chapter-2-animated-crowd-rendering) discusses crowd batching, skinning and level of detail. The replay retains live joint inputs because creator attachments and poses vary.
- The available third-edition *Real-Time Rendering* excerpts on [spatial indexing](https://www.oreilly.com/library/view/real-time-rendering-third/9781439865293/chapter-144.html) and [hierarchical culling](https://www.oreilly.com/library/view/real-time-rendering-third/9781439865293/chapter-145.html) informed the separation of shadow influence from scene ownership. Only excerpts were available.
- [Bittner et al.](https://www.cg.tuwien.ac.at/research/publications/2011/bittner-2011-scc/) and [Olsson et al., §4.1](https://www.cse.chalmers.se/~uffe/ClusteredWithShadows.pdf#page=3) describe shadow caster and receiver overlap tests. [Epic's virtual shadow map caching notes](https://dev.epicgames.com/documentation/unreal-engine/virtual-shadow-maps-in-unreal-engine?application_version=5.9) cover deformation and invalidation. The measured spatial and temporal results here come from the local replay.

## Reproduction

The commands below are for reproducibility. No in-world step is needed. The local room packet series, previously generated disk masks, compiled viewer, meshoptimizer package and earlier reference receipts are private inputs. The GPU tests use Slang to GLSL 460 and validate SPIR-V separately. The split path issues raster and vertex-probe draws without dispatching compute.

```powershell
$p = 'experiments/llrender/proof'
$room = 'reports/llrender/observations/20261218-183044-room'
$run = 'reports/llrender/observations/20261219-025930-reuse'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
$env:MPLCONFIGDIR = "$env:TEMP/mpl"
python -B "$p/reuse_session.py" "$run/Vulkanstorm.log"
python -B "$p/pose_damage.py" $room
python -B "$p/skin_cache.py" $room
python -B "$p/split_shadow.py" $room
python -B "$p/split_skin.py" $room
python -B "$p/split_floor.py" $room --private "$run/split-floor"
python -B "$p/split_plot.py" "$run/split-floor"
g++.exe -std=c++20 -Wall -Wextra -Werror -O2 -Iindra/newview "$p/motion_test.cpp" -o "$env:TEMP/motion_test.exe"
& "$env:TEMP/motion_test.exe"
python -B "$p/motion_walk.py" --test
python -B "$p/motion_check.py"
```
