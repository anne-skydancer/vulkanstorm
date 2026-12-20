<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 66 · Recovering detail before temporal accumulation

[Stair paintings and hair](64-glass-hair.md) · [Opacity atomics](63-opacity-atomics.md) · [GPU comparison](proof/prefix_history.py) · [Slang](shaders/prefix_history.slang) · [Measurements](evidence/prefix-history.json)

**Use the colour information in the eight samples before deciding how much history to keep.** On a synthetic blended painting behind a pane, the current viewer filter retained 32% of high-contrast detail during a half-pixel pan. The experiment retained 99.93%. The hair test benefited from a separate correction which requires no new render target. These results warrant a viewer experiment after checking material coverage and GPU cost. This study changes no viewer files or fixed shaders.

## Fully observed layers

Stochastic depth selects the first layer whose mask includes a sample. The accumulation pass then shades every layer through that depth, summing premultiplied RGB and alpha. With complete coverage and consistently ordered surfaces, the different sums are prefixes of the same sequence of layers. For example, a glass pane in front of a painting can produce the pane alone and the pane plus the painting. Subtracting the two recovers the painting's own premultiplied colour and alpha.

The program orders the distinct sums by accumulated alpha, takes successive differences and composites those differences front to back. If it sees a prefix for every contributing layer, it supplies the reconstructed RGB with the measured total opacity and zero grain. The existing resolve selects the current pixel without temporal blur or spatial denoising. The sorted reference is used only for evaluation.

A missing middle layer can escape a check on transmission alone, especially when an opaque blended surface behind it drives transmission to zero. The test therefore combines a coverage record and a check of the implied transmission against each lane.

* In the opacity draw a single R32UI image holds three eight-bit sample masks per pixel. Each known sheet has a slot. Adjacent triangles of one sheet can complete its coverage. Early depth testing excludes hidden layers. A hit on an already covered lane in that slot, an unassigned layer, or an incomplete mask vetoes reconstruction. The CPU assigns the slots to the first three distinct test layers. Production use requires an unambiguous sheet assignment, with collisions and unknowns routed to the existing estimator. A hash of a draw ID cannot prove identity.
* Only two or three fully covered sheets qualify. There must be exactly as many distinct cumulative values as sheets. Reject non-finite or saturated samples, negative increments, opacity increments below 0.02 or above 1.002, and transmission discrepancies at or above 0.002. These tolerances are experimental. The arithmetic assumes constant shading within each primitive's covered samples and a common front-to-back order. A production path needs to veto unproven order, intersecting sheets, incompatible blend modes, partial opaque depth and changes to rank or sample shading.
* The auxiliary image costs 4 bytes per pixel, 7.91 MiB at 1080p or 31.64 MiB at 4K. It is cleared before reuse, written with atomic OR during opacity, and made visible to the measurement draw with image and texture barriers. There is no fragment list or compute dispatch. The proof revisits the eight samples during measurement. Check register pressure, bandwidth and contention before treating this as a performance improvement.

The initial variant counted fragment invocations and rejected any partial triangle. It left a noisy diagonal along the seam of a continuous quad. For a subtle pattern under one pane the moving 99th-percentile step error went from 0.01251 in the current path to 0.01996 with this counter. Combining adjacent triangles' masks brought that down to **0.00056**. The aggregate retains the failed control as `unslotted`.

## Painting results

The [Chapter 64 fixture](proof/glass_painting.py) provides three-pixel stripes on the blended drawing path. The table gives gain relative to sorted eight-sample RGBA32F at the same camera pose. Negative gain means the remaining pattern is weakly anticorrelated with the original. The final column is the share of observations during motion meeting every reconstruction condition.

| Pattern | Moving, current → candidate | Stopped, current → candidate | Reconstructed |
|---|---:|---:|---:|
| One pane, strong | 31.99% → 99.93% | 98.90% → 99.97% | 99.88% |
| One pane, subtle | 1.13% → 99.85% | 83.04% → 99.93% | 99.79% |
| Two panes, strong | 31.73% → 95.57% | 98.01% → 100.04% | 84.35% |
| Two panes, subtle | −2.64% → 91.53% | 57.31% → 95.54% | 84.49% |
| Two panes, subtle, painting opacity 0.98 | −2.59% → 90.72% | 55.20% → 94.65% | 84.49% |

The one-pane strong pattern retained 99.96% on the first frame after stopping, compared with 40.2% previously. Complete observations had peak channel error below 0.00072 on the four opacity-1 moving tests. Missing prefixes still produce outliers. With two panes the strong moving pattern's 99th-percentile step error fell from 0.14865 to 0.06568, still much larger than the one-pane result. The actual venue material and its drawing path remain unidentified.

## Hair and partial coverage

The dense ten-layer strip test cannot rely on fully observed stacks. Instead it uses the discrepancy between the additive alpha estimate and the opacity measured independently in the transmission pass. For each pixel let `A` and `C` be the means of additive alpha and premultiplied RGB, and `T` the measured total opacity. The normal estimate is `C T/A`. The candidate estimates how much colour changes with alpha in the eight lanes, then corrects the observed mean by that slope times `T − A`.

~~~text
slope = sum((C_i − C) (A_i − A)) / sum((A_i − A)^2)
estimate = C + slope (T − A)
~~~

The change from the normal estimate is limited to one measured grain per channel. The shader converts back to the original accumulation units for the existing history and alpha correction. It skips small denominators, uniform transmission and invalid data. This regression uses the same eight samples to estimate the slope and the correction. It can be biased. It cannot infer an unseen surface.

The existing R8 mask stores 0.25 for an adjusted pixel and 0.5 for a reconstructed stack. Empty and unmodified mask values remain 0 and 1. For this class only, a fractional reprojection increases the minimum current-frame weight from 1/8 towards 1/3 as the largest distance to an integer pixel grows from 0.02 to 0.30 pixels. Integral translations and stationary pixels keep the existing weight. The test compiles this change in memory in the viewer resolve. It retains the existing alpha and parallax tests, history clamp, half-float storage and spatial filtering.

The following measurements use linear RGB error against sorted rendering. Step RMS measures frame-to-frame changes **in that error**, so moving the reference itself is not counted as noise.

| Translation per frame, px | RGB RMSE, current → candidate | Step RMS, current → candidate |
|---|---:|---:|
| 0.05 | 0.01229 → 0.01132 | 0.00866 → 0.00755 |
| 0.25 | 0.01741 → 0.01406 | 0.01800 → 0.01570 |
| 0.50 | 0.01871 → 0.01488 | 0.02280 → 0.01877 |
| 1.00 | 0.00547 → 0.00503 | 0.00770 → 0.00683 |
| 1.30, 0.70 | 0.01698 → 0.01391 | 0.02482 → 0.02002 |
| 0.50 without reprojection | 0.02960 → 0.02960 | 0.03266 → 0.03266 |
| Stopped after 0.50 | 0.00557 → 0.00556 | 0.00290 → 0.00290 |

At half a pixel per frame, the partial correction with unchanged temporal weights gave 0.01696 RMSE and 0.02016 step RMS. Adding the adaptive weight reduced both again. The `partial` program reached the same rounded result with no coverage image or atomics. It leaves the full-coverage painting unchanged. Without reprojection the hair error remains nearly twice the tracked result. [Previous poses and layer validation](57-surface-motion.md) remain necessary.

### Stress test with a bright lock of hair

A synthetic warm highlight with RGB multiplier (3, 2.4, 1.8) among nine dark layers tested the second, third and fourth depth positions separately. Moving step RMS fell from 0.05543 to 0.04230, from 0.05234 to 0.05072 and from 0.02573 to 0.02485 respectively. These coloured strips test the risk suggested by the [recording](64-glass-hair.md). They cannot identify Jane's material, animation or shader state.

Keeping the partial correction active after stopping caused a **23% increase in stationary RMSE** for the third position, from 0.01136 to 0.01402. The `persistent` control retains this failure. The chosen variant requires valid history and a known displacement of at least 1/64 pixel on an axis. Once stopped it returns to the ordinary estimator for partial coverage. This brought stationary RMSE back to 0.01136. Across all three positions the final step RMS remained within 0.2% of the current path. The correction does not solve grain at rest.

The fixture knows the common camera translation, so the two variants can be selected once for the frame. Real scenes require this decision per pixel with validated previous transforms, material identity and disocclusion handling. Camera motion alone cannot describe Jane's moving hair, multiple independent layers or skinned attachments.

## Checks and boundaries

* The new Slang fragment entries compile to GLSL 460 and SPIR-V, pass glslang and spirv-val validation, and run in OpenGL on an RTX 5070 Ti with NVIDIA 621.47. The baseline uses the existing M5 Slang measurement, the viewer's stochastic sampling, current history and composite. The sorted reference uses identical geometry, material values, sample positions and camera translation.
* All six submission orders of the three-layer painting test reconstructed 3,415 of 4,096 pixels on the checked frame. Peak channel error on these pixels stayed below 0.00059. The other pixels retained the stochastic path. A single layer, a fully hidden tail, coincident surfaces, a weak layer, invalid RGB and a ten-layer stack matched the baseline in the single-frame checks. Missing assignments, repeated sheet hits and overlapping slot assignments each vetoed reconstruction in all 4,096 pixels.
* All 2,048 newly uncovered pixels wrote the current measurement without history. Abrupt opacity change, history reset and empty pixels after hair each did the same across all 4,096 pixels. These checks cover known changes. They do not prove disocclusion safety when a new surface has exactly the same opacity and depth.
* The ten full textured panes received neither correction. Their moving RMSE remained 0.01142. Dense, uniformly covered stacks, stationary glints, partial opaque depth, true skinned motion, varying surface order, emissive materials and production timing need separate qualification. The existing [opacity motion trials](63-opacity-atomics.md) measure a different atomic workload.
* For live evaluation, first count eligible known sheets and actual history rejection at the viewer's opacity draw. Compare active coverage, colour, ghosting, residual grain and whole-pass GPU time on an identical replay. Keep the existing path whenever sheet identity, layer order or motion cannot be established.

## Reproduction

Run `python -B experiments/llrender/proof/prefix_history.py` from the repository root with Windows, NumPy, the existing Slang and Vulkan SDK tools, and eight-sample OpenGL. The test reuses the [pan harness](../../scripts/perf/test_alpha_stochastic.py) and builds variants in memory. `--record` updates the measurements and source hashes. Each sequence holds 24 frames, translates for 12 and holds another 32. The reported windows use the last 8, 4 and 8 frames in each period. The image is 128 × 32. Interior crops match Chapter 64 for the paintings and use columns 22–105 and rows 3–28 for hair and textured glass. No viewer sessions, scene data, credentials or new dependencies are required.
