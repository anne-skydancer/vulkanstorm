<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 3 · Frame and image contracts

[Design index](README.md) · [Next, execution and shaders](04-backends.md)

## A view is a request for outputs

The scheduling unit is a pass over versioned resources. A view is a camera, policy, environment and required outputs. Views may share immutable geometry, poses and textures. Sharing writable depth, masks, exposure, temporal history or visibility requires explicit compatible ownership and a dependency. Build a view tree with a recursion budget and cycle rejection. A shadow map is a producer for one light. A probe consumes the last complete probe set and stages a future replacement.

The following order is **a proposed schedule**, subject to observation of Firestorm’s image and interaction behavior. Method names such as `updateCull`, `stateSort`, `renderGeomDeferred`, `renderDeferredLighting`, `renderGeomPostDeferred` and `renderFinalize` locate integration boundaries. They provide no runtime ordering guarantee. The [executable graph](evidence/frame.json) describes one enabled combination with VSM and a capture. It deliberately exposes read/write versions even where a backend could fuse passes.

| Group | Reads → produces | Constraints and checks |
|---|---|---|
| uploads, skin | Completed changes and joint palettes → streams and posed vertices | Match revisions. Reuse poses across main, shadow, probe and pick work when the deformation contract is identical. |
| visibility | Frozen spatial proxies, masks, optional previous depth pyramid → draw lists | Respect region, visibility, attachment and camera policy before hardware culling. Preserve uncertain geometry. |
| probeCapture, probeFilter | View-local scene and previous environment set → complete next probe subresources | Never sample a face being written. Filter only complete inputs. No recursion through the main view. |
| directionalAndSpot | Independent light frusta, caster sets and pose → directional and projector maps | Off-camera occluders matter. Keep slots, projection and receiver eligibility independent of ordinary point lights. |
| opaqueMask | Static, rigged, legacy, terrain, tree, PBR and masked draws → depth, material attachments, flags | No blending for cutouts. Reproduce sample coverage and depth behavior. A prepass is optional and pays for itself only if measured. |
| hiz, clusters | Current depth, view geometry and eligible lights → next conservative pyramid and bounded light lists | Avoid a same-frame cycle between visibility and depth. Transparent coverage cannot be inferred solely from opaque depth. |
| request, allocate, pointDepth, publish | Eligible receivers, dirty revisions, immutable old page map and caster bounds → usable shadow pages and table | Optional extension. Unpublished pages are unavailable. [Detailed contract](05-point-shadows.md). |
| ao, light | Material, depth, probes, ambient occlusion, directional, point and projector terms → scene color | Only shadow the associated direct term. Keep reference fullbright, emissive, atmospheric and alpha behavior. |
| skyAndHaze, reflection | Scene depth, environment, lit scene, previous probes and optional screen trace → refractable scene | Keep the sky/background distinction, depth convention, reflection fallback, fog distance and exposure domain explicit. |
| farAlpha, water, nearAlpha | Ordered lists, clip policy, opaque depth, readable scene copy and exclusion mask → complete HDR scene | Split by reference water-side semantics, including underwater camera, horizon crossing, reflection and refraction. Never read and write the same sampled target. |
| meter, post | Scene, depth, prior exposure and effect controls → display-referred world | Separate exposure sampling, tone curve, legacy gamma, glow, depth of field, AA, sharpening and optional post effects. |
| HUD, UI, captureReadback, present | Explicitly chosen world tap, HUD geometry, overlays and policy → composited output, selected tickets and swap | Keep HUD 3D and 2D painter order distinct. Readback before present when required. Hidden UI must stay hidden in captures. |

### Graph compilation

Each pass declares queue preference, view and epoch, pipeline key, typed resource uses with stage, access, aspect, mip, layer and byte range, clear/load/store and resolve decisions, viewport, samples, side effects and optional fallback. A write creates a new logical version. A load-preserving attachment is an explicit read of the previous version and a new result. Forbid undeclared access, uninitialized reads, overlapping ambiguous writers, incompatible framebuffer dimensions, mismatched samples, feedback loops and unbounded view recursion. Report the responsible pass and version.

1. Import externally initialized resources with producer state and completion. Declare outputs including presentation, next histories, required feedback and readback tickets. Prune unreachable work only after rooting side effects.
2. Build producer-to-consumer edges. Add ordering edges for layer composition, shared backing, explicit external effects and write-after-read or write-after-write hazards. Topologically order with stable view and phase tie-breaks. On cycles report the dependency path and fail the plan.
3. Compute conservative lifetimes through the last consumer, resolve or export. Reuse compatible transient storage only for disjoint lifetimes with identical device constraints. Clear or fully overwrite new contents. Never alias imports, active histories, mapped slices, exported surfaces, asynchronous tickets or images still in flight. Add reuse dependencies before lowering synchronization.
4. Lower resource transitions for the backend. Coalesce barriers at the first required point for each distinct consumer class. Derive load/store choices from use. A discard is legal only when all later consumers ignore the contents. Allow a fused lighting or blend sequence only if the resulting visible outputs and required taps are identical.
5. Cache compiled structure by feature mask, graph version, view topology, dimensions, format, samples, capabilities and pipeline layout revisions. Late-bind native generations. Invalidate on any structural change. Per-frame light positions and changing draw counts are data.

The CPU fixture covers 26 passes, 52 internal resource edges, one explicit page publication dependency and a capture-before-present edge. It assigns 27 produced versions to 23 slots using conservative attachment reuse. The fixture treats logical aggregates such as `mrt` as one class and uses a fixed feature set. Slot count is not a VRAM measurement. Production must track subresources, external transitions, in-flight frames and actual sizes.

### Native experiment

The [C++ compiler](core/frame_plan.h) handles a smaller live workload. The [point-light declarations](proof/point_frame.h) deliberately put consumers before producers. Requested terminal passes determine which work survives. Validation covers even unused branches, and explicit ordering edges retain side effects. An immutable plan holds dense pass and input indices and typed edges. [GL lowering](proof/gl_plan.h) maps shader-write edges to consumer barrier bits before the submission loop.

| Request | Compiled work |
|---|---|
| Depth inspection | Prepare indirect draws → raster depth → read depth |
| Benchmark | Prepare indirect draws → raster depth → resolve visibility |
| Complete inspection | Prepare indirect draws → raster depth → resolve visibility → read commands, depth and visibility |

The [logical plan](core/frame_plan.h) uses single-writer names and retains the producer output index. Its [native tests](proof/plan_test.cpp) check pruning, ordered side effects, graph errors and typed edges independently of a driver. The larger Python model remains a design reference.

### Physical resources across frames

The [physical planner](core/resource_plan.h) binds that order to actual allocation IDs and content versions on one ordered queue. Call `plan` to validate a complete set of pass bindings or `step` for one ordered operation. The latter runs in the deferred lighting device. Both keep history beyond the current submission. A new logical name for an overlapping region must still use the same physical ID. Track byte intervals for buffers and layer × mip rectangles for images. Import only initialized regions with an explicit producing access. Rejected bindings leave the committed plan unchanged.

For each covered region keep the last writer, the latest readers by stage and access, and the current layout. A read consumes a specific version. Overwriting it orders against both the writer and any readers. A layout change also orders otherwise independent reads. An additive colour pass requires prior contents and both destination read and write access. Storage becomes reclaimable only after all recorded uses retire. Splitting a view leaves neighbouring regions intact. Matching regions coalesce again.

For example, after fragment sampling a depth pool in frame A, rewriting layers 1 and 2 in frame B requires an execution dependency on those reads and a transition from shader read to depth attachment. Layers 0 and 3 retain their prior contents and layout. [Planner tests](proof/resource_plan_test.cpp) include 512 overlapping updates checked against a dense model. [Vulkan tests](proof/vk_sync_test.cpp) inspect the sampled-to-depth edge and separately run real depth clears, transfers and partial rewrites. Queue family transfers, presentation and aliasing distinct native allocations onto the same memory remain outside this model.

## Visibility and command generation

Use a CPU spatial index for region changes, policy, coarse frustum rejection and a replayable reference list. Maintain per-cell dirty revisions and separate old/new bounds. Break large batches spatially to limit overdraw. Derive a visible key set per view, preserving distant impostors, attachments, parcel exclusions, animated vegetation and particle policy. Build a stable material and geometry bin list. Optionally upload conservative bounds and let compute refine opaque visibility and write indirect commands.

For zero-to-one reversed depth, clear to zero and keep the nearest depth with `GREATER` for ordinary primary coverage. Build a **minimum** hierarchy of those nearest depths, including uncovered samples. For full occlusion every covered texel must be nearer than the closest possible point of the candidate by a conservative margin. Enclose the projected bound, cover all contributing texels at the chosen level and expand for jitter. A zero hole prevents rejection. Near-plane intersections, invalid bounds, new objects, uncertain motion, changed occluders or missing history force visibility. An old depth pyramid is a scheduling hint unless conservatism can be proved. A safe two-step variant draws likely-visible occluders, builds current conservative depth and retests all deferred candidates before final omission. Validate against uncullable IDs and depth.

Use zero-instance records as the simple bounded path. Consider prefix sums and indirect-count compaction for large sparse lists. Keep packet indices stable across compaction, honor hardware command/count limits, split oversized groups and monitor rejected and submitted counts. An overflow reruns the affected bin through a complete fallback. Keep a direct path for small lists and validation.

Opaque sort keys group compatible state and approximate front-to-back depth within legal ranges. Preserve tie order at coplanar surfaces, decals, depth-equal passes and operations with side effects. Water-side partition, true sort distance, rigged group constraints and stable author ordinal precede any alpha batching. Only contiguous, compatible ordered draws may share a command batch. Never globally material-sort hair, glass, additive particles, HUD or UI. Stochastic and order-independent alternatives require independent extension gates.

## Surface and lighting semantics

### Depth agreement between passes

Give all passes that test the same surface a common origin, model-to-eye transform, projection, jitter, clip convention and sample positions. Keep local vertex offsets. Subtract the view anchor from the instance translation in binary64 before narrowing. Mesh batches baked into large absolute float coordinates have already lost detail that a later subtraction cannot restore. Offscreen views and point lights use their own nearby anchors. Compute prior positions with the origin of the prior sample.

Produce one eye-space position, then project that value. Derive clip-space varyings from the resulting clip position. Never fold a large view translation into the projection in binary32. Check the compiled path across depth, opaque, mask, blend, glow and selection. A correct depth prepass needs identical deformation, cutoff, floating-point ordering and sample state for the matching color pass. Use the same rule for a light's caster and its lookup transform in light-relative space.

The [overlay trial](07-proof.md) lost part of a front surface at a submillimetre gap even after splitting the transform. Rebasing removed that loss in this test. None of the tested paths guaranteed an order for exactly coincident planes of different tessellation. Keep author intent, actual separation and depth precision as separate questions. Avoid global polygon offsets or a relaxed test that leaks a hidden sheet. Check opaque depth, alpha coverage and the post-water composite before attributing a wedge to shadow visibility.

### Surface representation

| Family | Required data and behavior |
|---|---|
| Legacy, bump and materials | Texture entry color and alpha, UV transforms and animation, texture generation, normal/bump source, specular, gloss, environment, emissive, fullbright, glow and alpha mode. Preserve distinctions that produce different highlights or fog. |
| glTF and PBR | Base color and factors, tangent basis including negative and mirrored transforms, metallic/roughness channel meaning, occlusion, emissive, texture coordinate set and per-slot transforms, two-sided policy and alpha cutoff. Check missing maps and overrides separately. |
| Avatars | Skin joint count, influence normalization and fallback, baked layers, eyes, hair, attachments and impostor channels. Select vertex skinning for cheap single-use meshes or compute reuse after profiling many views. One deformation recipe drives every pass. |
| Terrain, trees and flexible objects | Preserve layer weights, paint versus height inputs, triplanar and detail scale, water edge, LOD transitions, billboard orientation and animation time. Use conservative animated bounds for both culling and shadows. |
| Alpha and particles | Preserve exact blend factors and equations for RGB and alpha, texture premultiplication convention, depth test/write, glow, soft intersection policy, rigged ordering and destination-alpha use. A mask's texture, LOD, cutoff and UVs must agree wherever the same coverage is intended. |

**Candidate G-buffer.** Start conservatively with linear RGBA8 base/coverage, RGBA16F signed normal and roughness, RGBA8 material factors, RGBA16F emissive and auxiliary value, plus D32F depth. This gives the 24+4 byte sizing example. Do a channel-by-channel representability audit against each observed material before freezing any packing. Add an exact integer flags/material-ID target or an exceptional forward pass where needed. Keep legacy specular tint, fullbright and glow independently recoverable, even when two surfaces have the same base color. Use an explicit coverage flag if a clear depth is ambiguous. Derive positions from the actual inverse projection, viewport and sample position. Velocity, selection IDs and debug buffers are optional outputs with separate allocation. Test low luminance, saturation, precision and silhouettes before compression.

**Lighting.** Separate eligibility and ranking from acceleration. Match the reference set, ordering, attenuation, projector falloff, spotlight clipping and receiver masks first. Preserve legacy and PBR responses independently. Start with a simple per-receiver loop over that ordered set as mathematical control. Partition the view into XY tiles and positive view-depth slices. For perspective use `floor(N log(d/n) / log(f/n))` clamped to valid indices, with explicit handling outside coverage. Use linear slices for orthographic views. Build conservative sphere/frustum lists for point lights and conservative projection bounds for spots. Keep directional lights outside the grid. A count, bounded prefix sum and scatter produce exact ranges. Use deterministic order or stable reordering when accumulation order matters. Reuse the same eligibility for forward receivers with their own depth. Empty opaque tiles may still contain alpha receivers.

An overflow sets a flag, stores no partial answer and evaluates the complete eligible set for affected clusters. Expose peak, percentiles, rejected references, fallback pixels and bytes. For a starting example only, 2560×1440 with 32×32 tiles and 24 slices yields 86,400 cells. Eight-byte headers use 675 KiB. A mean of 24 four-byte references adds 7.91 MiB before scratch storage. Tune against measured density and group occupancy.

For baseline comparisons verify the ordered contributor list and both shadowed spot assignments against [Firestorm 7.2.5](01-oracle.md). A cluster may over-include candidates for conservative culling. Its final contributors, ordering where observable and shadow recipients must agree with the reference. Do not copy the M1 adapter's cluster membership or atlas assignments into that expected result.

The direct sum is conceptually `Σ eligible(i) × response(i) × attenuation(i) × visibility(i)`. Preserve reference operations whose order is nonlinear. Keep indirect probe light, AO, emission and sky outside per-point shadowing. Match each independently before combining. Avoid a change to the appearance of an unshadowed room when enabling the page allocator.

## Auxiliary views, final color and interaction

- **Probes and mirrors.** Give probes their own origin, cube orientation, near/far, exclusions, exposure policy, clip planes and time. Stage a complete version before updating filtering, irradiance, radiance and dependent mips. Guard dynamic hero surfaces against rendering themselves. Reflected cameras reverse handedness. A probe cannot recursively request the main screen or consume the main history.
- **Water and environment.** Evaluate environment once per view at the selected time. Freeze sun and moon direction, haze, clouds, stars, fog and water state. Clip the appropriate side, preserve exclusion and both underwater and above-water alpha behavior. Apply atmospheric attenuation exactly where the reference requires it. Test the crossing itself, with both distant sky and near transparent objects.
- **Post and output.** Keep scene-linear accumulation separate from display-referred output, legacy gamma branches and texture decode. Label each target with primaries, transfer and alpha convention. Derive one encoding decision from the surface, including framebuffer sRGB state. Never apply the display transfer twice. Check exposure reset, fade, glow, tone curve, DoF focus, FXAA and SMAA modes, sharpening, vignette and restriction effects separately. Establish the exact ordering of nonlinear steps with intermediate captures before fusion.
- **UI.** Preserve glyph advances, baseline, bearings, fallback and kerning from the established text service. Key atlas entries by font instance, glyph, size, render mode and scale. Hold atlas pages until all referencing draws retire. Validate monochrome and color glyphs, nested clips and fractional DPI. Draw the HUD with its own camera and lighting policy. Keep screen overlays in stable painter order.
- **Interaction and readback.** Preserve world/HUD/particle hit priorities and geometric ray tests, including face and UV. Integer raster IDs can accelerate a query only when they preserve the exact selection result. Convert coordinates at the surface boundary once. Give preview, offscreen bake, map, 360 face, tiled snapshot, world-only capture, UI capture and final display distinct tap requests. Tiled captures share exposure and global coordinates and need post-kernel guard bands. Copy into bounded pack slots with explicit row pitch and orientation. Deliver after completion and a second policy check. Interactive synchronous picks need a bounded fallback when GPU results are late.
- **Privacy.** Apply visibility restrictions to primary views, shadow casting, offscreen reflections, UI, debug displays and export taps as dictated by policy. A hidden object's silhouette or an old readback is still an information leak. Cancel outstanding captures on policy changes and clear or invalidate dependent history.
