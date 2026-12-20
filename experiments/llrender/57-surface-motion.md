<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 57 · Transparent surfaces in motion

[Design index](README.md) · [Chapter 55](55-transparent-edges.md) · [GPU trial](proof/surface_motion.py) · [Slang](shaders/surface_motion.slang) · [Measurements](evidence/surface-motion.json)

**Keep the last displayed transform and skin palette for moving transparent surfaces.** In this test, a rigid translation retained 99.90% of a textured pattern's contrast with the previous pose, up from 31.15% with camera reprojection alone. A two-joint deformation retained 96.39%, up from 60.18%. Where different layers moved apart, dropping the old colour preserved more detail. These are offscreen observations on one GPU. The viewer remains unchanged.

## What the camera and pose controls establish

The [shared transparency harness](../../scripts/perf/test_alpha_stochastic.py) supplied three patterned red, green and blue panes of opacity 0.2, 0.4 and 0.5. Each 128 × 32 sequence held still for 96 frames and moved for 32. The same posed vertices fed sorted eight-sample RGBA32F blending, the camera-only path and the experimental path. Both stochastic paths used the viewer's eight-sample masks, depth, measurement, temporal filter, smoothing, alpha correction and 1/8 minimum current weight. The experiment inserted a validity check and previous coordinate in a copy of the resolve compiled in memory. It retained the camera parallax veto.

The moving results cover a fixed 80 × 24 interior in screen coordinates. Chapter 55 followed a patch in surface coordinates. The different crops account for small numerical differences. RMSE is over linear RGB against the current frame's sorted image. Contrast is the projection onto the spatially centred sorted pattern, with 100% ideal.

| Motion per frame | Camera-only RMSE | With poses RMSE | Camera-only contrast | With poses contrast |
| --- | ---: | ---: | ---: | ---: |
| Rigid, 1 px | 0.069806 | 0.003788 | 31.15% | 99.90% |
| Two-joint shear | 0.053216 | 0.006750 | 60.18% | 96.39% |
| Camera, 1 px | 0.003788 | 0.003788 | 99.90% | 99.90% |
| Camera, 0.5 px | 0.007153 | 0.007153 | 94.76% | 94.76% |
| Camera and model, 0.5 px each | 0.060077 | 0.003788 | 48.02% | 99.90% |
| Middle layer alone, 1 px | 0.042130 | 0.015331 | 75.85% | 98.35% |

Both programs produced identical stationary pixels throughout warm-up. The moving camera comparisons also matched bit for bit in the measured region. The half-pixel pan retains a measurable filtering loss in both paths. The two-joint case blends translations of −4 and +4 px per frame with weights 75/25 and 25/75 at opposite ends of each quad. It shears the texture continuously across the screen. This exercises the previous palette and interpolation on synthetic geometry. A live rig, a rotating perspective camera and animated texture coordinates remain unqualified.

## When history is unsafe

The [vertex program](shaders/surface_motion.slang) applies both palettes and their respective model, view and projection transforms to the same rest vertex. The previous clip position is interpolated over the current triangle and divided by its own W in the fragment. The resulting offset already includes camera motion. Applying the camera shift a second time would misplace history.

For each covered pixel, a separate raster pass collects the minimum and maximum horizontal and vertical displacement over all participating panes with a MIN blend. The midpoint supplies the proposed offset. The diagonal of the displacement rectangle bounds the separation between any two layers. The filter keeps its existing rejection ramp from 0.25 to 0.75 pixels, taking the larger of that separation and camera parallax. A one-pixel difference in the middle layer discarded all history in the measured region. That recovered detail at the cost of more frame-to-frame grain.

The depth winners alone miss motion. With a middle pane at opacity 0.001, direct reads of the eight D24 lanes showed **zero middle-pane wins in 2,669 of 2,683 pixels** where the camera-only path accepted history. The separate coverage pass still found its motion on every pixel. Relative displacements of 0.25, 0.375 and 0.75 px rejected 0%, 25% and 100% of history respectively. This is a conservative check. Rejecting history because of an almost invisible pane can bring back visible grain. Any future contribution threshold should bound colour error, including bright glass and glints, before ignoring that pane.

The trial also gives each pane a distinct stable channel in a four-channel depth record. A pane adds 2 plus its window depth into that channel. Zero indicates absence and a sum of at least 4 identifies duplicate use. The current record survives to the next frame. The predicted record, made with the previous poses, must match the stored one within 0.00001 on every participating previous texel, including negative lobes of the Catmull-Rom kernel. A fractional translation can involve 16 texels. An exact whole-pixel translation needs one. The tolerance only covers flat test panes. Sloped surfaces need a predicted depth at each tap or a bounded local depth interval.

| Transition | Camera-only rejected pixels | With validation |
| --- | ---: | ---: |
| Opaque cover removed from half the viewport | 2,048 | 2,048 |
| Same reveal with a half-pixel pan | 2,048 | 2,080 |
| Different pane, same opacity and depth | 0 | 4,096 |
| Incorrect previous depth | 0 | 4,096 |
| Behind camera, NaN, duplicate or unassigned slot, each | 0 | 4,096 |
| Explicit history reset | 4,096 | 4,096 |

The extra 32 pixels belonged to a column where the negative filter lobe touched missing colour while the bilinear alpha lookup saw unchanged opacity. Every fully rejected pixel wrote the current measured colour exactly. After a valid frame the test recovered. Duplicate and overflowing slots also invalidated the following frame's lookup, until a fresh valid record was available.

An early half-pixel trial exposed small half-float differences from raster interpolation. The proof rounds the pixel displacement to 1/1024 px before writing the half-float bounds and passes the exact validated midpoint onward at 32 bits. This is a fixture precision choice. High-resolution viewports, large motion and perspective need separate error bounds. The viewer's vertex transforms and shared shadow filter were untouched.

## Integration boundary

1. [Current records](../../indra/newview/render_extract/record_frame.h) contain display-local rigid transforms and indexed palettes. [Pose collection](../../indra/newview/render_extract/record_pose.h) limits borrowed identities to one walk. Retain owned copies of the previous displayed values with generation, surface, topology, binding, skin, origin and view identity. Never persist a borrowed actor pointer or assume the same palette ordinal next frame. Reuse shared palettes and fence their GPU lifetime. New topology, a changed skin or an unavailable previous pose requires current colour.
2. Publish the surface record at the same successful history transition as [LLStochasticHistory](../../indra/newview/llstochastichistory.cpp). The previous pose must describe the frame actually sampled by [the pipeline](../../indra/newview/pipeline.cpp). Reset both on skipped frames, resize, camera cut, teleport, changed origin without a validated transform or history invalidation. Keep mirrors, probes, HUD, pre-water alpha, shadow history and other views independent. Invalidate changed material, animated UV or video epochs until their own motion is represented.
3. [The alpha pass](../../indra/newview/lldrawpoolalpha.cpp) already visits layers for total opacity before stochastic depth. Evaluate a bounded motion reduction there. It needs the actual material coverage, opaque test and rank rules for every contributing sample. This proof uses full panes, positive uniform alpha, pixel-centre coverage and a separate raster pass. A single-sample attachment cannot simply join the eight-sample framebuffer. Test a reduced format or active-tile design against this reference before paying the cost of new multisample targets.
4. The proof spends **72 additional bytes per pixel** on the displacement bounds, two observed depth records, a prediction and a validated result. That is about 142 MiB at 1080p or 570 MiB at 4K before traffic and driver overhead. Its four unique channels suit controlled scenes. A production scheme needs collision-safe identity, bounded work and explicit rejection for ambiguous or over-budget pixels. Preserve visible geometry and current colour on every fallback. Measure the actual fraction requiring history, rejection causes, traffic and frame cost before selecting the layout.

The next comparison should include clipped hair, independently moving attachments, rapidly changing transparency, partial sample coverage and a camera orbit. A surface can change its appearance or hide another part of itself without changing its identity. A pose alone cannot certify that history remains safe. No viewer cost or in-world quality result follows from this test.

## Reproduce

With the M5 Slang, glslang and SPIR-V tools, NumPy, Windows and an eight-sample OpenGL driver, run from the repository root.

~~~powershell
python -B experiments/llrender/proof/surface_motion.py
~~~

The trial validates Slang output for GLSL 460 and SPIR-V, then runs the linked shaders on OpenGL. The recorded driver was NVIDIA 621.47 on an RTX 5070 Ti. Pass `--record` to replace the aggregate after review. The script starts no viewer and records no scene or avatar data.
