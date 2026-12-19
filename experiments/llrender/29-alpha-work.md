<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# 29. Reducing the cost of stochastic transparency

The [resident trace](24-residency.md) measured 3.339 ms for total opacity,
2.845 ms for stochastic depth and 9.272 ms for accumulation. Together
that was 15.456 ms of the 62.864 ms GPU display. Those scopes do not
measure the fourth draw that restores rigged depth. Keep the approved
Monarch’s viewer, its restore cutoff and the fixed shaders as controls.

## Decision

Use the [ordered list compiler](core/stochastic.h) to omit a draw from
all three stages only when the material and texture system can prove it
has no effect. Prefer this over changing the opacity threshold. Keep
the original list for depth restoration, glow and residual effects.
Leave the more aggressive fragment discard variant in the test. Its
512² dense-layer p95 rose from 0.841 to 0.995 ms with little median gain.

The [visibility check](core/alpha_visibility.h) requires all these facts.

* The draw uses ordinary blending and has no separate outputs or potential
  reflected highlight. A transparent window can still reflect a lamp.
* Every reachable filtered opacity is **exactly zero**. The caller must
  check all reachable mips, addressing, borders, animation and texture
  versions. Missing information keeps the draw.
* The proof and current binding have the same nonzero epoch. Replacing
  a texture or changing its sampling or material dependencies invalidates
  the proof. Construct it during texture preparation. No GPU readback is
  required to build the list.

This leaves the blend factors, remaining draw order, original face and
primitive identifiers, eight coverage samples and layer ranks intact.
The [Slang coverage module](shaders/coverage.slang) is shared with the
[earlier comparison](28-stochastic.md). The new test uses one rank.
The compiler also tests a stale proof and a state change between retained
draws. A redundant masked draw cannot be removed from a depth-writing
pass on the strength of a colour-only proof.

## What was measured

[The loader](proof/alpha_inputs.py) checks the six full wearer poses from
the [triangle study](evidence/schedule-triangles.json), including linked
non-HUD attachments. Each pose has 1.58–1.60 million source triangles.
The replay fits an orthographic view to the entire wearer, alternating
front and back. Solid and masked parts supply a controlled opaque depth
buffer. Both sides are rasterized. Parts of unresolved alpha type stay
out of the timing experiment. The ordinary viewer already excludes
zero-tint, non-glowing transparent parts in
[LLVolumeGeometryManager](../../indra/newview/llvovolume.cpp).
No zero-base part is counted as a saving.

Each pose has 129 nonzero-base blend parts and 115,895 blended triangles.
The archive lacks legacy gloss. Two controlled material assignments
test the same geometry. Of 695,370 blended triangles across six poses,
453,430 lack recorded swatches and use a soft periodic strand pattern.
The remaining swatches are reduced images. In the replay each texture
is a complete single-level 64² array layer with repeat addressing and
linear filtering. **A clear swatch cannot establish that the original
in-world texture is clear.** The matte case omits 93 parts and 29,081
triangles per stage. The reflective case keeps all 129. Neither is
a measured estimate of eligible draws at Monarch’s.

[The native harness](proof/alpha_work.cpp) issues three ordered indexed
multi-draw indirect calls. It uses a strict GL 4.6 debug context, 8×
RGBA32F and RG32F with D24, the viewer's mask table, and
[Slang stages](shaders/alpha_work.slang) compiled to GLSL 460 and
validated separately as SPIR-V. A synthetic directional depth map,
eight rays with four gathers each, and a controlled highlight exercise
visibility costs. This fixture excludes the production cascades, local
lamp loops, animation cost, real texture streaming, glow, resolve,
history, display and rigged depth restoration. The separate
[glass range test](27-lamp-batches.md) checks point and projector
lookups on the mixed-world path.

## Results

The [recorded results](evidence/alpha-work.json) are GPU milliseconds
on RTX 5070 Ti, NVIDIA 621.47. Five warmups and 42 rotated observations
per route and viewport. Columns give the median GPU time across the
three stages. For the wearer, take the median of the six pose medians.
Queries surround the submitted stages. Texture and list construction,
opaque depth setup, clearing, copying initial depth, readback and query
collection are outside the measured interval.

| 512 × 512 workload | Original | Sun gate | Gate + early tests | Whole draws only | Whole draws + gate + early | Also discard zero |
|---|---:|---:|---:|---:|---:|---:|
| Dense cards | 0.83976 | 0.83731 | 0.83734 | 0.82958 | 0.82702 | 0.82720 |
| Matte wearer | 0.08023 | 0.07916 | 0.07898 | 0.06131 | 0.06128 | 0.06109 |
| Reflective wearer | 0.08470 | 0.08481 | 0.08498 | 0.08480 | 0.08477 | 0.08500 |

The whole-draw check alone reduced the matte median by 23.6%.
The reflective change is negligible. The conditional sun lookup follows
the principle tested in [PR 687](https://github.com/anne-skydancer/vulkanstorm/pull/687)
for the controlled directional term. It preserves the highlight even
on back faces. It cannot be generalized to PBR or projector lighting.
The explicit early-test entry is used only with depth writes disabled
and stencil disabled. The depth stage retains the fragment sample mask.

A second timing run in a 256² viewport on the same storage reduced
the baseline dense case to 0.24883 ms, the matte wearer to 0.07654 ms
and the reflective wearer to 0.07763 ms. Reducing the pixel count made
a large difference for the cards and a small one for the wearer.
The 256² viewport is a diagnostic only. This experiment leaves viewer
resolution and shadow resolution unchanged.

At 512² the repeat control and five alternatives matched the reference
at all 163,577,856 sample comparisons across 13 cases. Each comparison
checks accumulated RGB and weight, transmittance and the spare green
channel, and sampled depth. Intentionally skipping glossy back-face
visibility changed 685,452 output records. Removing clear glass even
when reflective changed 872,634. The benchmark excludes mismatching
routes from consideration.

## Sources and next measurement

[GPU Gems, chapter 28](https://developer.nvidia.com/gpugems/gpugems/part-v-performance-and-practicalities/chapter-28-graphics-pipeline-performance)
motivates the viewport experiment. [GPU Gems 2, chapters 34](https://developer.nvidia.com/gpugems/gpugems2/part-iv-general-purpose-computation-gpus-primer/chapter-34-gpu-flow-control-idioms)
and [35](https://developer.nvidia.com/gpugems/gpugems2/part-iv-general-purpose-computation-gpus-primer/chapter-35-gpu-program-optimization)
motivate separating early rejection, branching and work moved out of a
fragment. [GPU Gems 3, chapter 23](https://developer.nvidia.com/gpugems/gpugems3/part-iv-image-effects/chapter-23-high-speed-screen-particles)
discusses edge errors in reduced-resolution particles. Fine transparent
edges remain full resolution here. The authors’ [Real-Time Rendering,
third edition resources](https://www.realtimerendering.com/index_rtr3.html)
cover pipeline optimization and submission order.
[Enderton et al.](https://research.nvidia.com/publication/2011-08_stochastic-transparency)
describe the stochastic sampling, alpha correction and accumulation.

Measure proof eligibility from original texture data and actual material
bindings, including active mip ranges, animated textures and possible
glare. Count eligible triangles and screen coverage per view, alongside
time in the three stages. Recheck full-resolution glass and the fourth
draw before replacing any viewer path. A synthetic per-wearer gain cannot
be multiplied by the number of people or by the 15.456 ms live cost.

## Reproduction

From the repository root with the [M4 toolchain](25-world.md), run

~~~powershell
$env:RENDER_GL_INCLUDE = (Resolve-Path build-vc180-m1/packages/include).Path
python -B experiments/llrender/proof/stochastic.py --verify
python -B experiments/llrender/proof/alpha_work.py --verify
~~~

Append `--room` and the private M1SP/M1GM observation directory to
the second command for the six poses. Use `--record` in place of
`--verify` with that directory to regenerate the timings and evidence.
Only aggregate results and fingerprints are retained.
