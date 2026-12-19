<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Human silhouettes and four-read ground shadows

19 December 2026 · Offline Slang and OpenGL 4.6 proof · RTX 5070 Ti, NVIDIA 621.47

## Decision

Use an articulated human shape for an ordinary person's shadow on a known floor plane. Judge the shadow by its pose, proportions, contact, continuity and response to the lamp. The visible avatar, light **received** by the avatar and self-shadowing keep their own detailed geometry. This narrows the [previous 1 mm mesh recommendation](15-split-shadows.md) to work that still needs that detail. No viewer code or packaged shader changed.

For the ground, keep 512 × 512 texels per point-light face, a 16-texel guard on each side, eight samples per texel and four bilinear reads with a soft onset. Use the same filter independent of camera distance. The wider transition is intentional. This is a separate extension to the Firestorm 7.2.5 baseline.

## What the silhouette costs

[Pose reconstruction](proof/coverage_person.py) reads the recorded skeleton and its rigid root, then generates overlapping closed solids for the torso, head, neck, arms, hands, legs and shoes. It skips the creator vertex and index streams. The item transform alone missed a 153.32 mm height correction and differed from the animated root by 1.37–11.04 degrees. The upper and lower classic body palettes agree on the root. Across the six poses the maximum difference between the lowest proxy sole and classic body was 1.32 mm. The ground test uses the lowest point of the entire outfit, which can be lower.

[Six-pose replay](proof/coverage_avatar.py) · [Results and per-pose timings](evidence/coverage-avatar.json)

| Ground test | Original caster | Joint-driven caster |
| --- | ---: | ---: |
| Mean triangles in a pose | 513,572 | 3,720 |
| Triangles submitted across the replay | 43,571,595 | 487,320 |
| Intersection over union with full-mesh point rays | 97.65% | 87.36% |
| Predicted area / reference area | 99.97% | 91.05% |
| Reference shadow retained within 10 cm of either sole centre | 94.83% | 85.23% |
| Per-pose median raster time for the selected lamp | 0.056–0.090 ms | 0.0076–0.0091 ms |

The figure casts onto a 4 m square 1 mm below its lowest referenced vertex. The full baseline treats all nonzero base alpha triangles as opaque, both windings. The test covers all six captured poses of one avatar. The submission counts include all 86 lamp and pose observations, with 4,683,716 eligible face queries. The full mesh has its existing spatial rejection. The whole proxy draws on each requested face. The 98.88% drop in submissions includes that difference. The quality rows use 2,958,651 queries inside the spherical range across 73 observations. Comparing both meshes with the same filter gives 87.92% overlap.

The replay measures the whole projected silhouette. The extra sole check catches a sliding or detached contact that a good area score can hide. Near-foot retention dropped to 72.26% in the weakest pose. The closest sole was 1.8–13.7 mm above the test surface. The generic body loses hair volume, accessories and clothing. It has fixed girths. It needs a reliable height and foot anchor, and the renderer should retain a detailed caster for missing poses and incompatible shapes. The proxy has no acceptance evidence for non-human avatars.

Each timed lamp had the most blocked in-range ground receivers for its pose. The trials used preposed vertices, six warmups and 16 measured GPU intervals. The separate full six-face resolve alone took about 0.028 ms on these poses. Building the Python shape, uploading it, lighting and running the viewer are outside the raster measurement. No crowd FPS follows from these numbers.

## Edge construction

[Slang](proof/coverage.slang) · [GL harness](proof/coverage_gpu.py) · [Comparison](proof/coverage_compare.py) · [Measurements](evidence/coverage.json)

1. Rasterize opaque casters with fixed-location 4× or 8× D32F MSAA, reversed depth and both windings. Read actual sample positions from the driver. This path uses no compute dispatch.
2. Resolve against the particular receiving plane, biased 1 mm vertically toward the light for floor tests. Evaluate the projected plane at **each** sample. Keep the blocked and valid fractions in RG16F. Drop out-of-range samples and renormalize after filtering. A single depth for a whole footprint can produce false shadows on steep surfaces.
3. Reconstruct coverage with the positive cubic B-spline factorization from [Sigg and Hadwiger, GPU Gems 2, chapter 20](https://developer.nvidia.com/gpugems/gpugems2/part-iii-high-quality-rendering/chapter-20-fast-third-order-texture-filtering). Two hardware-linear reads per axis give four bilinear reads for a 4 × 4 footprint. The shader build counts the generated GLSL texture operations. The eight depth fetches happen during map resolution, separately from the receiver's four reads.
4. For shadow fraction `c`, set `t = clamp(8c, 0, 1)` and return visibility `1 - c*t*(2-t)`. The first eighth joins with a continuous slope. Maximum change is 1/54 of incident light. The midpoint and both endpoints stay fixed.

A request invalidates publication. Only a fresh draw and successful resolve on the owning GL stream publish the requested generation. The proof uses immutable per-lamp descriptors and tests skipped publication, owner reassignment, stale revisions, wrong layer and off-plane receivers. An invalid query signals failure. A live implementation must use the current general depth path for unrelated receivers. A resolved floor mask cannot shade an avatar, a wall or a second floor.

| Samples / reads | Two figure views, centre errors | Recorded floor, centre errors | Floor edge mean absolute error vs disk | Floor queries at 10–90% visibility |
| --- | ---: | ---: | ---: | ---: |
| 4 / 1 | 1,079 | 12,302 | 12.47 pp | 158,635 |
| 4 / 4 | 1,018 | 12,304 | 15.19 pp | 199,118 |
| 8 / 1 | 935 | 10,521 | 12.49 pp | 158,885 |
| 8 / 4 | 837 | 10,268 | 15.22 pp | 200,448 |
| 8 / 4 with gentle onset | 837 | 10,268 | 15.08 pp | 199,136 |

The [two views](proof/coverage_fixture.py) show the same original, synthetic figure. The [three recorded floor scenes](proof/coverage_room.py) contain 36 lamp observations, 5,221,386 receiver and lamp pairs and 321,565 edge pairs. These are recovered opaque surfaces with incomplete scene geometry. Counts are unweighted by light power and material. A centre error means the 50% visibility decision disagrees with a direct point-light ray, with the same near and endpoint exclusions. Disk visibility is a separate 64-ray estimate for an 8.05 mm radius source.

Eight samples account for most of the improvement in floor placement. Four reads smooth the beading on arms and broaden the edge. The combined choice reduces floor centre errors by 16.53% but is softer than the small disk estimate and merges some fine gaps. The smooth onset alone makes a small difference. This filter is an artistic choice for plausible antialiasing and does not model variable physical penumbra width.

## Fixed and moving coverage

[Fixed mask](proof/coverage_cache.slang) · [Composition test](proof/coverage_cache.py) · [Fixed evidence](evidence/coverage-cache.json) · [Motion test](proof/coverage_damage.py) · [Update evidence](evidence/coverage-damage.json)

Keep the eight fixed occlusion bits per texel in R8UI. For a current pose, OR its eight bits with the fixed mask **before** counting coverage. Two coincident half shadows stay at 50%. Complementary halves reach 100%. The fixed mask depends on ownership, allocation, static content, projection, receiving plane, bias and ordered sample positions. Rebuild on changes. With six guarded faces the fixed mask takes 1.69 MiB, the published RG16F coverage 6.77 MiB and the reusable 8× scratch depth 54.19 MiB, excluding driver overhead. Scaling this per receiver plane is expensive. Reserve it for dominant planes.

One fixed build and 20 composite updates matched the fresh combined raster bit for bit over 35,512,320 RG16F texels. Independent depth readback checked all 14,204,928 fixed bits. Using the texel centre depth would have misclassified 443,904 samples on the first synthetic sloped layer alone.

For motion, take the union of the previous and current projected bounds per guarded face. Include every dynamic caster affecting the changed region. On exit, restore the previous area even when there is no new area. A synthetic trajectory moves the six recorded poses past a fixed bar and a second stationary human in the dynamic set. Two lamp placements include a cube seam spanning three faces. Two distinct update paths each matched fresh combined renders on all 24,858,624 texels, including guards and removal. This tests map content, without proving perceptual continuity between adjacent projections.

| Lamp | Shared scissor area | Per-face resolve area | Whole update ms | Shared scissor ms | Per-face ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Above | 2.22% | 0.37% | 0.0402 / 0.2931 | 0.0142 / 0.2678 | 0.0178 / 0.2723 |
| Across seam | 69.33% | 2.20% | 0.0439 / 0.1467 | 0.0434 / 0.1281 | 0.0209 / 0.1812 |

Each timing is GPU median / p95 over 147 updates with rotating method order. All timed methods reuse fixed shadows. A shared scissor clips clear, raster and resolve. Per-face strips clip only the resolve and preserve fast full clears. The benchmark includes dynamic raster and mask union, excludes posing, bounds, uploads and lighting, and has noisy tails. The per-face method cuts the seam median in half while its p95 increases. A speed guarantee would require a viewer profile.

## Reproduction

The following tests use the private room packets and earlier point-virtual disk references. Omitting `--record` preserves the stored evidence. The synthetic comparison also works with `--fixture-only` and an empty input directory. Use a separate output directory for that mode.

```powershell
$p = 'experiments/llrender/proof'
$room = 'reports/llrender/observations/20261218-183044-room'
$out = 'reports/llrender/observations/20261219-coverage'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
$env:MPLCONFIGDIR = "$env:TEMP/mpl"
python -B "$p/coverage_person.py" $room
python -B "$p/coverage_compare.py" $room --private $out
python -B "$p/coverage_avatar.py" $room --private $out
python -B "$p/coverage_cache.py"
python -B "$p/coverage_damage.py" $room
python -B "$p/coverage_plot.py" $out
python -B "$p/split_filter.py"
python -B "$p/motion_check.py"
python -B "$p/quality_policy_test.py"
python -B scripts/tests/test_render_path_fixes.py
```

The previous eight generated Slang programs keep their GLSL hashes. The 255-file viewer shader digest remains `b56f5302222d27970057d479f0d63aa6d2ff5709cf620457d8ca9f25b67705ca`. The prototype validates GLSL and SPIR-V, and runs on GL. The current viewer has no new shadow mode. Integration still needs live plane ownership and fallback, bounded memory, pose generation once per frame, alpha handling and in-world testing for foot contact, temporal continuity and frame cost.
