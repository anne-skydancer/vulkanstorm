<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 68 · Reconstructing transparency under skin motion

[Surface motion](57-surface-motion.md) · [Opacity atomics](63-opacity-atomics.md) · [Reconstruction](66-temporal-reconstruction.md) · [GPU proof](proof/pose_reconstruct.py) · [Image metrics](evidence/pose-reconstruct.json) · [GPU timings](evidence/pose-reconstruct-time.json)

**Keep the technique experimental.** With two skin palettes, reconstruction recovered 91.94% of the moving subtle pattern behind two panes. The current pipeline recovered 1.87%. The same three-slot history guard increased the frame-to-frame error of stopped ten-layer hair almost tenfold. That regression blocks a general cutover.

## How the test works

The [vertex program](shaders/pose_reconstruct_vertex.slang) transforms each vertex through the current and previous two-joint palettes, model, view and projection. Opposite joint displacements produce a horizontal shear across the image. Sorted rendering, opacity, depth and shading use the same current geometry. The test compares the previous pose bytes against the palette and transforms published for the previous frame. It checks each sheet's identifier, depth, shading parameters and strip geometry separately.

In the existing eight-sample opacity draw, [the fragment program](shaders/pose_reconstruct_opacity.slang) combines two records after early depth testing.

* Two R32UI words store the displacement bounds at 1/1024 pixel precision from Chapter 63. A missing prior pose, invalid projection, unassigned slot, displacement outside the representable range of about ±32 pixels, or exhausted atomic retries invalidates motion for that pixel. The current measurement survives.
* An R32UI word records the eight coverage bits for each of three assigned sheets. Multiple hits on the same lane within one slot or any further sheet invalidate this record. Adjacent triangles can complete a mask. The previous word survives for one frame.

This adds 16 bytes per pixel including both coverage records, about 31.6 MiB at 1080p and 126.6 MiB at 4K. There is no new geometry pass or compute dispatch. Image and texture barriers precede sampling and clearing. The harness shares identical coverage records between the experimental variants and maintains independent colour histories.

The guarded resolve uses the midpoint of the motion bounds and keeps the larger of the camera parallax and the motion spread for the viewer's existing rejection test. It checks the previous coverage word at every contributing Catmull–Rom tap, including the negative weights. It retains the viewer's near-centre snap, current-neighbourhood clamp, total-alpha gate and finite checks. The [measurement program](shaders/pose_reconstruct_measure.slang) applies Chapter 66's partial correction only where motion is valid, displacement on at least one axis reaches 1/64 pixel and the motion spread is at most 1/4 pixel. Fully observed stacks can be reconstructed from current samples alone.

## Quality under motion

Each sequence holds for 24 frames, moves for 16 and stops for 16. The metrics use the last eight frames of each hold and all 16 moving frames. The 128 × 32 image is compared with sorted eight-sample RGBA32F at each current pose. Columns 22–105 and rows 3–28 exclude screen borders. Strong and subtle painting bands use rows 3–12 and 19–28 respectively. The painting is a blended surface behind two panes.

The first three columns below show pattern contrast relative to sorted rendering. The first uses current M5 measurement and viewer camera history. The second keeps the current measurement and adds pose-aware history. The third also reconstructs observed stacks and corrects partial coverage. Step RMS measures frame-to-frame changes in linear RGB error against the moving reference.

| Motion or object | Camera | Pose | Reconstructed | Step RMS, camera → pose → reconstructed |
|---|---:|---:|---:|---:|
| Rigid surface, 1 pixel per frame | 35.47% | 99.90% | 99.95% | 0.05077 → 0.00567 → 0.00029 |
| Camera and model each moving 0.5 pixel | 53.16% | 99.90% | 99.95% | 0.04954 → 0.00567 → 0.00029 |
| Three textured sheets under skin motion | 63.11% | 97.15% | 99.95% | 0.02346 → 0.00379 → 0.00028 |
| Middle sheet alone moving 1 pixel | 80.48% | 98.25% | 99.95% | 0.00744 → 0.02235 → 0.00158 |
| Strong painting pattern under skin motion | 7.96% | 41.63% | 96.50% | 0.12653 → 0.08612 → 0.01806 |
| Subtle painting pattern under skin motion | 1.87% | 6.39% | 91.94% | 0.00614 → 0.00593 → 0.00211 |
| Three locks of narrow strips | 98.69% | 99.86% | 100.51% | 0.01481 → 0.01142 → 0.00950 |
| Ten locks of narrow strips | 94.66% | 101.26% | 101.26% | 0.02929 → 0.02918 → 0.02918 |

A gain over 100% indicates excess contrast. The middle-sheet control shows why preserving detail alone is insufficient. Correctly rejecting conflicting motion without reconstructing the colour tripled step error. At rest the reconstructed strong and subtle patterns reached 99.98% and 98.47% contrast. The moving strong pattern still had 0.06092 error at the 99th percentile of absolute frame-to-frame error changes.

### The dense hair failure

For ten layers of strips, the three-slot scheme could reuse no history in the measured moving crop. Once the pose stopped, continuous rejection increased step RMS from **0.00307 to 0.02979**. RMSE rose from 0.00844 to 0.02113. The `settled` control returns to the ordinary history resolve only when all submitted geometry, identities, material values, pose bytes and the opaque depth plane are known to be unchanged. It restored step RMS to 0.00305 and RMSE to 0.00772. This control uses the synthetic scene's complete state. A stationary camera does not establish that condition in a live viewer.

Before integration, test a local record of unchanged contributors and opaque depth under mixed motion. Include an unchanged lock beside an animated one, arrivals, disappearing layers, changed textures, altered joint weights and moving opaque occluders. Retain the baseline on unqualified draws. A scene-wide static test alone will rarely help a crowd.

## Rejection checks

* On the interior of textured sheets, both displacement bounds matched the expected rigid, combined camera/model, skin and independent middle-layer motion exactly on this driver.
* Removing an occluder across half the image rejected all 2,048 newly uncovered pixels. With a half-pixel translation a further 32 pixels had a negative filter tap behind the former occluder. Pose validation rejected exactly 2,080 and kept the remaining history. Camera validation rejected 2,048.
* Replacing a sheet at the same depth and opacity, changing its texture phase, supplying a stale joint matrix, duplicating a slot, adding or removing a fourth sheet of opacity 0.001, moving 33 pixels, moving only the middle sheet and resetting history each forced all 4,096 pixels to match the current measurement exactly. The pose-only control ensures these checks exercise the history decision even on pixels the full solver can reconstruct directly.
* The evidence's `discarded` count uses the history target's left-out channel equal to one. It includes fully reconstructed zero-grain pixels which need no history. The separate `current` count includes accidental equality of successive measurements.

## Whole transparency pass

OpenGL 4.6 on RTX 5070 Ti, NVIDIA 621.47. GPU elapsed time in milliseconds at 1920 × 1080, eight samples. Each cell is median / 95th percentile over 36 frames after 12 warm-ups. Mode order rotates each frame. One timer encloses metadata clear and barriers, depth spread, opacity, stochastic depth, shading, measurement, history, composite and glow. Palette upload, sorted reference and readbacks are outside the timer.

| Workload | Camera | Pose | Reconstructed |
|---|---:|---:|---:|
| Two panes and painting | 1.809 / 1.936 | 1.951 / 2.183 | 2.008 / 2.200 |
| Three textured sheets | 1.394 / 1.439 | 1.547 / 1.720 | 1.461 / 1.645 |
| Ten strip layers | 4.378 / 5.749 | 4.069 / 5.515 | 4.211 / 5.629 |

The strip case centres a finite lock of up to 160 narrow quads per layer. Its lower median coincides with the failed history path. The workload and timing variation preclude a viewer speedup claim. All modes share the posed vertex shader. These timings omit the incremental cost of producing actual previous avatar palettes and material state.

Run from the repository root with the existing Windows Python, NumPy, Slang, glslang, spirv-val and eight-sample OpenGL setup.

~~~powershell
python -B experiments/llrender/proof/pose_reconstruct.py
python -B experiments/llrender/proof/pose_reconstruct.py --time
~~~

Add `--record` to the respective command to refresh its JSON evidence and source hashes. Each new Slang entry point produces GLSL 460 checked by glslang and a separate SPIR-V module checked by spirv-val. The OpenGL driver executes the GLSL. The harness compiles the resolve variant in memory. No viewer code or fixed shader changes are required.

The controls use synthetic constant-opacity layers, affine motion, known order and a uniform opaque depth within each pixel. Neither the real venue painting's material nor Jane's actual hair and skeleton were captured here. The test does not qualify intersecting sheets, perspective disocclusion, partial opaque depth, textured opacity, changes in lighting, other drivers or the viewer's frame budget.
