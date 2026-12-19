<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Composite avatar shadows in the viewer

Run `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-composite.exe` directly from its staged directory. The experiment selects itself by executable name on Windows with OpenGL 4.6 and at least 24 fragment texture units. It uses the stochastic local shadow pool. The previous `vulkanstorm-motion.exe` remains in place. No preferences, command file, capture mode or saved credentials are needed to enable the experiment.

This is a visual qualification candidate on `codex/llrender-redesign`. The [offline experiment](17-composite-casters.md) motivated a split by receiver. A point light can cast a simplified silhouette onto the floor while still evaluating the actual current-pose shadow on the wearer's back, clothing, shoes and other avatars. The point-light additions go beyond the Firestorm 7.2.5 baseline. Their controls are the protected motion build for unchanged behaviour and independent coverage reconstruction for the new path.

## What runs

1. The existing shadow scheduler finishes both the fixed and detailed layers. It retains the full pose for self-shadowing and fallback. The adapter records caster identifiers and the same padded spatial bounds, then checks the census again before main-view lighting. A person only needs posing if a resident point face can contain that person. There is no view-dependent reduction of a caster.
2. [Surface ownership](../../indra/newview/llcompositeowner.h) uses D24S8 for the main deferred target, keeping 24 depth bits. A static region-matrix volume draw can write one on depth pass. Other winners write zero. Occlusion queries pause stamping. The pass detaches the stencil attachment and copies the packed image for integer sampling. A separate [geometry query](../../indra/newview/llcompositesupport.h) requires four of five vertical probes to agree within 6 mm on opaque static geometry under the wearer. This bypasses cursor picking. Only positive ownership, a reconstructed height within 14 mm and an upward geometric normal can select the new result. Terrain, other levels, most slopes, active objects and unclassified draws keep the detailed result.
3. [The body](../../indra/newview/llcompositeperson.h) reconstructs the animated skeleton in double precision, including a seated parent. A conventional human body has 3,720 triangles. [Attachments](../../indra/newview/llcompositeattachment.h) add current rigid or skinned surfaces, excluding HUDs. Meshoptimizer selects bind-pose indices once for a loaded mesh face. The live policy targets roughly 1/32 of solid triangles or 1/12 of UV-sensitive triangles per large face, with topology constraints on cards. This differs from the offline area-based budget. A display-thread cache holds up to 16,384 selections and 32 MiB of index arrays. New selections normally process at most 98,304 source triangles per frame, allowing one larger face to make progress. The cache keeps no GL names or poses. The wearer has first access. Posed vertices and the index stream are uploaded once for all eligible point lights.
4. [The pass](../../indra/newview/llcompositepass.h) requires all six faces at the right light pose and the current frame for occupied layers. Both box and fullscreen draws consume the publication immediately. The [Slang stages](proof/viewer_caster.slang) rasterize all six layers with a 512 × 512 interior and a 16-texel guard on each side. Eight hardware sample locations vote per texel. The maximum opacity handles reversed duplicates without extra darkening. Known masks use a cutoff, glTF opaque ignores base alpha, and unavailable alpha retains original geometry in the uncertainty channel. Missing geometry marks the padded caster footprint as uncertain. An invalid bound or a lamp close enough to clip its entry surface keeps the detailed lamp. Bounds never become a visible box shadow.
5. The resolve counts samples between the source and the horizontal receiver plane. Four bilinear reads reconstruct the positive cubic filter with a gentle onset. Any uncertainty in the filtered footprint returns to the detailed lookup. The private point utility combines accepted coverage with **fixed** depth and tint and accepts only static screen-space contact blockers. This avoids applying the detailed avatar shadow twice. Other fragments use the detailed depth, tint and contact march. Projector and sun programs retain their original utility. [Generation](proof/viewer_caster_build.py) checks the source anchors and stages only an additional fragment file. The native raster and resolve are GLSL 460. The viewer assembles the alternate point utility at its normal GLSL 430 version. No compute dispatch was added.

## What has been checked

| Check | Result |
| --- | --- |
| [Build and launch](evidence/composite-startup.json) | Matching binary and PDB, 840 matching-layout objects, prior binary and all 255 shader files pinned, one extra generated fragment. Both isolated launches reached login, exercised native raster, resolve and clear, confirmed owner allocation and exited cleanly. Cold and warm cache runs each had 258 files and zero binary load failures. |
| [Raster](evidence/viewer-caster.json) | RTX 5070 Ti, NVIDIA 621.47. The five synthetic light views of a recorded 8,017-triangle opaque composite covered 224,430 receiver rays. Ten texels differed by one vote against the CPU reference. All 440 unknown texels under solid coverage retained the fallback flag. |
| [Receiver](evidence/viewer-receiver.json) | 26 synthetic cases using the complete original and private point utilities. All 20,224 fallback pixels matched bit for bit. 32,768 selected pixels stayed within 0.000718 absolute RGB error. Tests cover equal-depth self and floor, penumbra, static contact, avatar contact, unknown coverage, tilt, sides, a face tie, opaque depth and separate tint. The four diagnostic buckets agreed with expected counts. |
| Native guards | Six captured body poses in three root configurations. Separate C++ fixtures cover material admission, incomplete and near-clipped casters, post-sort index ranges, light culling and aggregate decoding. The existing sparse atlas fixture checked 66,289,664 depth and tint pairs plus 5,600 filtered samples. The avatar fixture ran 192 frames, including deliberate stale-pose negative controls. |

The tests do not establish the rendered appearance or speed at Monarch's. At this stage the detailed atlas work remains. GPU memory adds about 27.1 MiB for six 8× RG8 layers and 13.55 MiB for their RGBA16F resolve, plus four bytes per screen pixel for the ownership copy and variable geometry buffers. The scratch images are reused across lamps. There is no second persistent lamp atlas. Additional rendering, CPU posing and diagnostic writes can reduce FPS. A future reduction of detailed draws needs proof that no visible self, non-floor or uncertain receiver needs them.

The scalar maximum can underestimate stacked translucent materials. Body proportions approximate a person. The first mesh encounter can build a triangle octree for support or simplify a face. Large horizontal furniture can qualify as a support plane, and the query covers the current region. A changing floor, unknown materials, incomplete outfits or a busy cache can cause switches to detailed shadows. The four-read result is only used on eligible point-lit surfaces. The protected shader digest does not establish in-world visual parity.

## One attended check

Let the scene and outfit load. Walk normally on the main floor at Monarch's and through the problem area. Observe ground edges, foot contact and continuity over the whole avatar, especially the back. A fixed route, timer and recording are unnecessary. Exit normally. The normal viewer log contains anonymous aggregate counters, with no scene packet capture required.

`CompositeGroundV1` summarizes up to 64 eligible lighting passes. `ownPosed`, `ownIncomplete`, `ownDeferred` and `ownLights` distinguish the wearer's construction and actual submissions from other people's. `published` counts lamp draws. `other`, `uncertain`, `clear` and `covered` count one in 64 fragment positions in the shader. The last two confirm real selections, with the last indicating nonzero avatar coverage from any caster. They cannot associate an individual pixel with a particular person. The asynchronous three-buffer readback polls fences with zero timeout and can miss the final partial sample. `triangles` counts source triangles per submitted batch before six-face instancing. CPU submit times and eligible frame intervals are distinct from GPU time. `ShadowWorkV1` covers the original scheduler only. The new pass also has a Tracy GPU zone.

## Developer reproduction

Use the existing staged RelWithDebInfo build and its isolated virtual viewer objects. The startup check uses fresh scratch profiles with automatic login disabled. The recorded geometry file stays private.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
python -B "$p/viewer_caster_build.py"
python -B "$p/viewer_caster_test.py" --geometry reports/llrender/observations/20261219-composite/comp-17.npz
python -B "$p/viewer_receiver_test.py"
python -B "$p/composite_work.py" --test
python -B "$p/shadow_work.py" --test
python -B "$p/composite_check.py"
python -B "$p/virtual_gpu.py" --verify
python -B "$p/avatar_test.py"
python -B "$p/quality_policy_test.py"
python -B "$p/motion_check.py"
python -B scripts/tests/test_render_path_fixes.py
python -B scripts/tests/test_cube_face_basis.py
python -B scripts/tests/test_projector_edge_lookup.py
$props = (Resolve-Path "$p/composite.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$p/composite_startup.py" --prelogin --record
python -B "$p/composite_startup.py"
```

The [body test](proof/composite_person_test.cpp) includes its native build and replay commands. Use `viewer_caster_build.py --write` after a deliberate Slang or bridge change, then rebuild and requalify. For local analysis, pass the completed viewer log path to [composite_work.py](proof/composite_work.py) to read both sets of counters.
