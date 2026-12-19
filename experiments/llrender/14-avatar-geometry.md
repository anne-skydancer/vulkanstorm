<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Reusing avatar geometry across local shadows

**19 December 2026 · codex/llrender-redesign · experimental viewer**

Open `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-reuse.exe` directly. The ordinary executable enables this path when Stochastic local shadows are active on the GL 4.6 sparse pool. No script, recording mode or new preference is needed. The [startup receipt](evidence/reuse-startup.json) pins the binary, the prior virtual viewer and the 255 protected shader files. Keep the prior viewer available for comparison.

## What changes in the viewer

The [last Monarch’s session](13-virtual-shadows.md#first-in-world-walk) showed a very expensive moving layer after restoring full point-light coverage. Its interval includes traversal, copies and submission gaps. The original viewer already shared joint palettes. A bridge could nevertheless admit the entire wardrobe to a light face touching one corner of the wearer.

1. The [buffer tracker](../../indra/llrender/llriggedrevision.h) gives a rigged buffer a revision after the display thread has uploaded the complete position, weight and 16-bit index streams from its CPU mirror. A pending map hides the revision. An edit to any of these streams changes it. Reallocation, foreign mutation, direct uploads bypassing the mirror, unsupported layouts and table collisions can only remove the optimization. The tracker stores no GL resources. Its four-way table has 16,384 buckets.
2. The [range selector](../../indra/newview/llshadowranges.h) reads each original indexed draw in groups of up to 1,024 triangles. It caches the bind-space bounds for each contributing joint by buffer revision, index offset and count. A small direct-mapped table avoids repeatedly decoding the same vertex inside a group. Every positive fractional weight contributes, even below 0.2. The existing approximate attachment extents cannot certify this rejection.
3. At the first use of a range in the current overlay, transform those boxes with the same packed palette supplied to the shader. Skin weights are normalized and nonnegative. The blended position lies in the enclosing box of the transformed boxes. Share it across light views within this update. A new overlay or a different palette forces a fresh transform. The cache holds no vertex, avatar or palette ownership. The display-owned page pool bounds cold preparation to 2,097,152 index visits per update and stops new entries at a 64 MiB estimated footprint. Eviction checks run every 64 updates.
4. Test the box against the four lateral planes of the actual guarded light projection. Reject only a group wholly outside one common plane. The tolerance uses absolute product sums *before* cancellation in skin, view and projection. A [regression case](proof/shadow_ranges_test.cpp) catches cancellation in both the world-space position and the light plane. No near/far test or lamp-radius shortcut is needed. The 512 × 512 interior, 16-texel guards on each cube edge, filter, lamp selection and fixed-depth restoration remain unchanged.
5. The [draw pool](../../indra/newview/lldrawpool.cpp) emits adjacent surviving spans in their original order. The single-command MDI fallback uses the first surviving draw's vertex limits. The ordinary and batched paths keep the original shaders, winding, state and GPU transform order. Untrusted inputs draw the full original range. Only the scheduled dynamic overlay uses the selector. The independent avatar replay bypasses it. The exhaustive face membership check also avoids distance sorting and a redundant vector copy.

Classic body meshes and rigid attachments still render in full. Retained rigged triangles still execute skinning in each relevant projection. There is no mesh simplification, cached old pose, compute stage, light cap or shadow resolution cut. One separate issue needs investigation before changing transparency coverage. Rigged blends can register as `PASS_ALPHA_RIGGED` while the shadow blend loop reads `PASS_ALPHA` in both passes. This work preserves existing blend admission and assigns no savings to absent draws.

## Measurements

Six earlier complete poses of the followed avatar from the 18:30 room packets, with all nonzero-base-alpha parts treated as opaque in both windings. Includes the full body, rigid attachments and rigged attachments. The replay uses the current guarded view model on this historical scene. It does not reconstruct the subsequent crowded Monarch’s walk. The denominator counts each submission to each light face again.

| Captured views | Faces | Dense triangles | Submitted | Avoided | D32F values checked | Changed |
|---|---:|---:|---:|---:|---:|---:|
| [Point](evidence/reuse-replay.json) | 138 | 70,726,323 | 50,933,245 | 27.99% | 40,839,168 | 0 |
| [Wide and narrow projectors](evidence/reuse-projectors.json) | 123 | 63,390,882 | 44,568,962 | 29.69% | 35,960,832 | 0 |
| Combined | 261 | 134,117,205 | 95,502,207 | 28.79% | 76,800,000 | 0 |

The [compiled replay](proof/reuse_replay.py) compares complete depth arrays and renders the excluded ranges separately. They covered zero texels. All six point results match the earlier dense depth hashes. The 110 wide views include 98 side views. The 13 narrow projections use an unguarded 512 viewport. A separate asymmetric-frustum stress test shifted both axes on all 123 projector faces. Another 35,960,832 values matched with zero discarded coverage.

The [skinning control](proof/reuse_skin.py) reuses the function bodies of `objectSkinV.glsl` and `shadowSkinnedV.glsl` with batched inputs and layered output in memory. It compares its own dense and selected point depths. The historical packets fold the bind shape into the palette and store normalized weights which the harness repacks. The classic body and rigid parts use an identity influence on posed positions for this control. [GPU skinning evidence](evidence/reuse-skin.json) records the shader digests, submission counts, depth hashes and timings separately.

### Cost and group size

In a combined native sweep across the same captured views, 256, 512, 1,024, 2,048 and 65,536 triangles per group eliminated 39.36, 38.94, 38.61, 38.37 and 37.79 million submissions respectively. Median warm selection took 0.684, 0.472, 0.384, 0.336 and 0.308 ms per pose. The selected 1,024 retains 98.1% of the smallest group's rejections while still subdividing large merged draws. CPU and GPU intervals may overlap.

| Native selection, ms per pose | Cold median / p95 | Warm median / p95 |
|---|---:|---:|
| Point lights | 4.799 / 5.205 | 0.243 / 0.324 |
| Projectors | 4.814 / 5.060 | 0.192 / 0.313 |

| GPU replay, ms per pose | Dense median / p95 | Selected median / p95 |
|---|---:|---:|
| GPU skinned points | 0.865 / 1.710 | 0.694 / 1.479 |
| GPU pre-skinned points | 0.810 / 1.314 | 0.667 / 0.960 |
| GPU pre-skinned wide | 0.472 / 1.551 | 0.414 / 1.429 |
| GPU pre-skinned narrow | 0.048 / 0.080 | 0.012 / 0.059 |

GPU queries on the RTX 5070 Ti include a full array clear and one indirect batch, with five warmups and 24 timed repetitions per pose. Native timings include fresh posing and command generation, excluding Python packing and GL calls. The pre-skinned GPU median savings are smaller than CPU selection cost in these isolated trials. No viewer FPS claim follows from these numbers. Live draw setup, materials, alpha testing, transmission, other avatars, fixed work, pose copies and receiver shading still matter.

A [separate reach study](evidence/caster-reach.json) found 3,630 candidate omissions among 20,626 caster-face visits using known bounds. It also found a filtered ray reaching a blocker beyond the nominal lamp radius. The viewer leaves that shortcut disabled because full current attachment bounds and filter support must be guaranteed.

## In-world gate

Allow the crowded room to load, then walk normally through both areas with Stochastic local shadows on. Check the entire avatar including the back, ground contacts, cube seams and projector edges. A repeat route, video and manual timestamps are unnecessary. Exit normally after the walk. The direct viewer writes anonymous aggregate counters every 64 active updates. [The log analyzer](proof/reuse_walk.py) pairs range decisions and coverage with ordinary shadow timings, isolates partial reports and checks for missing or stale updates. The counters cover eligible rigged submissions across all avatars. They do not measure pixel correctness or isolate a particular avatar. Moving performance still needs the in-world check against the 25 FPS floor.

## Reproduction on the existing experimental build tree

The C++ fixture programs use the repository scratch directory. The private pose packets stay local. The MSBuild override uses the matching virtual object layout, recompiles the affected units and links a separate viewer and symbols. The prelogin harness runs one ordinary and two recorded scratch starts. Only the two scratch recordings enable the [real buffer upload fixture](../../indra/newview/render_extract/rigged_probe.h). It uploads two ranges, reuses the rejection, edits one position, then verifies immediate admission.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
foreach ($test in 'shadow_ranges_test','rigged_revision_test','virtual_pages_test','point_grid_test','receiver_test','projector_group_test') {
    g++.exe -std=c++20 -Wall -Wextra -Werror -O2 -Iindra/newview "$p/$test.cpp" -o "$env:TEMP/$test.exe"
    if ($LASTEXITCODE) { throw $test }
    & "$env:TEMP/$test.exe"
    if ($LASTEXITCODE) { throw $test }
}
$walk = 'reports/llrender/observations/20261218-183044-room'
python -B "$p/reuse_replay.py" $walk
python -B "$p/reuse_replay.py" $walk --projectors
python -B "$p/reuse_skin.py" $walk
python -B "$p/reuse_walk.py" --test
python -B "$p/quality_policy_test.py"
python -B "$p/virtual_gpu.py" --verify
python -B "$p/avatar_test.py"
cmake --build build-vc180-m1 --config RelWithDebInfo --target llrender --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false
$props = (Resolve-Path "$p/reuse.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/reuse_check.py" --prelogin
python -B "$p/reuse_check.py"
```
