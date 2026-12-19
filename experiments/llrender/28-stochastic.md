<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# 28. Stochastic transparency submission

**Keep the resident path.** The offline proof found two repeatable options
for this GPU. Full-float colour uses three geometry passes. Half-float
colour uses five by splitting each blend into disjoint sample groups. Both
submit an ordered list using multi-draw indirect (MDI) and can reject
fully hidden geometry. The ordinary half-float control varies on redraw.
No resident shader, history or viewer switch changed.

## What must remain ordered

The reference here is the resident stochastic extension. Firestorm 7.2.5
does not qualify this extension. In
[renderStochastic](../../indra/newview/lldrawpoolalpha.cpp) each stage draws
rigged then static faces. [The target setup](../../indra/newview/pipeline.cpp)
provides eight samples and the opaque depth at each sample. Each stage tests
forward depth with LEQUAL. Polygon offset is −1/256 of the slope, with a
further pull of five units per coincident layer rank.

| Stage | Depth writes | Coverage and blending | Base offset |
| --- | --- | --- | --- |
| Transmittance | Off | All geometric samples multiply red by 1 − alpha, starting at 1 | −1 |
| Stochastic depth | On | Only the subset chosen by face, primitive, pixel and frame writes D24 | −1 |
| Accumulation | Off | Surviving samples add alpha × RGB and alpha to zero | −2 |

Combining the first two stages under one GL sample mask would drop
transmittance contributions on samples the fragment did not win. Drawing
all stages for one face before the next would let an early face contribute
before the final depth winners were known.

[The plan](core/stochastic.h) compiles the ordered list once. Each run
keeps one state key and rank. Each indirect command retains the original
instance index and local primitive numbering. No sorting, concatenation
of triangle streams, shader draw ID seed or compute dispatch is needed.
The same immutable list is replayed for the three stages. A production
state key must cover all draw compatibility, including rigged/static,
shader, resource and raster differences in every stage. The fixture
exercises one flat material family and rank changes.

An optional same-view certificate allows removal before all three draws.
The entire conservative screen footprint must lie inside a rectangle known
opaque at **every sample**. Its nearest possible depth including raster
rounding and the strongest pull must be strictly behind the farthest
opaque depth. Equality, missing coverage, stale epochs or malformed bounds
retain the draw. The test owns a rectangular opaque wall, flat-Z quads and
a conservative margin of one pixel and 1/1024 in depth. That margin is
specific to this fixture. General perspective geometry needs certified
bounds, including slope, clipping, deformation and depth spread. No
synchronous depth readback is proposed.

## Measured result

Run from the repository root with the GL 4.6 Windows proof toolchain.

~~~powershell
python -B experiments/llrender/proof/stochastic.py --verify
~~~

[The runner](proof/stochastic.py) builds [Slang](shaders/stochastic.slang)
to GLSL 460 and SPIR-V, checks glslang and spirv-val, then executes
[the harness](proof/stochastic.cpp) in a debug core context. The independent
depth-mask control wraps the resident GLSL functions and uses the resident
table. Face seed and frame come from flat draw data in both routes. Vertex
positions and the flat material stages are common. The direct control
walks the original faces without the indirect plan.

Six cases cover an isolated half-opacity face, a coincident ranked pair,
two frames without a wall, a moved wall with a stale certificate and a
valid wall. Independent checks require four winners inside one triangle,
the nearer ranked face to win every central sample, and changing the frame
to alter depth while transmittance stays fixed in the strict control.
All 192 × 128 × 8 samples are inspected before compositing. Each comparison
reads four accumulation channels, both transmission channels and sampled
D24 as floats.

### Where half-float results vary

The [initial capture](evidence/stochastic.json) is preserved under
`initial_capture`. With RGBA16F and RG16F, even repeating the reference
changed colour at 254 of 1,179,648 samples. Direct Slang differed at 150,
MDI at 308 and MDI with rejection at 374. Peak absolute difference before
composite reached 0.0991211. Counts vary on each run.

A second experiment held the scene, draw order and resident mask helper
fixed. Each row compares eight redraws to a first draw, for 1,572,864
sample comparisons per row. Each redraw was inspected twice by separate
fullscreen draws and readouts. All **31,457,280 repeated sample reads**
across four format pairs and five treatments were identical.

| Accumulation / transmittance | Treatment | Accumulation differences | Transmittance differences |
| --- | --- | ---: | ---: |
| RGBA16F / RG16F | All three stages | 144 | 632 |
| RGBA16F / RG32F | All three stages | 168 | 0 |
| RGBA32F / RG16F | All three stages | 0 | 392 |
| RGBA32F / RG32F | All three stages | 0 | 0 |
| RGBA16F / RG16F | Transmittance alone | 0 | 763 |
| RGBA16F / RG16F | Accumulation alone, no stochastic depth | 184 | 0 |
| RGBA16F / RG16F | Blending disabled | 0 | 0 |
| RGBA16F / RG16F | Full sample shading in both blend stages | 168 | 56 |

Differences follow each half-float attachment independently and occur
without running the stochastic mask shader. Full sample shading leaves
variation on both attachments. This isolates a repeatability problem
in the tested multisample blending configuration. The internal driver
or hardware cause remains unknown. No in-world defect has been attributed
to this experiment.

### Two repeatable controls

The partitioned control submits the complete transmittance list with
sample mask `0x0f`, then with `0xf0`. It submits depth once with sample
masking disabled, retaining the stochastic fragment mask. Accumulation
repeats the two complementary groups. A second partition uses `0x55`
then `0xaa`. Every eligible sample receives every blend exactly once in
the original order. Only the grouping changes.

* Full-float colour produced **zero mismatches in 3,538,944 comparisons**
  across direct Slang, MDI and MDI with rejection. The repeated reference
  was exact. Both sample groupings also matched standard full-float
  rendering in 2,359,296 further comparisons.
* Partitioned half-float colour produced **zero mismatches in 4,718,592
  comparisons** across the two groupings using reference, direct Slang,
  MDI and MDI with rejection. The verifier checks the image digest at
  each precision. It checks all 1,179,648 sampled D24 values across the
  precisions too. All matched. Absolute colour differences between the
  two precisions peaked at 0.006428 for accumulation and 0.000656 for
  transmittance before composite.
* Unpartitioned half-float redraw counts remain diagnostics. Every run
  requires exact sampled depth, repeated reads, unblended controls and
  unchanged full-float channels in the mixed-precision tests.

### Submission timings

Median and p95 milliseconds on the RTX 5070 Ti, NVIDIA 621.47, with
1,024 two-triangle faces follow. Each row has six warmups and 48 rotated
observations. The ordinary half-float timings are historical diagnostics.

| Submission | Faces per stage | Draw calls across stages | CPU p50 / p95 | GPU p50 / p95 |
| --- | ---: | ---: | ---: | ---: |
| FP32 direct | 1,024 | 3,072 | 0.334 / 0.425 | 0.261 / 0.425 |
| FP32 MDI | 1,024 | 99 | 0.041 / 0.059 | 0.065 / 0.155 |
| FP32 MDI with rejection | 730 | 69 | 0.034 / 0.052 | 0.061 / 0.110 |
| Partitioned FP16 direct | 1,024 | 5,120 | 0.542 / 0.553 | 0.503 / 0.611 |
| Partitioned FP16 MDI | 1,024 | 165 | 0.064 / 0.075 | 0.044 / 0.148 |
| Partitioned FP16 MDI with rejection | 730 | 115 | 0.048 / 0.056 | 0.035 / 0.131 |
| Original FP16 direct | 1,024 | 3,072 | 0.334 / 0.535 | 0.343 / 0.481 |
| Original FP16 MDI | 1,024 | 99 | 0.042 / 0.058 | 0.030 / 0.149 |
| Original FP16 MDI with rejection | 730 | 69 | 0.035 / 0.056 | 0.026 / 0.167 |

CPU covers record upload, any list compilation and upload, clears and
submission. GPU timestamps include starvation between commands. Timer
queries are collected after submission. Scene creation, bound construction
and diagnostic readback are outside the interval. The rejection cut 294
faces per geometry pass here. These numbers do not estimate viewer frame
rate or real occlusion yield. Full-float colour doubles colour storage to
192 bytes per pixel at eight samples. Partitioned half-float keeps 96
bytes per pixel but replays two additional geometry passes. Measure both
with real materials at viewer resolutions before choosing either.

This proof excludes skinning, arbitrary textured materials, glow, depth
spread generation, temporal resolve, composite, depth restoration and
the eligibility rules for other views. Keep sorted alpha, Legacy shadows,
the approved Monarch’s path and the fixed shaders unchanged. A viewer
candidate still needs material coverage, production visibility bounds,
a qualified precision choice and a real mixed-world comparison.
