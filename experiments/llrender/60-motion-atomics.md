<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 60 · Atomic updates for transparent motion

[Design index](README.md) · [Chapter 57](57-surface-motion.md) · [Slang](shaders/motion_atomic.slang) · [GPU comparison](proof/motion_atomic.py) · [Measurements](evidence/motion-atomic.json)

**Keep the single-sample MIN blend as the reference for a full motion rectangle.** Both atomic encodings that preserved the rectangle were slower in every workload tested. The four-byte shortcut was faster at 16 layers but rejected useful history when motion differed even slightly. The more promising use of atomics is to collect a single rectangle per pixel during the existing eight-sample opacity draw. This could avoid an extra geometry pass. That integration still needs a direct comparison.

## What the GPU measured

Median GPU milliseconds, 1920 × 1080 on an RTX 5070 Ti, NVIDIA 621.47. Each query covered clear, a single draw of overlapping full-screen triangles, the required image barriers and one consuming draw into RGBA32F. Eight warm-ups preceded 40 measurements per case with rotating execution order. The [aggregate](evidence/motion-atomic.json) includes p95. The test excluded pose evaluation, material sampling, identity and disocclusion checks, temporal filtering and CPU time.

| Layers and motion | MIN blend, 8 B | Four minima, 16 B | Two packed ranges, 8 B | One agreed vector, 4 B |
| --- | ---: | ---: | ---: | ---: |
| 1 | 0.053 | 0.123 | 0.091 | 0.066 |
| 4 alike | 0.099 | 0.214 | 0.162 | 0.100 |
| 4 distinct | 0.099 | 0.214 | 0.233 | 0.107 |
| 16 alike | 0.285 | 0.580 | 0.445 | 0.239 |
| 16 distinct | 0.285 | 0.580 | 0.801 | 0.246 |

These are bytes per pixel for the bounds alone. Chapter 57 also used 64 B per pixel for current and previous layer records, prediction and validation. Reducing the bounds from 8 to 4 B saves 7.91 MiB at 1080p. A direct eight-sample RGBA16F attachment would instead spend 64 B per pixel on the bounds alone. The timings above compare single-sample storage with single-sample depth. The eight-sample check below tests correctness only.

## Accuracy and failure cases

The test rounded displacements to 1/1024 px as in Chapter 57. The blend took the component minima of `dx, dy, −dx, −dy` in RGBA16F. Four unsigned image minima preserved the quantized values below 16,384 px per axis. The two-word variant used compare-and-swap to update both extrema of each axis, rejecting history on overflow or after 16 unsuccessful attempts. The one-word variant accepted only a single agreed vector. Both packed variants reject magnitudes at or above 32,767/1,024 px per axis.

* The original Chapter 57 collector supplied 86,016 interior control pixels. Checks included all 24 permutations of a visible layer, a faint layer, a hidden layer and a zero-opacity layer. Missing coverage and invalid motion stayed distinct. The packed ranges exhausted no retries in the 16- and 64-layer stress draws.
* A displacement difference of 0.375 px should reject 25% of history. The one-word shortcut rejected 100%. At a speed of 16 px, half-float storage shifted rejection by up to 2.93 percentage points in the tested cases. The integer ranges preserved the 1/1024 px input grid.
* Without early fragment tests, an occluded pane widened the rectangle. With early tests and depth writes disabled, all three atomic variants ignored a fully hidden pane and kept a faint pane visible through only one of eight D24 samples. An outgoing zero sample mask **did not undo the image write**. Establish material eligibility first. Never infer it from the eventual sample mask.

For integration, compare a separate blend pass with the packed range variant attached to the total-opacity draw. Retain the current rank and depth offsets. Validate partial coverage, moving rigs and coincident surfaces against Chapter 57, with particular attention to the 32 px range limit. Measure the combined cost, including image synchronization before the consumer and reuse. This study changed no viewer code.

Run `python -B experiments/llrender/proof/motion_atomic.py` from the repository root on Windows with NumPy and the M5 Slang, GLSL and SPIR-V tools. Add `--record` to replace the aggregate after review.
