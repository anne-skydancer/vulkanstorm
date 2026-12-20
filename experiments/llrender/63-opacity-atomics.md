<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 63 · Collecting motion in the opacity draw

[Design index](README.md) · [Chapter 57](57-surface-motion.md) · [Chapter 60](60-motion-atomics.md) · [GPU trial](proof/opacity_atomic.py) · [Measurements](evidence/opacity-atomic.json)

**Carry the fused atomic path forward as the low-memory candidate.** It preserved all eight transmittance samples, caught motion on partially covered pixels and saved 0.380 ms over a separate motion draw in the densest full-screen test. It cost more on broad overlapping panes. A separate pixel-centre draw missed visible samples. Keep the eight-sample motion attachment as the coverage reference. No viewer code changed.

## What ran

The [vertex program](shaders/opacity_atomic_vertex.slang) transforms tessellated panes using two joints, a model matrix, a view and a projection for each pose. The [fragment programs](shaders/opacity_atomic.slang) use the existing [material opacity function](shaders/material_response.slang). They sample a solid or perforated texture, check finite inputs and include vertex alpha, glare and emission before recording motion. A clear pane with a visible reflection qualifies. Zero effective opacity contributes nothing.

All four paths multiply red transmission by one minus alpha in an eight-sample RG16F target and leave green available for glow. They test D24 with LEQUAL, depth writes off and the viewer's slope and coincident-layer offsets. The stochastic depth draw remains a separate operation. As [Chapter 60](60-motion-atomics.md) found, an outgoing sample mask cannot retract an atomic update.

| Path | How it records displacement | Extra storage for bounds |
| --- | --- | ---: |
| Opacity | Baseline without motion | 0 |
| Separate | Replay geometry and opacity using MIN over single-sample RGBA16F and pixel-centre depth | 8 B/px |
| Dual | One draw with independent MIN blending into an eight-sample RGBA16F attachment, then reduce all lanes | 64 B/px |
| Fused | Same opacity draw with early depth and two packed atomic ranges in one R32UI array | 8 B/px |

Fused saves 110.74 MiB at 1080p or 442.97 MiB at 4K relative to dual. It carries the minimum and maximum horizontal and vertical displacement at 1/1024 px precision. A missing previous pose, invalid projection, quantized magnitude at or above 32,767/1,024 px per axis or exhausted compare-and-swap budget rejects history for the pixel. Rejection preserves this frame's contribution. These bounds alone cannot tell whether another surface occupied the pixel last frame. Chapter 57's identity and disocclusion checks still need their own bounded implementation.

## Correctness

Across 18 controlled 128 × 32 scenes, each path matched all **589,824 RG16F sample pairs** from a separate opacity control using the viewer's [mode 1 mask](../../indra/newview/app_settings/shaders/class1/deferred/alphaStochasticF.glsl) and [sampling utility](../../indra/newview/app_settings/shaders/class1/deferred/stochasticSampleF.glsl) with the fixture material. The test read red and green separately before averaging. It also compared the midpoint and diagonal span of each motion rectangle.

* With only lane seven visible and the pixel centre hidden, fused and dual found motion on all 4,096 pixels. Separate missed all 4,096. On a fractional silhouette it disagreed on 48 of 240 partially covered pixels. Fully hidden panes produced no update.
* Fused and dual agreed on the two-joint deformation, mixed rigid and skinned layers, subpixel geometry, reflective glass, faint lace, coincident surfaces, rank changes and a fractional-alpha stack. A 64-layer stack saturated transmission to zero and still retained the last pane's motion. Reversing the stress draw preserved the bounds.
* A 32 px translation intentionally exceeded the packed range. Fused rejected history everywhere. Dual retained a measurable span at 3,072 pixels where the previous position was on screen. Both spans exceeded the full rejection threshold for this two-layer case. A fast, coherently moving surface could lose otherwise usable history under the packed limit.

## Combined GPU cost

Median GPU milliseconds at 1920 × 1080, RTX 5070 Ti, NVIDIA 621.47. Each elapsed-time query covered clears, opacity, any additional motion geometry, the fused image and texture barriers where applicable, and a consuming draw reading all eight transmission lanes and the selected motion data. There were eight warm-ups and 40 measured runs per path with rotating order. The [aggregate](evidence/opacity-atomic.json) includes p95 and grid sizes.

| Workload | Opacity | Separate | Dual | Fused |
| --- | ---: | ---: | ---: | ---: |
| One pane | 0.064 | 0.082 | 0.148 | 0.115 |
| Four panes moving together | 0.111 | 0.177 | 0.259 | 0.215 |
| Four moving differently | 0.111 | 0.178 | 0.292 | 0.287 |
| Four with 25% texture coverage | 0.110 | 0.190 | 0.298 | 0.262 |
| Three of four behind opaque depth | 0.063 | 0.083 | 0.148 | 0.113 |
| Sixteen moving differently | 0.309 | 0.563 | 0.874 | 1.003 |
| Four skinned, 115,200 triangles | 0.326 | 0.426 | 0.721 | 0.456 |
| Same grid with 25% texture coverage | 0.144 | 0.248 | 0.673 | 0.371 |
| Four skinned, 1,843,200 triangles | 1.054 | 1.733 | 2.381 | 1.354 |
| Same triangle count in 480 × 540 px | 0.444 | 0.961 | 0.743 | 0.962 |

Each triangle count is per geometry pass. Separate submits it twice. The last two rows hold that count fixed and change projected area from 4.5 to 0.5625 pixels per triangle. The ranking changes. In the smaller footprint the second attachment wins by 0.218 ms over fused at the median. On sixteen broad layers the dual median also wins, while both paths have p95 above 1.2 ms. Use projected area, overlap and the available memory budget when evaluating these alternatives.

The measurements exclude preparation of pose buffers and opaque depth, later stochastic depth and shading draws, identity checks and full history filtering. The geometry is synthetic. Capture those workload distributions and validate actual material families and camera cuts before selecting a viewer path. Current results support no frame-rate claim.

From the repository root with Windows, NumPy and the M5 Slang, GLSL and SPIR-V toolchain, run `python -B experiments/llrender/proof/opacity_atomic.py`. Use `--check-only` for correctness without profiling, or `--record` to replace the aggregate after review.
