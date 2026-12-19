<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Composite avatar shadow casters

19 December 2026 · Offline GL 4.6 proof · RTX 5070 Ti, NVIDIA 621.47

## Decision and boundary

Use the [articulated body](16-shadow-coverage.md) with reduced attachment meshes for ground shadows. Preserve separate surfaces for alpha-tested geometry. Keep original ownership for blends, missing texture data and ambiguous materials. A body with attachments reads more clearly as the wearer than the body alone, especially when the head profile, loose clothing or shoes extend beyond the skeleton.

The proof keeps the 512 × 512 interior, 16-texel guard, eight depth samples and four bilinear reads with the existing cubic kernel and gentle onset. The Slang build validates GLSL 460 and SPIR-V. Execution uses GL vertex and raster stages without compute dispatches. Point-light shadows remain a renderer extension beyond Firestorm 7.2.5. No viewer binary, shipped shader, user preference, avatar appearance or self-shadow path changed.

The **opaque comparison** measures a silhouette using every surface of nonzero base alpha as solid. The **material tests** exercise actual cutoffs, paired blends and the effect of missing opacity. The final receiver experiment determines where the result can be used without guessing an unknown opacity.

## How a pose becomes a caster

1. [Reconstruct the person](proof/coverage_person.py) from the animated root and current skeleton. The proxy uses 1,910 vertices and 3,720 triangles.
2. [Build per-part index lists](proof/composite_caster.py) for rigid and skinned attachments. The first observation estimates surface area for budget allocation. Apportion up to 6,100 triangles with a small minimum for each part. Run the existing meshoptimizer reducer on **bind positions**. Keep the surviving vertices' UVs, weights and palette indices. Cache local topology by source bytes and quota. Geometry edits or a changed quota select a new recipe.
3. Group identical bind streams only when their current palettes also agree. Preserve every material owner on the shared ranges. In the six recorded poses all 98 duplicate pairs per pose differed in opacity mode or cutoff. [Material tests](proof/composite_material.py) cover owner changes with unchanged geometry. Capture mode 3 is unknown. A PBR mask with a fractional base factor still uses its cutoff.
4. Pack an avatar-relative palette and normalize weights. [One Slang vertex pass](proof/composite_pose.slang) writes local positions into the vertex buffer for the entire pose. The already articulated body passes through identity. A vertex attribute barrier precedes all light draws. [The GL replay](proof/composite_gpu.py) checks this output against independent CPU skinning. The largest coordinate error in the six poses was 0.00012 mm. A new pose invalidates the previous positions. Each lamp owns its coverage.
5. The [material-aware planner](proof/composite_policy.py) uses the cheaper reduction on solid geometry. For measured cutouts it uses topology-preserving reduction with a separate 5,000-triangle target. This reducer may exceed its target. If a part cannot fit, retain its original range. Alpha-sensitive owners never disappear into the opaque duplicate check.

The CPU implementation is a replay harness. It reads entire packets for the references and checks, hashes streams, assembles arrays and prepares the body in Python. Its caches are local to the test. A viewer needs revision-based, bounded asset storage, background creation and a native per-frame palette update. Only the current pose may be published. Keep original geometry available while a recipe is unavailable.

## Six poses and observed lamps

[Replay](proof/composite_eval.py) · [Results](evidence/composite-avatar.json)

| Opaque ground caster | Triangles per pose | Overlap with full centre rays | Near-foot retention | Differences over 50 percentage points vs filtered full |
| --- | ---: | ---: | ---: | ---: |
| Full geometry | 497,639–521,774 | 97.65% | 94.83% | 0 |
| Body alone | 3,720 | 87.36% | 85.23% | 7,145 |
| Body with [fitted volumes](proof/composite_shell.py) | 9,260 | 93.84% | 91.74% | 551 |
| Body with reduced attachment meshes | 8,014–8,017 | 93.71% | 89.41% | 295 |

The six poses of the followed avatar gave 86 lamp observations and 4,683,716 eligible face queries. The quality rows use 2,958,651 queries within spherical range across 73 observations. Overlap is intersection divided by union at the 50% visibility contour. Foot retention is the fraction of reference shadow samples recovered within 10 cm of either projected sole centre. The whole shadow is evaluated independently of this diagnostic.

The fitted volumes have slightly better overlap and foot retention on this outfit. They can fill gaps between unrelated parts. The reduced meshes produce fewer large visibility differences and retain the original independent joints and material bindings. After the first pose, only ten part recipes were rebuilt across the next five.

Across the submitted lamp faces the original spatially culled mesh issued 43,571,595 triangles. The compact opaque caster issued 1,050,098, a 97.59% reduction even drawing it whole on each requested face. This comparison includes distinct culling policies. Selected-lamp median raster intervals ranged from 0.0563–0.0913 ms for the full input and 0.0091–0.0108 ms for the composite. The separate resident-input pose pass measured about 0.0023 ms. CPU work, uploads, query readback, resolve and final lighting are outside those timings. They do not predict viewer FPS.

## Wider coverage

- [Cohort replay](proof/composite_cohort.py) and [evidence](evidence/composite-cohort.json) cover 36 complete observations of 12 avatar keys. Of 532 observations in the selected packets, 426 had incomplete geometry and 70 lacked a required link class. The study deliberately requires a known pose, a body, rigid attachments and rigged attachments. It uses a synthetic lamp and a 6 m test square per pose. These observations include the six followed poses under different test conditions.
- Mean triangles fell from 487,042 to 7,911. Whole-silhouette overlap rose from 75.02% for the generic body to 93.01% for the composite. Every observation improved. Near-foot retention rose from 71.48% to 93.09%. Three observations placed a proxy sole below the test plane, by at most 16.25 mm. The shoe and floor anchor remains a limitation. The six-subject control preserves relative placement on a shared 16 m square. Combined overlap was 92.31%. The union of independently traced subjects matched the combined ray result including 826 overlapping queries.
- [Room replay](proof/composite_floor.py) and [evidence](evidence/composite-floor.json) add the followed avatar to the fixed opaque scene with the actual lamp and floor coordinates. Across 5,221,386 pairs in three snapshots and 36 lamp observations, overlap of the added shadow with filtered full detail rose from 88.15% to 93.57%. Large differences fell from 4,324 to 343. Every cached four-read result matched the fresh combined draw. These are recovered room inputs, with incomplete scene geometry. The test does not reconstruct the subsequent crowded walk.
- [Cache transitions](proof/composite_damage.py) and [evidence](evidence/composite-damage.json) cover attachment arrival, enlargement, removal, return, two overlapping people, cube seams, a near-plane crossing and exit. Dirty updates matched fresh combined rendering on **99,434,496 map texels and 32,370,688 four-read lookups**. Layered updates reduced the overhead-light median from 0.0440 to 0.0217 ms while its p95 rose from 0.0992 to 0.1639 ms. Across a seam the median fell from 0.0535 to 0.0307 ms. Only dynamic raster and fixed-mask composition are timed.

## Material results

[Material census](evidence/composite-material.json) · [Cutout Slang](proof/composite_mask.slang) · [Cutout test](proof/composite_cutout.py) · [Cutout evidence](evidence/composite-cutout.json)

A 767-triangle spatial reduction of the seven recoverable mask surfaces lost 39% of their integrated shadow and left only 53.6% overlap with full masked geometry. These separate surfaces need their own UVs. Sample-qualified interpolation evaluates texture alpha at each of eight depth samples. The GPU control matched all 14,204,928 expected depth samples, including partial pixels, different windings, PBR and legacy UV transforms, and a cutoff boundary. A missing texture with a real token is rejected.

| Requested cutout triangles | Actual | Overlap with original masked surface |
| --- | ---: | ---: |
| 1,000 | 2,893 | 89.39% |
| 2,500 | 3,653 | 92.17% |
| 5,000 | 5,352 | 96.18% |
| 10,000 | 10,097 | 97.40% |

The 5,000 target is an experimental compromise. The 64 × 64 texture swatch, one outfit and one pose only qualify this comparison against the same captured texture. Both controls exclude the paired blend. The visual preview includes native pixels alongside an explicitly marked 6× enlargement.

[Mixed replay](proof/composite_policy.py) · [Mixed results](evidence/composite-policy.json)

The known body, solids and seven masks in the last pose went from **269,576 to 14,537 triangles**. Their filtered ground shadows overlapped by 93.97% over 424,813 in-range receivers. The stream staged positions, indices, materials and swatches once and reused them across 14 lamps. Median / p95 raster time per lamp was 0.0816 / 0.0881 ms full and 0.0083 / 0.0118 ms compact. Each trial submitted six complete faces with six warmups and 16 measurements. This excludes geometry preparation, material upload, pose generation, resolve, lighting and every retained detailed surface.

The final pose still has 89,903 transmitting triangles and 138,160 with unresolved opacity. Retaining those original ranges brings the planned total to **242,600 triangles**. The mixed replay accounts for them but deliberately excludes them from both raster comparisons. A complete lamp still requires these surfaces to contribute at their actual depths. Treating every translucent triangle as solid, dropping a material because it shares another's positions, or silently lighting an unresolved region would invalidate the result.

## Blended hair and receiver isolation

[Material replay](proof/composite_opacity.py) · [GPU pass](proof/composite_interval.py) · [Transmission shader](proof/composite_opacity.slang) · [Receiver shader](proof/composite_receiver.slang) · [Evidence](evidence/composite-opacity.json)

The last pose has seven hair cutouts with seven blended counterparts. For each pair the bind data, pose, UVs, texture and captured pixels, material convention and base factor agree. Evaluate these two effects on the same reduced triangle. At or above the cutoff the sample is blocked. Below it a fraction equal to the sampled alpha is blocked. Of the 89,903 known blended triangles, 60,158 are these paired surfaces, 29,081 have all-zero alpha swatches and 664 have full alpha. The last two classifications apply to this capture only. A coarse swatch cannot authorize skipping a live asset.

The new pass initializes eight reversed depths from the receiving plane using the actual sample locations. Fragments closer to the lamp contribute without updating depth. In this one variable hair stack we compared minimum transmission across cards (repeated coverage is idempotent) against multiplication (all sheets are independent). The former can understate distinct layers and the latter can over-darken flipped duplicates. The two full-detail contours agreed at 99.93% intersection over union when unknowns were clear. Neither model qualifies coloured transmission or arbitrary fabrics.

Known transmission and a separate completeness bit accumulate in RG16F. An unknown surface clears that bit, including where a simplified solid also blocks the same sample. Letting the simplified solid suppress the unknown flag previously admitted receivers whose full geometry left unresolved. The resolve writes two endpoints, valid sample weight and uncertainty to RGBA16F. Four bilinear reads reconstruct all channels together. The original filter is invoked separately only to check accepted answers. In the test, a supplied value stands in for the existing detailed visibility. Unidentified receivers, avatar surfaces even at floor depth, missing geometry, other planes, stale publications and uncertain footprints keep that value unchanged.

- There are 15,201 triangles with usable opacity in the compact draw. The 138,160 unresolved triangles keep their actual coverage for the uncertainty test. That gives **153,361 versus 497,639** total triangles in one pose. All 14 lamps share that pose. Unknown opacity cannot be inferred reliably by carrying texture tokens over from other ticks.
- Both streams rejected the same 18,727 of 424,813 receivers. Of the 406,086 accepted, 883 were shadowed in the full minimum-transmission reference, with 88.93% contour overlap and no visibility error over 50 percentage points. Those counts cover a small part of the actual shadow. Treating every unresolved surface as clear for a diagnostic gives 94.01% overlap and 115 large differences across the whole test. The diagnostic is never published as a fallback.
- [Joint boxes](proof/composite_bounds.py) can conservatively exclude possible intersections without submitting the 138,160 triangles. Projecting 1,412 bind-space joint boxes for 309 parts missed no flagged receiver. It also excluded 14,793 of the 14,920 shadowed samples in the clear-endpoint diagnostic. This shortcut is unsuitable here. Most shadowed samples would still require detailed evaluation.
- Tests cover 192 sample-layer results in both draw orders, 576 protected receivers, an unpublished pose and 8,160 sloped-plane samples bit-identical to the existing cutout and four-read result. The bounds and receiver tests do not draw a second live shadow atlas.

| Scalar transmission test | Triangles | GPU median per lamp | GPU p95 |
| --- | ---: | ---: | ---: |
| Original surfaces | 497,639 | 0.3210 ms | 0.3612 ms |
| Composite with original unresolved geometry | 153,361 | 0.2087 ms | 0.2219 ms |
| Composite with joint box exclusions | 15,201 | 0.1723 ms | 0.1772 ms |

These intervals include depth initialization, material raster and resolve across six guarded faces. They exclude positioning, uploads, final queries, the static scene and the detailed fallback. The last row additionally excludes a median 1.405 ms per lamp for the Python projection and receiver exclusions. The interval proof uses an extra 54.19 MiB reusable RG16F scratch target and a 13.55 MiB RGBA16F publication. Its 35% median reduction for the middle row is a pass measurement only.

## Viewer boundary

The live shadow atlas is shared by the floor and avatar receivers in `LLProjectorShadows::bindAtlas`. Replacing the caster globally would change the already corrected self-shadow result. The offline router consumes an explicit receiver class, a plane identity, coverage completeness and existing visibility. Both box and fullscreen point-light draws still need to supply these values. The next integration needs current alpha sources and receiver ownership in the viewer. A second full atlas drawn alongside the original would retain the original work. No in-world launch is requested for this offline build.

## Reproduction

The commands use the private v3 room packets, existing room disk references, bundled meshoptimizer build, Slang toolchain and the previous offline evidence. Add `--record` to an individual measurement to refresh its anonymised JSON. The default commands preserve recorded timings. Output images and local geometry stay under reports.

```powershell
$p = 'experiments/llrender/proof'
$room = 'reports/llrender/observations/20261218-183044-room'
$out = 'reports/llrender/observations/20261219-composite'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
$env:MPLCONFIGDIR = "$env:TEMP/mpl"
python -B "$p/composite_eval.py" $room --private $out
python -B "$p/composite_cohort.py" $room --private $out
python -B "$p/composite_floor.py" $room --private $out
python -B "$p/composite_damage.py" $out
python -B "$p/composite_material.py" $room --test
python -B "$p/composite_cutout.py" $room --private $out
python -B "$p/composite_policy.py" $room
python -B "$p/composite_opacity.py" $room
python -B "$p/composite_plot.py" $out
python -B "$p/composite_check.py"
python -B "$p/motion_check.py"
python -B "$p/split_filter.py"
python -B "$p/quality_policy_test.py"
python -B scripts/tests/test_render_path_fixes.py
```
