<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 51 · Motion at cloud edges and noise inside glass

[Design index](README.md) · [Measured recordings](evidence/stochastic-motion.json) · [Cloud edge GPU test](evidence/cloud-edge.json) · [Transparent edge GPU test](evidence/alpha-history-edge.json)

**Two independent failures reproduce on the GPU.** The volumetric cloud trace can expose bright sky at the edge of a solid object. The transparent history filter can reject all previous samples because an adjacent pixel contains empty sky. Neither requires a moving avatar. The recordings also show a separate noise problem **inside** a glass panel during a hold. Its cause requires a different test.

This audit covers `codex/llrender-redesign` at `95ee91a4720` on 20 December 2026. The test scripts read the resident shader sources directly and record their hashes. No viewer code or shipping shader changed for these tests. The observed effects extend beyond Firestorm 7.2.5. Use a constant-field reference for clouds, analytic compositing for known layers, and a matched sorted-alpha control for the viewer.

## What changed and what the clips establish

* Development merge `1c8f693ff7f` (PR #687) is absent from this branch. The candidate **does** contain the older `47d7ef22994` optimization. Compare it with its parent `1fd275f675a`. The current branch retains the temporal composite's half-precision opacity reuse, the extra 0.004 cutoff in rigged depth restoration, the cached nine smoothing taps, the early sky return and the glare shortcut. #687 deliberately left out the first two changes, treated custom blends separately, and also changed the sun test. Importing the complete development shader set would also replace the resident two-sided depth gradients for curved hair introduced in `b7b356f53f0`.
* The live cloud trace and reconstruction gates predate that optimization. See `06f605fc5ec` and `58ab5c6a2a3`. Both affected transparency resolve shaders also predate it. M5 replaces the **measurement** draw only. The [Slang measurement](shaders/alpha_measure.slang#L46) and original GLSL matched [90,848 controlled pixels](33-alpha-measure.md#evidence). Both hand the same depth convention to the unchanged temporal filter. Agreement with the previous renderer preserves its defects too.
* In [000722 and 000926](34-frame-stalls.md), the switch was between virtual and Legacy **shadows**. Both used eight-sample stochastic transparency. The candle and paving difference cannot identify an alpha regression. The 083612 shadow pulse also needs shadow-space analysis. Preserve the slow change of sunlight from cloud cover when measuring local brightness.
* The [glass recording analysis](proof/stochastic_motion.py) measures native decoded luma, including repeated frames. At 094258 +25.000–27.900 s both reference features stayed at the same integer position over 88 frames. The upper strip's mean stayed between 127.539 and 127.962. Median RMS change in high-frequency detail was **7.656, 3.079, 3.228 and 2.440** luma levels across four interior areas. In each, 56 of 87 frame pairs exceeded one level. The above-panel and opaque-step controls measured 0.408 and 0.000. This is visible temporal variation during a hold. H.264, subpixel motion, lighting and the layers behind the panel remain confounds.
* In 093634 the measured diagonal edge moved 21.425 px during the pan and 0.018 px in the hold. Its median 10–90% width was 1.210 and 1.233 px respectively. That edge showed no large motion-only width loss in those intervals. Neither clip provides the matched overcast sky control needed to attribute a specific filmed silhouette.

## 1. A skipped cloud ray turns into clear sky

The [cloud pass](../../indra/newview/pipeline.cpp#L11422) runs before the transparent and water passes. It uses [its own frame counter and history](../../indra/newview/llvolumetricclouds.cpp#L794). The final cloud draw tests the far plane against opaque depth. The stochastic alpha and shadow histories are separate.

[Live tracing](../../indra/newview/app_settings/shaders/class1/deferred/cloudsVolTraceF.glsl#L86) updates one of four half-resolution pixels per checker tile per display. It tests a 4 × 4 full-resolution area around the **chosen** half pixel. A miss writes zero radiance, unit transmission and 45 km distance. [Reconstruction](../../indra/newview/app_settings/shaders/class1/deferred/cloudsVolReconF.glsl#L54) tests a different area around each destination. It still uses the shared ray as current data, includes skipped rays in the 3 × 3 clamp and reprojects history without a per-texel validity test. At a previously occluded pixel, history may itself contain clear sky. A fresh pixel takes only 25% of its new value when history passes. [Bilinear compositing](../../indra/newview/app_settings/shaders/class1/deferred/cloudsVolCompositeF.glsl#L20) spreads the error onto exposed sky.

For an edge at x=24 with sky to the right, the first sky pixel reads half pixels 11 and 12. Half pixel 11 needs sky at full columns 21–24. When the checker chooses half pixel 10 for the same trace tile it inspects columns 19–22. The ray is skipped even though half pixel 11 contributes to visible sky. At startup the 25% contribution of that skipped sample predicts an excess of 0.25 × (1 − 0.375) = **0.15625**. The GPU measured exactly this error.

[The proof](proof/cloud_edge.py) runs the three viewer GLSL entry points, substituting a constant march result for atmospheric integration. Radiance 0.25 and transmission 0.125 over unit sky give 0.375 everywhere visible. The test uses D24, the live half-float targets, a 64 × 32 image, and a 1 px/display reveal. The synthetic camera moves 0.0625 m per display. The harness applies the final far-plane test and blend equation on the CPU. There is no alpha geometry, shadowing, changing weather, tone mapping or final AA. Counts are erroneous exposed sky pixel-frames, across 32 straight-edge frames or 128 sloped-edge frames covering all four checker phases.

| Depth input varied | Cold peak | Straight count | Straight peak | Sloped count | Sloped peak |
| --- | ---: | ---: | ---: | ---: | ---: |
| Current | 0.15625 | 3,456 | 0.58594 | 15,763 | 0.625 |
| Supply sky to reconstruction only | 0.15625 | 3,456 | 0.58594 | 15,763 | 0.625 |
| Supply sky to trace only | 0 | 0 | 0 | 0 | 0 |
| Expand trace sky mask by 2 px | 0 | 768 | 0.46875 | 5,397 | 0.625 |
| Expand trace sky mask by 6 px | 0 | 0 | 0 | 0 | 0 |

The original chain failed all 32 straight-edge motion frames. Peak error remained 0.05835 after 32 parked frames. The two-pixel treatment repairs this cold start but still admits invalid neighbours to the clamp. The six-pixel treatment is an input control, with no production timing claim.

**Candidate repair.** Compute sky demand for the union of each tile's four destinations, covering full pixels 4c−1 through 4c+4 on each axis for trace coordinate c. Include one surrounding trace tile for the 3 × 3 clamp, extending the union to 4c−5 through 4c+8. A reduced occupancy texture and coarse dilation can represent this conservatively. Avoid a 16 × 16 full-depth scan per ray. Alternatively store and filter explicit validity for trace and history, normalize valid taps, and supply a fresh ray when a newly exposed tile has none. Test both against partial edge tiles at odd dimensions, one-pixel gaps, occluder motion, rotation and real orbital camera motion. Verify that overcast radiance, moving cloud shading and the separate high-resolution photo path stay intact.

## 2. An empty neighbour discards transparent history

The [measurement shader](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticCurrentF.glsl#L99) excludes uncovered opaque samples from the far layer. When **all** samples are empty, its nearest value is opaque depth and the final maximum copies it to the far field too. The mask is zero. [Resolve](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticResolveF.glsl#L120) checks the centre mask, then takes a 3 × 3 minimum of one minus far depth **without checking the neighbours' masks**. Empty sky contributes zero, effectively placing a second layer at the far plane. The [history rejection rule](../../indra/newview/app_settings/shaders/class1/deferred/stochasticResolveUtilF.glsl#L103) then treats the apparent separation as parallax.

[The GPU proof](proof/alpha_history_edge.py) supplies measured-format inputs for two half-opacity panes at window depths 0.9375 and 0.9384765625. It holds current colour, history, grain, total alpha and coverage fixed. Only the opaque depth of empty neighbours changes. The two real panes slide by just 1/64 px relative to each other at the largest displacement.

| Near displacement | History rejected at wall edge | At sky edge | One pixel farther inside |
| ---: | ---: | ---: | ---: |
| 0 or 0.25 px | 0% | 0% | 0% |
| 0.50 px | 0% | 50% | 0% |
| 0.75 or 1.00 px | 0% | 100% | 0% |

At 1 px the resolved red channel changed from 0.45605 to 0.5 before smoothing. This is a real early return from temporal filtering. It preserves current colour and loses the history contribution. It can affect a transparent edge against any sky. A purely opaque wall needs no such explanation. Pure camera rotation also has no depth-dependent parallax in ideal projection.

**Candidate repair.** Restrict the depth reduction to neighbours with evidence of a transparent depth winner. A nonzero draw mask alone can include glow or contributions with no depth winner. Preserve a dedicated validity bit from measurement, keep the colour clamp independent, and verify true parallax, changed alpha, glow-only pixels, very faint panes, disocclusion and moving rigs. The current [reprojection](../../indra/newview/app_settings/shaders/class1/deferred/stochasticResolveUtilF.glsl#L54) tracks the camera only.

## 3. Test grain and optimization separately

Eight samples do not imply eight visibility samples for every thin layer. [Depth masks](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticF.glsl#L49) vary with primitive, face, pixel and frame. Accumulated colour can change while total opacity is steady. The [frame weight](../../indra/newview/app_settings/shaders/class1/deferred/stochasticResolveUtilF.glsl#L94) bottoms out at 1/8 and can jump to one when this frame's estimate looks quiet. Even at constant 1/8, independent input noise would leave 1/15 of its variance before spatial filtering. Real seeds, clamps and history rejection change that prediction. The [prior blending test](28-stochastic.md#where-half-float-results-vary) also found half-float repeatability failures with fixed masks.

The [glass convergence test](proof/glass_convergence.py) swaps only the final composite with its version from `1fd275f675a`. Across 96 frames, five flat scenes and their 58 × 26 pixel interiors, **zero RGB values changed**. [Frame-to-frame RMS](evidence/glass-convergence.json) in linear RGB over the final 32 frames was zero on one layer and three same-colour layers, 0.0000624 on a contrasting pair, 0.001033 on a triple and 0.001466 on the high-contrast case. In the last case the single-frame path reached 0.03494. The temporal filter helps substantially, yet contrasting layers retain a measurable noise floor. These linear values cannot be compared directly to encoded luma. Real material glare, textures, transparency classification and changes before compositing are outside this comparison.

The [composite](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticCompositeF.glsl#L179) reuses the auxiliary half-float total during the temporal colour pass. [Analytic rounding](evidence/stochastic-alpha-roundtrip.json) changes partial opacity to full in some configurations, with no changes to the zero-opacity discard. That test assumes round-to-nearest. The [GPU blend comparison](evidence/stochastic-blend.json) found 58,436 differences in 61,444 source opacity values, all rounded down. On this driver's **RGBA16F blend target**, the final outputs matched across all 614,440 pixel pairs. The RGBA32F positive control changed 58,436 RGB results at sky intensity 64. Reverting the half-float reuse alone has no demonstrated benefit here.

Both routes share a precision problem in very bright conditions. With transmission 1/16,384, black over linear 64 should leave 0.00390625. Both returned 0.03125. Using transmission directly as the destination factor recovered the correct value. That treatment can increase worst-case absolute error elsewhere, from 31.98 to 43.91 at the extreme 65,504 input. Test a higher-precision composite against measured scene intensities before changing blend semantics. A constant error alone cannot explain a flicker.

[Depth restoration](../../indra/newview/lldrawpoolalpha.cpp#L470) runs **after** the stochastic composite. Its extra [mode 3 threshold](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticF.glsl#L67) can change occlusion of particles, special blends and rigged glow. For instance, a custom blend can reset [minimum_alpha](../../indra/newview/lldrawpoolalpha.cpp#L1304) to zero while the independent st_min_alpha stays 0.004. This cannot explain arbitrary earlier cloud pixels. The [sky shortcut in depth expansion](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticExpandF.glsl#L84) writes the same far depth as the previous conditional. The problematic skip above occurs in a different program.

## Qualification order

1. Reproduce the cloud proof with transparency disabled, then evaluate the conservative trace footprint with actual overcast integration. Demand exact constant-field agreement and zero contamination of foreground. Record ray count and GPU time at native resolution.
2. Run the transparent edge test with a sky and a wall. Require identical history decisions when only empty-neighbour depth changes, while a genuine second-layer slide of 0.75 px still removes history. Compare before and after the final [FXAA or SMAA stage](../../indra/newview/pipeline.cpp#L10162).
3. Extend the interior tests to identical stationary and moving textured panes over fixed backgrounds. Compare sorted, fixed-seed, varying-seed and temporal runs. Distinguish stochastic sampling, repeated fixed-input FP16 blending, rejected history and visible compositing. Preserve sharp lettering. Test the residual-depth cutoff independently with rigged custom blends and particles.
4. Only then take a bounded in-world sample. Collect mask, nearest and farthest valid depths, history rejection, coverage, transmittance and final colour in small rotating tiles. Retain all avatar regions over the sequence and include opaque structure and sky controls. Keep the shadow method, exposure and sky fixed across alpha comparisons. A shadow-only toggle cannot qualify transparency.

### Isolating the sampling phase

The stationary test also held the sample phase fixed and separately reset history every frame. All other inputs stayed unchanged. Values are linear RGB RMS over the last 32 frames.

| Scene | Normal frame change | Fixed phase change | Reset history change | Fixed phase error against analytic colour |
| --- | ---: | ---: | ---: | ---: |
| One layer | 0 | 0 | 0 | 0.000292 |
| Three layers with matching colour | 0 | 0 | 0 | 0.000584 |
| Two contrasting layers | 0.000062 | 0 | 0.002941 | 0.006706 |
| Three contrasting layers | 0.001033 | 0 | 0.010502 | 0.012648 |
| High contrast | 0.001466 | 0 | 0.019349 | 0.023360 |

The varying phase drives the temporal noise in these controls. Preserving history reduces it. Freezing the pattern removes the movement but preserves spatial error. In the high contrast case, normal accumulation gives 0.002273 RMS error against analytic colour, about a tenth of the fixed-phase error. Use the fixed phase as a diagnostic only.

### Reproduce the GPU counterexamples

Run from the repository root on Windows with Python, NumPy and an OpenGL 4.6 driver. These commands exercise the current source without modifying it. Use `--record` only to replace the corresponding aggregate after review.

~~~powershell
python -B experiments/llrender/proof/cloud_edge.py
python -B experiments/llrender/proof/alpha_history_edge.py
python -B experiments/llrender/proof/glass_convergence.py
python -B experiments/llrender/proof/stochastic_alpha_roundtrip.py
python -B experiments/llrender/proof/stochastic_blend.py
~~~

The first two probes characterize defects in this revision. After a fix, replace the positive failure expectations with the corrected invariants and retain the original sources as negative controls. The GPU measurements are specific to the RTX 5070 Ti, NVIDIA 621.47. They establish mechanisms and their scope, without a claim about their frequency in a live venue.
