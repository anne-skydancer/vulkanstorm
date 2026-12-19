<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 26 · Shared shadows in a mixed world

[Design index](README.md) · [M4 world lists](25-world.md) · [Cutover ledger](23-cutover.md) · [GL results](evidence/mixed-world.json)

**The new GL 4.6 path now renders a small scene end to end offscreen.** Two opposing cameras see legacy materials, PBR surfaces, a moving avatar, attachments, perforated shades and two overlapping panes of glass. One point light and one narrow projector affect the same receivers. The shared path drew fixed geometry only on initial publication, a cutout change and a lamp move. Its outputs matched independently rebuilding the shadows per view. This is a scheduling comparison inside the new renderer. The [resident viewer](24-residency.md) remains the accepted in-world baseline at Monarch’s.

## One display submission

1. [Publish materials](core/mixed_submission.h) with the immutable world. Select the program from family, coverage, rigging and map presence. Keep the shading descriptor separate from the fixed depth dependencies. A new normal or ORM image can change lighting without invalidating lamp depth. Pin every required image through the submission fence, including the projector slide. An unavailable requested image defers this group.
2. [Upload and render](gl46/mixed_queue.h) on one GL owner. A three-slot ring carries RGBA8 uploads and draw uniforms. The fixture tests both coherent mapping and explicit flush. Its preattached targets and shadow arrays reserve 50 MiB of texel payload at two 256×192 views. The device rejects an oversized allocation before creating those images. The charge excludes driver overhead and the separate streaming vertex, index and face-constant buffers.
3. Draw the fixed casters into retained D32F faces. A cutout uses the same rejection function for the G-buffer and the light. The receiver intersects its geometric plane at four neighbouring texel centres, compares each depth and combines the results bilinearly. Blended glass never writes opaque depth.
4. [Pose the reduced body and attachments](proof/mixed_world.cpp) once and upload once per display in both routes. The [moving pass](gl46/moving_depth.h) draws only this geometry for local shadows. It reuses one eight-sample D32F scratch layer and resolves two coverage depths into a separate R32UI array per lamp. Clear unused faces. Keep the results until both cameras have consumed them. Each face has a 512×512 interior and a 16-texel guard on each side.
5. The [Slang program](shaders/mixed_world.slang) shades the full mesh and uses the same moving receiver for world and avatar. It imports the [four-read cubic filter](shaders/cubic_filter.slang), [legacy](shaders/material_response.slang), [PBR](shaders/pbr_response.slang) and [local lighting](shaders/local_response.slang) functions. The runner compares filter arithmetic to the accepted source and checks the emitted gathers. One fullscreen draw per view evaluates both lights. The two transparent surfaces then use ordered premultiplied source-over. All seven entry points compile to GLSL 460 and validate separately as Vulkan 1.2 SPIR-V. Execution here uses GL graphics passes.

## What the tests establish

The [Firestorm PBR comparison](evidence/pbr-family.json) draws the selected subjects from tag `Firestorm_Release_7.2.5.81788` at `4ac201fdc56127de27de34567286885f4e75d194`. It covers events 89–92, 94–95 and 155–158, including mask and scalar shadow coverage, glow, forward material inputs, tangent handedness and animated UV transforms. Across 224 draws and 57,344 sites per path, depth and discard decisions agreed. Maximum absolute error was 2.98 × 10⁻⁷. The [legacy comparison](evidence/material-family.json) covers the 32 program choices separately. These comparisons establish selected material behavior. The mixed lighting composition, virtual shadow extensions and pose simplification require independent controls.

The [moving pass test](evidence/moving-depth.json) checked 10,653,696 packed words exactly and 1,048,576 receiver values to a maximum absolute error of 2.11 × 10⁻⁶. The receiver cases include the caster depth, onset, between layers and behind both layers.

Two errors surfaced during integration.

* At a cube edge, a second rounded aperture check could reject a ray after dominant-axis face selection. The [negative control](evidence/mixed-seam.json) leaked on 648 of 7,808 deliberately selected rays. Relying on face selection and clamping to the guarded interior eliminated all 648 failures. This is a constructed seam test, with no measured incidence in world.
* [Narrow projector culling](core/light_work.h) used the nominal cone while the caster raster covered the guard too. A blocker just outside the cone could disappear from the filter support. The [test](proof/light_work_test.cpp) reproduced this discrepancy at 16 m. The revised test includes all four guarded edges, boxes beyond the guard and an independent 40,000-box comparison.

### Whole-avatar measurements

The [input generator](proof/mixed_inputs.py) supplies a public articulated model and optionally six recorded poses. For the latter it checks capture provenance and complete linked geometry, recentres each pose, uses every nonzero-opacity triangle as opaque and supplies test materials, UVs and reconstructed normals. The source meshes were already posed. This tests coverage, motion and sharing with real geometry in a controlled room. It cannot reproduce the original lighting, fabric transparency or joint evaluation cost.

| Per pose | Public model | Recorded wearer |
|---|---:|---:|
| Detailed body and attachments, triangles | 10,122 | 497,639–521,774 |
| Reduced caster, triangles | 1,888 | 39,282–40,775 |
| Visible front samples across 16 steps | 107,566 | 17,591 |
| Visible rear samples across 16 steps | 116,075 | 16,538 |
| Static visibility comparisons on unchanged world receivers during pose-only steps | 653,488 | 766,342 |

The [analysis](proof/mixed_analysis.py) compares every component bit for bit in nine outputs per view across 16 steps. These include four material outputs, depth, HDR, visibility and the two separate light contributions. Each input and mapping has 288 matching images, or 14,155,776 RGBA locations. The internal geometric normal attachment contributes to lighting but is not read back directly. Coherent and explicitly flushed runs agree. Other controls check camera and pose changes, pending and completed uploads, independent light changes, glass order, glass removal and HDR recomposition.

The original room barely shaded the recorded wearer with fixed geometry. Adding two perforated shades made that part of the test decisive. With pose and camera held constant, the runner disables each shadow source separately. It requires visibility below 0.95 and a resulting increase above 0.001 in at least one linear direct-light channel. Fractional coverage must occur on the avatar from both cameras for every light and shadow source.

| Recorded avatar samples meeting both thresholds | Point | Projector |
|---|---:|---:|
| Fixed casters | 404 | 438 |
| Moving self-shadow | 260 | 243 |

These counts can overlap. They demonstrate that each source changes the lit avatar. Exact agreement between the two scheduling routes cannot establish absolute accuracy of their shared reduced silhouette.

## Submission cost

The direct route draws all eligible room surfaces to every requested face and rebuilds moving shadows per eye. The shared route retains fixed depth, culls guarded faces and shares both lamp results between eyes. Both draw the same visible geometry and use the same reduced stream. Over the 16 diagnostic displays, fixed face renders fell from 224 to 18 and fixed draw calls from 896 to 46. The shared path rendered seven cold faces, five after replacing the mask and six after moving the point lamp. Moving lamp jobs fell from four to two per display. No pose is reused across displays.

For the timed sequence, translate the final pose through the room, warm up for 16 displays and measure 64 more. The shared path submitted **zero fixed draws** in that interval. Both views still receive the current moving shadows. CPU time covers publication, reduced pose preparation and submission. GPU timestamps enclose reduced upload, shadow and camera commands. They overlap with CPU work. Readbacks and query collection follow the final submission. The last in-flight display also matched byte for byte. Neither mapping needed a ring reuse wait.

| Input and mapping | CPU median, direct → shared (ms) | GPU median, direct → shared (ms) | GPU p95, direct → shared (ms) |
|---|---:|---:|---:|
| Public, coherent | 0.644 → 0.477 | 0.345 → 0.152 | 0.489 → 0.154 |
| Public, explicit flush | 0.624 → 0.453 | 0.340 → 0.152 | 0.412 → 0.154 |
| Recorded, coherent | 1.064 → 0.867 | 0.429 → 0.227 | 0.446 → 0.229 |
| Recorded, explicit flush | 1.005 → 0.872 | 0.426 → 0.227 | 0.451 → 0.229 |

These are single-host observations on an RTX 5070 Ti, NVIDIA 621.47. The timed interval excludes recording import, simplification, source animation, mesh replacement, presentation and crowd traversal. Both routes use the [glass range check](27-lamp-batches.md). These timings compare shadow scheduling and do not isolate the cost of that check. There is no viewer FPS estimate.

## Remaining integration

This comparison uses two views, one point light and one narrow projector with a slide. It uses full physical face arrays, pretransformed room geometry, a two-joint fixture palette, one UV stream, a small ambient term and direct local lighting. The [bounded lamp replay](27-lamp-batches.md) extends it to groups of lights and rotating wide projectors. These timings were collected again after the extension. The public image hash remains unchanged. General moving objects, light volumes, coloured transmission, bakes, impostors, water, environment passes and explicit resource transitions still need integration. Keep the [viewer cutover and legacy GL replacement](23-cutover.md) gates open.

## Reproduction

The public control runs on the configured Windows host with the local Firestorm tag, viewer packages including meshoptimizer, MSVC, MinGW, Python with NumPy, Slang and shader validators. From the repository root run

```powershell
$env:RENDER_GL_INCLUDE = (Resolve-Path build-vc180-m1/packages/include).Path
python -B experiments/llrender/proof/mixed_world.py --suite --verify
```

Omit `--suite` for the integrated comparison alone. Supply `--room` with the original six-pose observation directory for the optional recorded control. The runner works under `.fixture-tmp/m01`. Verification compares deterministic results and source hashes while collecting new timings. Only aggregate recorded results go into the repository.
