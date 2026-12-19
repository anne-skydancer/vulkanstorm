<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 27 · Bounded storage for many shadowed lamps

[Design index](README.md) · [Two-light baseline](26-mixed-world.md) · [Pool replay](evidence/lamp-pool.json) · [GPU replay](evidence/lamp-replay.json) · [Wide projectors](evidence/wide-receiver.json)

**Keep every submitted lamp shadowed.** The offline GL 4.6 executor now renders up to eight compatible lights together. A physical slot can serve multiple lamps during a display. The executor submits every reader of the previous lamp before writing the next one. Pressure causes additional draws instead of a visible switch between shadowed and unshadowed illumination.

## What was recorded

Four M1LT streams contain 16,711 displays and 2,377,930 distinct lamp submissions within those displays. They preserve the first submission order, projection record ID, observed sides, aperture and aspect ratio. They omit transforms, caster edits, visibility and lamps for which no face was submitted. Treat a gap or reallocation as a new demand. Never infer a clean cache hit across a gap.

| Lamps per display | Median | p95 | p99 | Peak |
|---|---:|---:|---:|---:|
| All four recordings, including empty displays | 110 | 271 | 288 | 305 |

The [host replay](proof/lamp_pool.py) holds transforms and caster revisions constant so that only arrival, return, aperture and slot pressure can cause work. This models storage churn. Real lighting can change much more often. The 305-lamp display required 1,270 faces, comprising 15 point lamps, 66 narrow projectors, three projectors with three faces and 221 with five faces.

| Fixed slots | Displays over capacity | Extra face draws with eight recycling slots |
|---|---:|---:|
| 256 | 3,741 | 322,785 |
| 288 | 160 | 10,556 |
| 320 | 0 | 0 |

The baseline under these assumptions was 90,424 face draws. At 288 slots, recycling just one slot instead of eight gives 5,761 extra face draws but can require single-lamp batches. The tradeoff depends on the order of the submitted lamps and their slides.

## Execution contracts

* The [allocator](core/lamp_pool.h) reserves resident requests before admitting misses. It keeps whole lamps, never isolated sides of an incompatible projection. On overflow, a bounded set of slots cycles in request order. The remaining requested residents stay protected. A device or policy change invalidates ownership. A failed group cannot be published partially. Before GL submission, an aborted upload can retry the same serial.
* [Shadow history](core/world_history.h) compares transforms, projection axes, coverage revisions, exclusions and old and new caster bounds. A projector rotation invalidates every authored face even if the caller's stamps remain unchanged. A slide-only edit leaves fixed depth intact.
* [Packet execution](gl46/lamp_queue.h) uses one GL owner, a persistent ring for camera, lamp and face constants, fixed D32F arrays and eight reusable moving R32UI slots. Face attachments are created up front. The reduced body and attachments are posed and uploaded once per display. Occupied moving faces are rasterized from that pose. An empty face that already contains clear coverage can stay clear. No previous moving silhouette is used for lighting.
* End a group before reusing a fixed slot, changing slide image or exceeding eight lamps. The two views must have the same ordered shadowed light list. Incompatible input fails before submission. The fixed and moving indices are independent. Per-lamp face coordinates use a 512×512 interior, a 16-texel guard and eight moving coverage samples. The moving receiver still makes four filtered reads. All passes are graphics draws.
* [Lighting](shaders/mixed_world.slang) shades the opaque G-buffer once per group. It composites ordered premultiplied glass over that group's lighting and adds the result to the display. For fixed opacity, source-over is linear in its premultiplied colours. Emission, ambient and output alpha enter only in the first group. An empty light list still draws that first group. This method requires opacity independent of lamp grouping and a fixed glass order. The repeated glass geometry is a remaining expense.
* If the upload ring fills before publication, restore the original stamps, cancel speculative ownership and retry. A regression exhausts a 64 KiB slot with one lamp per block, retries with eight per block and compares the entire output with the ordinary run.

## Wide projectors

The slide coordinates stay in the authored front plane. A wide projector chooses the shadow face from the dominant direction in light space and compares depths along that face. Reject outside-aperture rays before selecting a side. For narrow projections the guard still contributes to the filter. At the 1.05 threshold the CPU packs the chosen projection before rounding to float.

The [receiver control](proof/wide_receiver.py) checks seven layouts, two orientations and 112 draws of 1,023 rays. The fully blocked cases leaked on zero rays. Poisoning missing sides changed zero pixels. Forcing front-only shadows changed 2,304 patterned side rays. Projecting the slide with the selected face depth changed 1,728 oblique rays. The maximum absolute error against the independent pattern reference was 0.0000675 or less.

## Glass range check

The glass programs consume only the resulting light colour. When the original range test rejects the light, they can return zero before the fixed and moving shadow gathers. The deferred programs still evaluate visibility outside the attenuation sphere for their coverage and occlusion outputs. All programs keep the same near-apex check. The range uses the photometric centre, which can differ from the projection apex. Glass opacity and the order of composition stay unchanged.

The native receiver control compares 48 red and green light pairs for a point light and narrow and wide projectors with open and fully blocked maps. The centre is half a unit in front of the apex. A radius of two places the cutoff at an axial depth of 2.5. At that boundary and beyond, the glass specialization returns zero light and neutral visibility. The diagnostic route continues to report blocked samples. The light colours match exactly and both routes agree on visibility inside the sphere.

## Whole-scene comparison

The [native harness](proof/lamp_replay.cpp) first compares the original two-light control. It then uses a public 24-lamp case and a separate stress case with the 305 recorded apertures, six recorded whole-avatar poses, synthetic lamp positions, motion, materials and room geometry. Those recordings came from separate observations. The constructed scene deliberately puts many lights within reach of the wearer.

The reference redraws eligible casters separately for each eye and shades one lamp at a time. Both methods use the same material arithmetic and reduced mesh. The [analysis](proof/lamp_replay.py) checks 1,671,168 pixel locations per comparison across both 256×192 views. It requires exact depth, emission and owner IDs. Grouping changes floating-point summation, so HDR and the four fixed and moving occlusion sums must agree within 0.000008 × (1 + absolute reference). The one-slot public route and unbatched shared route also match the reference bit for bit.

Controls include pose-only movement with stationary cameras, rotation, a slide change, a mask replacement, reversed lamp order, all lights disappearing and returning, fixed and moving bypasses, reversed glass order and all six poses. The return requires all 1,270 faces. Rotation alone requires five. A slide change needs none when the working set fits.

The peak comparison includes 35,836 visible wearer samples, 18,549 from the front and 17,287 from behind. Removing the moving shadow changed HDR at 1,963 avatar locations. Removing fixed shadows changed 899. Each change exceeded 0.0001 in at least one colour channel. The largest HDR disagreement with the independent route was 0.00000620 or less. The maximum absolute difference in the sum of occlusions was 0.000123 or less across 305 lights. Depth and owner comparisons were exact.

With 305 fixed slots the 32 measured displays made zero fixed draws. With 288 slots the executor recycled 17 slots per display and redrew 105 fixed faces. Both issued 39 groups and consumed all 610 requested lamp contributions per display across both views. The guard checks reduced moving faces from 2,540 in the independent control to a mean of 441.2. The reduced pose still uploads once per display in all three cases.

## Measurements

Time 32 translated displays after eight warmups on the RTX 5070 Ti, NVIDIA 621.47. CPU time covers publication, pose preparation and submission. GPU timestamps include the shadow work, detailed vertex transforms, both views, glass and accumulation. Device waits and command starvation can overlap the measurements. Import, source animation, mesh reduction, diagnostic readback and presentation are excluded. Compare the rows within a scene only.

| Scene and method | Fixed slots | Target payload (MiB) | CPU median / p95 (ms) | GPU median / p95 (ms) |
|---|---:|---:|---:|---:|
| 24 lamps, independent | 8 | 131.28 | 4.420 / 4.656 | 4.024 / 4.184 |
| 24 lamps, shared, one per draw | 24 | 239.66 | 1.984 / 2.277 | 1.633 / 1.810 |
| 24 lamps, shared, grouped | 24 | 239.66 | 1.385 / 1.646 | 1.046 / 1.233 |
| 24 lamps, shared, grouped under pressure | 12 | 158.38 | 1.718 / 1.889 | 1.345 / 1.519 |
| 24 lamps, single-slot reuse | 1 | 83.87 | 2.342 / 3.984 | 2.011 / 2.942 |
| 305 lamps, independent | 8 | 131.28 | 57.697 / 58.580 | 56.094 / 56.818 |
| 305 lamps, shared, grouped | 305 | 2,142.99 | 13.820 / 16.590 | 12.173 / 12.382 |
| 305 lamps, shared, grouped under pressure | 288 | 2,027.84 | 14.276 / 14.612 | 12.665 / 12.880 |

Target payload includes the fixed depth bank, eight reusable moving slots, multisample scratch and both view targets. It excludes other images, mesh buffers, ring storage and driver overhead. The pressure and single-slot runs use explicit flush, while the independent and fully resident runs use coherent mapping. The pressure comparison therefore includes both effects.

The reference is deliberately expensive. The observed change combines retained depth, face culling, shared moving results and grouped illumination. Only the public unbatched shared control isolates the effect of grouping. Every measured route uses the glass range check and overlapping lamp footprints. These timings do not measure its incremental savings or predict viewer FPS.

## Compact layer allocation

The [CPU allocator](core/lamp_layers.h) assigns one depth layer per requested slot and face. It first reserves surviving mappings, then fills holes. Repeated uses of the same slot share layers and still require the previous readers to finish before overwrite. An over-budget request leaves the previous mapping intact. Reset the mapping together with the depth history on loss of its contents.

The [standalone test](proof/lamp_layers_test.cpp) checks 12,288 randomized assignments, capacity failure and retry, and 512 displays through the lamp pool. The GPU measurements above still reserve six layers per slot. The peak layout would avoid 560 guarded D32F layers, about 632 MiB, if the GL storage used this mapping.

## Remaining work

The 305-slot test reserves 1,830 layers for 1,270 required faces. Connecting the allocator to GL, conservative receiver bounds, independent view orders, ordinary dynamic meshes, coloured transmission and transparency integration remain open. The current measures exclude the rest of the [viewer](23-cutover.md). Keep the approved Monarch’s executable and its Legacy and fixed shader paths unchanged.

## Reproduction

Run the public checks from the repository root with the [M4 toolchain](25-world.md).

```powershell
$env:RENDER_GL_INCLUDE = (Resolve-Path build-vc180-m1/packages/include).Path
python -B experiments/llrender/proof/mixed_world.py --suite --verify
python -B experiments/llrender/proof/lamp_pool.py --verify
python -B experiments/llrender/proof/wide_receiver.py --verify
python -B experiments/llrender/proof/lamp_replay.py --verify
$env:TEMP = $env:TMP = (Resolve-Path .fixture-tmp/m01).Path
g++ -std=c++20 -Wall -Wextra -Werror -O2 experiments/llrender/proof/lamp_layers_test.cpp -o "$env:TEMP/lamp_layers_test.exe"
if ($LASTEXITCODE -eq 0) { & "$env:TEMP/lamp_layers_test.exe" }
```

For the additional private replay, add `--private` to the pool command and `--room` with the six-pose observation directory to the last command. Both require the four original M1LT streams matching the recorded hashes. Only aggregate observations are stored here. Timings are regenerated during verification.
