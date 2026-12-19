<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 25 · World submission, texture changes and shared lamp depth

[Design index](README.md) · [Migration ledger](23-cutover.md) · [In-world baseline](24-residency.md)

The owner accepted the resident viewer’s visual quality at Monarch’s as the reference for continued work. Preserve the staged binary, its fixed floor and lighting shaders, the Legacy path, avatar self-shadowing and the split between detailed visible geometry and simplified local casters. Preserve 512×512 interiors, eight coverage samples and four filtered reads. The experiments below execute in separate processes. They leave the in-world renderer unchanged.

**M4 is in progress.** The new renderer can prepare a world snapshot for several consumers, choose compatible draws, retain fixed depth across frames and revise only the affected faces when a mask finishes loading. Its CPU tests separate simplified avatar and attachment buffers from the geometry used to draw the wearer. The GL tests exercise different parts of that design. A complete viewer frame still requires the other [world and presentation work](23-cutover.md).

## One submission, multiple consumers

1. [Adapt the input](adapters/world_extract.h). The M1 census uses numeric alpha mode 3 for both ambiguous and emissive data. A legacy material with the independent emissive bit uses solid coverage. Explicit blend keeps priority. The original census interpretation stays available for historical comparisons.
2. [Publish one immutable snapshot](core/scene_lists.h). The display owner joins mesh ranges to object generation, face, color space and current image in [world submission](core/world_submission.h). Reserve the receipt of the actual consuming submission. Hold its bindings through that fence. The strict route waits for unresolved world inputs, including off-camera casters and requested projector textures. Missing HUD data belongs to another output. The live streamer will need smaller independent groups to avoid blocking a whole region during loading.
3. [Build each view](core/world_draws.h). Test an object’s posed bound once against that view’s planes. Retain uncertain or touching bounds. Include water-crossing alpha on both sides for the per-fragment clip. Use the producer’s explicit alpha order when supplied. Centre depth with stable ties is the fallback for the fixture. Only adjacent draws with the same complete layout can merge. Index packing validates signed bases and the whole range before appending.
4. [Plan light work](core/light_work.h). Keep the submitted order of each view. Share fixed producers only under matching policy, identity, projection, face versions and exclusions. Moving work also requires the same pose. The caster list is independent of the eye mask. A single guarded box test produces the requested face mask for each object. Omit the walk entirely on a clean fixed hit.
5. [Bind reduced geometry](core/world_proxy.h). Partition ordinary movers and avatar parts once. The latter have one entry per object, independent of the number of detailed surfaces. The pose producer supplies a separate buffer for the frozen world. A blank range explicitly omits a part. Missing data keeps the moving job pending. A stale snapshot, wrong owner, foreign device or alias of either detailed mesh buffer fails validation. The CPU test covers rigid and rigged attachments, different poses, per-light exclusions, uncertain bounds and several material surfaces on one wearer. It supplies the simplified meshes and does not time fitting or skinning.
6. [Advance shadow history](core/world_history.h) once before [cache submission](core/lamp_plan.h). Use one history for the complete stream of view families and one cache per policy. Compare the prior and current fixed publications once. Carry old and new bounds for changed or removed objects. A published mask or blended image revision can dirty the intersecting faces even when every caller-supplied stamp is unchanged. Solid color changes alone in an existing albedo allocation do not change coverage. Geometry handles and ranges must identify immutable contents. A changed projection, returning lamp, device change or discontinuity forces fresh depth. Only a successful completion publishes a group. Failed in-place work requires repair of the whole lamp.

The [host suite](evidence/world-suite.json) includes 32,768 camera bounds, 196,608 plane comparisons, 215 tangencies and 40,000 guarded lamp boxes. A mask update intersected only the front of one lamp and the right of another, rotated lamp. Unchanged inputs produced zero per-light damage tests. The tests also exercise disappearance, re-entry, exclusions, device changes, eviction, stale recipients and retries.

Four earlier private M1LT recordings contributed **16,711 displays and 2,377,930 lamp submissions**. The files contained 9,491,941 observed face records after grouping. Completing every selected projection required 9,660,658 faces. A synthetic second consumer with reversed order shared all compatible producers. Those recordings contain layout, FOV and aspect information. They cannot establish actual duplicate views, light motion, caster visibility or an FPS gain. The repository stores only file hashes and counts.

## What reached the GPU

The [native replay](proof/world_replay.py) ran on an RTX 5070 Ti with NVIDIA 621.47 in OpenGL 4.6. Its [receipt](evidence/world-replay.json) is separate from the [M3 reference hashes](evidence/scene-replay.json).

* **Indexed scene.** The existing direct commands and the new [world lists](proof/world_fixture.h) matched all 21 frames × two upload modes × 20 diagnostic images. These 840 comparisons include depth, animated geometry, an off-camera shadow caster, alpha, water, selection, HUD and final color. The direct Firestorm subjects keep independent draw lists. The replay uses one packed atlas and palette. Some stages have analytic controls only.
* **Command pressure.** The [GL queue](gl46/raster.h) reserves uniforms first. It writes five-word indexed commands into the same fenced persistent ring, using the command and uniform barriers on explicit flush. An extra 3,277 triangle draws force a 64 KiB slot overflow. Only the affected list falls back to direct calls. Both mappings matched another 840 images. The default remains direct. There is no compute dispatch.
* **Retained point depth.** [Six off-camera cards](proof/world_depth.h) feed two views of one lamp. Each submitted D32F face has a 512×512 interior and a 16-texel guard on each side. The diagnostic reads all six faces after every step, including steps with zero shadow draws. Every texel is checked against an independent ray and card intersection. The two mappings passed **31,961,088 comparisons** at absolute depth tolerance 2 × 10⁻⁷. The tests wait for diagnostics between submissions. They exercise hard depth and masked coverage. Filtered receivers, avatar appearance and colored transmission have separate controls.

| Submission | Change | Faces rendered | Result |
|---|---|---:|---|
| 1 | Cold lamp | 6 | All six cards block |
| 2 | New mask upload submitted | 0 | Existing opacity stays visible until completion |
| 3 | Mask becomes transparent, solid texel alpha also goes to zero | 1 | Only +X opens |
| 4 | Eye moves | 0 | Retained depths match |
| 5 | Lamp moves 0.375 m, supplied stamps remain unchanged | 6 | New light-space depths match, solids still block |
| 6–7 | Eye moves and another mask upload starts | 0 | Previous mask stays active |
| 8 | Opaque mask arrives and its face is deliberately cleared without drawing | 1 attempted | The diagnostic sees the hole and the cache rejects publication |
| 9 | Same projection and inputs | 6 | The complete lamp is restored before publication |

Across the four eligible scene passes per mapping, 224 individual calls became 82 multi-draw indirect calls. That is a 63.4% reduction in calls for those passes. GPU timestamps in this small scene favored the direct loop.

| Median sum of draw times over eight animation samples | Direct | Indirect |
|---|---:|---:|
| Coherent mapping | 41.744 µs | 46.640 µs |
| Explicit flush | 42.608 µs | 47.568 µs |

The timestamps omit setup, retention checks, readback and reference draws. The comparison establishes correctness under both routes. A decision to enable batching needs larger mixed layouts and CPU submission costs alongside GPU and frame intervals.

## Material response and image publication

The [Slang program](shaders/material_family.slang) imports the shared [material response](shaders/material_response.slang). A [CPU selector](core/material_family.h) chooses the 32 combinations of alpha, specular, normal and rigging flags. The [comparison](proof/material_family.py) rebuilds the reference subjects from Firestorm 7.2.5.81788 at `4ac201fdc56127de27de34567286885f4e75d194`. It checks program requests 57–88 and 320 selector cases, validates generated GLSL 460 and Vulkan-target SPIR-V, and draws both versions on GL.

The [material result](evidence/material-family.json) covers 16,384 fragment locations per path. All 1,536 discards agreed. Maximum absolute error was 5.96 × 10⁻⁸. Reversing the two blended layers changed all 256 pixels, and each order agreed with independent source-over evaluation to 2.98 × 10⁻⁸. The supplied affine pose and unrigged control used exact binary transforms at a 3,576 m origin. Full lighting, production sorting, arbitrary camera tilt, joint decoding, mirrored views and water clipping remain separate. The M3 scene still uses its own shader family.

The [texture stream](core/texture_stream.h) reserves the destination mip range, checks row pitch, rejects stale arrivals and preserves a pinned version until the last reader completes. [Native uploads](evidence/texture-stream.json) exercised three 72-byte persistent PBO slots, RGBA8 and SRGB8_ALPHA8, coherent and explicitly flushed mappings. Four uploads per path crossed ring reuse. All 144 bytes compared per path matched. This is a raw storage test. Sampler conversion, teleports, upload-context choice and contention remain open.

## Performance decisions

Use [the resident trace](evidence/resident-profile.json) for the current viewer and [the proxy trace](evidence/proxy-profile.json) for the earlier build. Fixed local draws averaged 7.815 ms GPU in the resident run and about 10.04 ms in the older run. The broader shadow time included directional and other draws. Of 14,672 resident fixed draws in complete counter blocks, 14,172 were wide projectors and 12,576 involved lamp changes. At least 12,076 met both conditions. That lower bound does not identify a particular projector or prove every redraw necessary.

Resident proxy pose and upload took 6.399 ms CPU. Wearer and crowd geometry accounted for 2.603 and 3.245 ms, including traversal and fitting. Upload took 0.423 ms. Treating the parent as pure skinning would overestimate the benefit of changing the skinning implementation. The lamp CPU scope took 8.079 ms with 3.130 ms in state setup. Stochastic transparency was the largest disjoint GPU category at 15.456 ms. CPU and GPU intervals overlap.

The next integration should consume the world lists with actual mixed materials and light volumes. Compare direct and shared lamp output while retaining the scratch image until the last reader. Measure the state queries avoided, repeated pose work and transparency cost. Continue the [world coverage ledger](23-cutover.md) through PBR, terrain, water, bakes, impostors, probes and mirrors. The visual baseline and moving target of at least 25 FPS, preferably 30–35 FPS, still apply.

## Reproduction

From the repository root on the configured Windows host, the public fixtures need no login or recording. The GL comparison uses the local Firestorm tag, Slang and validator tools, MSVC, MinGW and the viewer’s GL headers. The host checks alone use GCC C++20 and Python 3.10+.

```powershell
$env:RENDER_GL_INCLUDE = (Resolve-Path build-vc180-m1/packages/include).Path
python -B experiments/llrender/proof/world_suite.py --verify --gpu
python -B experiments/llrender/proof/cutover.py --check
```

Omit `--gpu` to run only the host controls. Supply the four original `layouts.bin` paths as positional arguments to verify the additional private replay. The GL material and upload verification compares against the recorded driver receipts. The world replay compares output hashes and invariants while collecting new timings. The suite sets scratch directories under `.fixture-tmp/m01`.
