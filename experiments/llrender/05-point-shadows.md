<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 5 · Virtual shadow maps for point lights

[Design index](README.md) · [Next, migration](06-migration.md)

The [native point-page experiment](09-point-quality.md) tests a bounded two-level version of this design. It uses fragment feedback and CPU prioritization on OpenGL, with a shared sampling level for every participating face at a seam. The first viewer integration prevents publication of resized depth at an invented sampling density. The new page filter and animation trials run offscreen.

VSM here means **virtual shadow maps**. The design pages ordinary depth maps and compares depths directly. It needs no variance moments, sparse-texture extension, hardware ray tracing or bindless textures. Six independently addressable projections cover the sphere. The reference mode preserves Firestorm point lighting. Enabling this extension adds one named image change, occlusion of an eligible point light's direct contribution by eligible geometry.

The general technique of receiver-driven pages, caching and six faces for a point source is described in [Epic's public VSM overview](https://dev.epicgames.com/documentation/unreal-engine/virtual-shadow-maps-in-unreal-engine?application_version=5.9). The policy, dimensions, tests and implementation here are independent choices for this viewer.

## The interface worth building first

```text
LightIdentity = (sceneEpoch, slot, generation)
Projection    = (LightIdentity, projectionRevision, face, near, far)
VirtualKey    = (Projection, mip, tileX, tileY, policyDomain)
PhysicalRef   = (pool, layerOrTile, allocationGeneration)
PageEntry     = (VirtualKey, PhysicalRef, contentRevision, state, lastUse)
Visibility    = (rgbTransmission, quality, diagnosticReason)
```

The light loop rejects disabled lights and receivers outside the light's range or projector cone before shadow sampling. These lights contribute zero even when their page tables are missing. For an eligible light the shading call receives the light identity, receiver position relative to the light, geometric normal, receiver footprint, view policy and immutable page table. It returns a finite value in [0,1] per linear colour channel and a quality classification. A disabled shadow has visibility one. Missing data falls back to one with a diagnostic. Both deferred and eligible forward materials call the same visibility function. Apply the result to that light's incident radiance before adding it to the other lights.

Keep three distinct controls. **Disabled** must reproduce reference lighting. **Dense** renders six complete faces and provides an independent shadow reference at matched resolution. **Paged** must match the dense result for identical resident samples. Build dense first. Its tests isolate projection and caster errors from virtual addressing errors. The analytic fixture exercises a controlled subset of the dense comparison. It cannot replace this control for arbitrary scenes.

## Geometry contract

Let `p = receiver − light` in a common origin, `r = length(p)` and `d = max(abs(p))`. Reject nonfinite or zero direction before division. Clip lighting by the existing spherical influence radius. Use dominant-axis projections with fixed world axes for an ordinary point source. A projector retains its own cone, projected texture and shadow path. For a cube face, divide the first two entries below by the third and map from [−1,1] to [0,1].

| Face | Horizontal | Vertical | Axial distance |
|---|---:|---:|---:|
| +X | −z | −y | x |
| −X | z | −y | −x |
| +Y | x | z | y |
| −Y | x | −z | −y |
| +Z | x | −y | z |
| −Z | −x | −y | −z |

Break absolute-value ties X, then Y, then Z. The last texel owns the exact upper edge. For a face of N texels and interior page width P, use `t = min(floor(uv × N), N−1)`, `tile = t div P` and `local = t mod P` per axis. The first implementation uses powers of two with a one-page root. A coarse page is freshly rasterized from the corresponding face frustum or proven equivalent. Averaging depth samples is incorrect.

Use the same finite reversed projection as the camera contract with **axial distance** for raster and comparison. For `k = N/P` pages across a face, crop a homogeneous face coordinate to page q using `xy′ = k × xy + (k − 1 − 2q) × w`. Leave z and w unchanged. Clip hardware primitives in homogeneous space. Raster a full page viewport, clear to zero and keep greater depth. Do not mix radial stored depth and projected receiver depth.

The fixture uses n = 0.05 and f = 16 in scene units. These are test inputs. For shipping choose a documented near exclusion distance and projection per light range, bounded away from zero and tested with thin walls, lamps, a light inside a mesh and geometry crossing the light. A cube near plane excludes a box around the light. For a guaranteed spherical receiver minimum R, set n ≤ R/√3 and handle d ≤ n explicitly. A skipped near caster can still shadow a distant wall. Where the required minimum cannot be represented, reduce n within precision limits or declare the unsupported near case and measure it. Do not infer the visible cutoff from the camera near plane.

## Demand, scheduling and visibility

1. **Select eligible lights.** Keep the same unshadowed list. Rank shadow work by visible influence, receiver coverage, importance, age and expected cost with hysteresis. Reserve complete coarse coverage for admitted lights. If even six current roots cannot be afforded, decline that light's shadow and keep its illumination. Never reinterpret a point emitter as a spotlight.
2. **Discover demand.** Reconstruct opaque receiver positions from the actual view and depth. Intersect the eligible cluster list. Derive a projected texel footprint from neighboring rays or analytic gradients, clamped around discontinuities. Select virtual mip with hysteresis. Include every face and page touched by the filter. Add conservative forward receiver bounds or a cheap coverage pass for hair, particles and glass. Transparent-only tiles require demand even over clear depth. Avoid forcing every cascade, probe and HUD to request point pages.
3. **Compact and budget.** Deduplicate requests by full key with a bounded bitset or sorted list. Count, scan and scatter deterministically. Keep a complete overflow signal. Prioritize dirty roots, missing current receivers and age before new fine detail and prefetch. Cap admission by page bytes, redraws, caster references, CPU preparation and measured GPU time. A limit hit degrades to a current parent or unshadowed light. Prevent starvation and update storms with hysteresis and an age term.
4. **Allocate.** Read the immutable old lookup and construct a pending table. Reuse unchanged valid pages. Reserve free or safely retired physical storage, using copy-on-write for invalidated in-flight versions. Maintain a reverse owner table and a physical generation. Never sample pending work. A GPU-resident allocator can use the completed frame watermark uploaded by the CPU. Initial GL implementations may schedule the previous completed demand on CPU and use current roots for newly visible pixels. No synchronous read of current-frame GPU requests.
5. **Find casters.** Query a light-space index against page frusta expanded by filter support. Traverse off-camera cells and dynamic casters. A primitive crossing the apex or near plane requires conservative clipping or wider traversal. Separate world, avatars, attachments, trees, flexible geometry, alpha masks, glTF blend and emissive geometry by explicit caster policy. Reuse pose and material revisions. Split or retry an overflowing caster list. Publishing an incomplete occluder set produces a light leak.
6. **Render.** Submit compatible indexed indirect bins into D32F pages. Baseline uses named attachments and one viewport per dirty layer. Test layered or tiled submissions later. A GPU-decided schedule needs a bounded predeclared batch, an indexed layer/viewport scheme or delayed CPU scheduling. A GPU count cannot directly drive arbitrary GL framebuffer state changes. Render cleanly from all relevant casters after invalidation. An empty page must still be cleared.
7. **Publish.** Only promote successfully recorded and ordered work for the expected light, scene, policy, content and physical generations. Barrier shader-written metadata before consuming it. Produce a read-only table for lighting. Track last use across all submitted views. A render-complete dependency in the same GPU stream suffices for sampling. A separate completion fence controls later CPU reuse.
8. **Resolve.** Look up the exact tap, then a valid covering ancestor, then a documented unshadowed fallback. Never sample a previous tenant, a half-updated face or last frame's moved light. Filter only after validation. Telemetry counts exact, coarse, missing, stale-rejected and disabled taps separately.

## Correct invalidation

The [moving-avatar reproduction](08-observations.md) adds a deadline at the **point of sampling**. A scheduling decision cannot certify that a layer was drawn. Keep static depth reusable and version dynamic overlays by caster coverage, including the pose, attachments, previous footprint and current footprint. Accept a fine page or coarser ancestor only if its dynamic coverage matches the pose used by the receiver pass. Reserve time for current coarse coverage of visible receivers before spending it on fine detail. A skipped draw leaves the new version unavailable. Reusing the earlier avatar can turn it into a phantom blocker, while omitting every dynamic caster can leak light. Record any missing fallback explicitly. Test that an old caster disappears, a real wall remains and a stationary receiver stays stable when the budget binds for two or three frames.

**Separate camera demand, light visibility and surface appearance.** In a fixed scene, keep one world-space receiver, light, caster set, projection, filter and sampling level fixed. Rotating the camera or holding the view after movement may change the requested pages and the specular response. The depth test for that light and receiver must remain stable. Compare the raw visibility with a dense control before looking at combined lighting. Record the selected face, page, generation, fallback, unshadowed direct term and visibility separately. Repeat with frozen and advancing temporal history.

The [whole-avatar walk](08-observations.md#whole-avatar-walk) shows the cost of accepting a stale dynamic layer. Refreshing the same pose changed over half the opaque avatar on 13 displays. Prioritize a current coarse layer across the complete visible receiver footprint, then refine within the remaining budget. A comparison must cover the whole visible avatar, including attachments and blended surfaces. Keep opaque shadow attribution separate from forward coverage. Report affected area in each direction and temporal reversals, including newly introduced ones. Never use a joint maximum as the acceptance measure. For repeated changes that survive a refresh, separate each lamp's unshadowed term, solid visibility and transmission on the same receivers. A camera crossing a real light boundary can change the first term abruptly.

The [M1 page control](proof/residency.py) now tests both pending and ready pages. Give each issued page job a serial. On any intersecting caster change, retire the pending serial as well as cached content. An unchanged light can still have an obsolete page in flight. Eviction and reissue also supersede earlier serials. Only a completion matching the current pending job may make the page ready. Resource fences still govern physical storage reuse.

| Change | Dirty work |
|---|---|
| Only the camera or nearby ranking changes | Recompute demand. Keep valid resident pages and in-flight work under the same policy. If the requested mip or coverage changes, count that separately from a caster change. |
| Light moves, range or projection changes, slot is reused | Advance projection or identity and invalidate affected faces at every mip. A pure color change generally needs no depth rebuild. |
| Caster moves, teleports, appears, disappears, changes LOD or changes eligibility | Project the union of **old and new** conservative footprints onto all overlapping faces. Expand by filter support. Mark affected fine pages and ancestors. On uncertainty invalidate more. |
| Skin, morph, cloth, vegetation, attached light or animated UV changes | Track deformation and coverage revisions with conservative swept bounds. Include the owner's own avatar and attached geometry. |
| Cutoff, texture mip, UV, bake, texture contents, transparency or sidedness changes | Treat changed coverage as new geometry for shadow validity. A vanished blocker must clear previously covered pixels. |
| Origin, policy or view domain changes | Preserve pages only when light-relative coordinates and eligibility are provably unchanged. Never share across incompatible visibility policies. |
| Table eviction, capacity change, device recreation or late job | Version physical ownership. Retire only after the last consumer. Reject stale publishes and handles even if a slot number repeats. |

A local dirty journal can be built from old and new world-space cell membership. For a crowded room, split static and dynamic contributions only after measuring invalidation rates. With reversed depth, the nearest of two aligned valid opaque or masked layers is their maximum. Neither layer may be stale. Translucent coverage requires its own reference-derived treatment. Rendering the complete page again is the correctness control.

## Opaque and transmitting surfaces

A screen of fabric and an opaque leaf can cover different fractions of a light's footprint. A ray blocked by an opaque surface contributes zero. Every other ray contributes the product of the linear RGB transmissions of the layers between the source and the receiver. Filter those complete contributions with the same non-negative weights for all channels.

```text
V(light, receiver) = sum_i weight_i * clear_i * transmission_i / sum_i weight_i
direct(receiver)   = sum_eligible_lights incident(light, receiver) * V(light, receiver)
```

In the simplest case half the rays are blocked and all the open rays cross a sheet passing 12.5% of the light. The correct result is 6.25%. A depth-tested transmission atlas can contain white on the blocked rays because no sheet was written there. Multiplying the two averages gives 28.125%. The placeholder colour has effectively lit a different ray. Changing that placeholder to black also fails, yielding 3.125%. The visibility test and the colour must describe the **same ray**.

The [Slang experiment](proof/transmission.slang) reuses the point-light basis and the weighted comparison kernel. The point and projector paths may share visibility evaluation. The beam, projected texture, falloff and range belong to the light. Preserve the fast depth-only variant for lights without transmitting casters. Skip additional fetches on fully blocked rays and opaque-only pages.

The proof uses separate pools of 30 depth and 60 optional sheet layers. A sheet page costs 32 KiB at 64 × 64 with RGBA16 UNORM. RGB holds linear transmission and alpha holds axial distance divided by the far distance. At 16 m the distance quantisation step is about 0.244 mm. A page may reference zero, one or two consecutive sheet layers, allocated independently of depth. A single immutable entry publishes their addresses and revisions together. A missing sheet at a texel has unit transmission. A hidden layer behind the receiver cannot tint it.

Two layers are a test bound. The [room replay](08-observations.md#sheet-capacity-on-recovered-room-geometry) rules out treating two as a complete representation. Keep the opaque result valid independently of sheet capacity.

1. Select the finest current depth page. Reject an absent owner, stale stamp, invalid depth address or aliased depth pair. Retry at the common root (flag 1), then signal a missing sample (2) if necessary.
2. Compare the receiver with the nearest solid hit across both partitions. A blocked ray contributes exactly zero. It needs no sheet data.
3. For an open ray use the complete stack of each partition. A page maximum of three requests the per-texel count at the physical **depth** slot. Counts above two lose only that partition's tint at that texel (flag 32). Skip an incomplete stack entirely because atomic order cannot identify the nearest two hits. An invalid tint address also degrades tint. Overlapping storage ranges cannot supply independent factors. No tint fault may demote a valid depth sample.
4. Multiply the remaining factors on the ray, then filter. OR diagnostics over contributing taps. The uploaded [lookup controls](proof/transmission_test.py) have no counter plane, so a marked page there supplies just its solid depth. Their two-light status retains two low nibbles and reports the lights' tint faults in bits 8 and 9.

**Material input.** For a thin sheet the [input contract](proof/sheet_geometry.py) uses `T = (1 − α) + α k C` channel by channel, with coverage α, linear RGB C and an explicit material transmission coefficient k, all in [0,1]. It sets no product default for k. Pair exact opposite triangle windings one for one only within the same identified instance, logical sheet and material, with equal corresponding positions and transmission values. Retain different surfaces at equal depth, repeated same-winding faces and different vertex attributes. Depth proximity alone cannot distinguish a duplicated back face from two real panes. This proof accepts untextured triangles. Textured geometry needs the same identity guarantee including UVs, sampler and coverage state.

### Separating static and moving casters

The [room replay](evidence/page-replay.json) motivates two independently versioned sets. A static page owns a specific set of unchanged casters. A current overlay covers movers, attachments, new arrivals, uncertain materials and anything awaiting promotion. A caster leaving the base dirties its old footprint, even if it is later removed or moves out of range. Its new footprint must appear in the overlay. Transfer ownership only at a version boundary. Counting a transmitting surface in both sets darkens it twice.

The [split lookup](proof/page_split.slang) resolves each ray at the finest common valid mip. Validate both owners, light revisions, independent caster stamps and storage before sampling. The product of the two per-ray contributions equals tracing the union of their surfaces when both sets are complete and disjoint. A nearer opaque hit in either set zeros the whole ray. Filter once after multiplication. If either depth page fails validation, retry both at the parent. A sheet overflow leaves both depths and the other partition's tint intact. Never treat missing moving geometry as empty. A complete, intentionally empty overlay is valid.

For M1SP v1 the [reader](proof/replay.py) retains the recorded render type. The dedicated point-shadow history excludes the two sky pools defined in the [producer's enum](../../indra/newview/lldrawpool.h). The generic journal remains reproducible. Unsupported types, rigged records and contradictory flags stay conservative. The [control-avatar skeleton](../../indra/newview/llcontrolavatar.cpp) drives animated volumes. A future adapter can separate pose from geometry once it can prove complete current coverage of the linkset. Keep unknown coverage explicit until then.

### Current-pose scheduling

The [admission policy](../../indra/newview/llshadowadmission.h) separates updating fixed geometry from admitting a current dynamic layer. The [viewer adapter](../../indra/newview/llprojectorshadows.cpp) collects the caster set once per update. It groups overlapping guarded faces by lamp, including work that used to wait behind a fixed-layer refresh. A fixed draw now publishes the base first. Every dynamic draw reads that same base. A lamp cannot publish a mixture of current and previous avatar poses.

For each lamp, evaluate the padded bounds of the entire self avatar against the authored beam and the range sphere. The latter is centred at the light prim. Estimate incident strength using its maximum linear colour channel and attenuation at the nearest point of the bounds. A padding-only intersection gets one quarter weight. Give an admitted lamp 20% hysteresis, including when a fixed rebuild just cleared its live copy. Rank lights reaching the avatar first, then other shadow casters by light strength and distance. No joint, normal or current view direction can remove a caster from the conservative demand.

The candidate allows 24 faces and up to 144 avatar submissions, enough for one fully populated six-face group. It predicts group cost from observed face times and checks a 4.5 ms soft CPU deadline between groups. The first group can proceed if the deadline has not expired. A group can overrun its prediction. The previous fixed-scene budget and first-fill allowances remain separate. Each rejected, departed or partially drawn group restores previously occupied faces from fixed depth. A failed draw also restores every attempted face. The fixed transmission data stays in place. The scheduling code is opt-in in the experiment.

**Fallback limitation.** This adapter uses the existing atlas sizes. When a group cannot run, fixed depth prevents an old pose from shadowing the new one. It can miss real avatar shadows on the avatar or the room. Report this deficit against a dense same-pose reference and separately count previous-pose leakage. The longer-term virtual path should reserve a current coarse layer for demanded receivers before refinement. The [batched root-face proof](proof/schedule_gpu.slang) exercises this design separately on opaque casters.

The [native stress test](proof/schedule_test.cpp) uses 256 lamps over 2,048 displays, varying masks, priorities, caster counts, failures and validity. It checks all 3,145,728 face states. The [standalone GL test](evidence/schedule-gpu.json) compares dynamic overlays to rebuilding all geometry across 72 root faces at 64 × 64 with 1,179,648 receiver tests per pose. Entry, elbow motion, translation and removal all matched exactly. An old moving layer caused 8,379 false shadows and 8,466 leaks during translation. Rejecting six obsolete pages and rendering their replacements removed all 799 errors in the missing-work control. On the RTX 5070 Ti, median GPU time for this workload was 0.05139 ms with the overlay and 0.11683 ms for a full rebuild. This benchmark uses one moving classic avatar, four fixed bodies, no alpha and no filtering. It excludes the static build, skin-pose generation, output readback and the live viewer.

### Exhaustive current-pose reference

The [budgeted walk](08-observations.md#dynamic-shadow-walk) exposed missing occlusion even when every published dynamic face carried the current frame. The reference mode therefore removes deadlines, face limits, per-face caster truncation and the aggregate caster cap. Predictions cannot veto a valid group. Complete a pending, missing, resized or pose-stale fixed base on an affected face before drawing dynamic casters. Retire a departing layer by restoring fixed depth. Invalid or failed groups retain the rollback rule and fail qualification on visible displays.

The previous renderer skipped the geometry pool dispatch for all dynamic local shadows. That excludes the classic system body even though the rigged attachment batches still run. The [pipeline adapter](../../indra/newview/pipeline.cpp) keeps the original masks during culling and attachment submission. It restricts geometry pool dispatch to avatar and control avatar pools in the dynamic pass and excludes those pools from the fixed pass. Neither change applies to the sun, the earlier experiment or direct launches. The recorder counts actual live caster lists, eligible opaque body dispatches and nonempty joint mesh submissions before the diagnostic redraw.

For comparison, rebuild all placed eligible faces in the same lamp neighbourhoods as the visible avatar. Start each from fixed depth, repeat the caster query and draw the selected bodies and attachments. A vacated face with no casters needs only fixed depth. Compare the projected lamp sums across the full visible opaque silhouette before forward alpha. Use a separate projected rear region as a cross-check. The reference and live draw still share bounds, material logic, fixed geometry, shader code and atlas placement. Agreement can detect omissions by the scheduler but cannot prove that a shared caster rule is correct. The standalone [body and attachment replay](evidence/triangle-replay.json) supplies an independent depth check for one recovered pose.

### Building depth and transmission together

The [page writer](proof/page_build.py) renders light-relative triangles to D32F and two RGBA16 layers per page. Thirty 64 × 64 pages including six roots occupy 2.8125 MiB with the per-texel 32-bit counters, excluding tables and geometry. This fixture reserves the maximum storage even on the depth-only route. Real allocation must account for the occupied layers, concurrent versions and retirement fences.

1. Prepare distinct physical destinations and the receiver's required revisions independently. One queue owns the destinations until publication. Reset counters and clear transmission to white, with owner zero in the pending table. The opaque-only path skips sheet storage and counting.
2. Clear the selected depths to zero and draw opaque geometry with reversed depth. Keep the depth test, disable depth writes and request early fragment tests for the transmitting draws. A sheet behind a nearer solid on the same ray has no visible receiver there. It must consume no storage.
3. In the [fragment stage](proof/page_builder.slang), atomically claim a slot per covered texel. Store linear RGB transmission with the fragment's own axial depth. Layers can arrive in either order. The receiver tests each depth before multiplying. The writer and lookup share the [projection constants and counter address](proof/shadow_math.slang). In a variable-range pool the near and far values must travel with the light revision.
4. After the storage barrier, reduce counts to a maximum per page capped at three and write the stamp. Keep the counter plane alive with the physical slot through the last reader. Opaque-only jobs publish zero and ignore old counters. The final image, storage and texture-fetch barrier precedes any reader. The direct path submits no intermediate host read. Overlapping GPU queues would require separate destinations and synchronization before publication.
5. Invalidate the union of old and new footprints, including roots and attachments. Advance the required revision immediately. A late submission carrying a prior stamp can supply neither a fine sample nor a root. Sample the current root if available, otherwise leave the light unshadowed and count the miss. Missing is a visible quality loss.

The [core path](proof/page_draw.slang) binds one depth layer per page. The optional [layered path](proof/page_array.slang) requires `GL_ARB_shader_viewport_layer_array` and uses an instance per page in each of the clear, opaque and transmitting draws. Both consume the same geometry and table. Measure both on each device. A lower page count alone does not establish a lower frame time.

### Scheduling and physical reuse

The [scheduler](proof/page_updates.py) reserves current roots before allocating any replacement. Otherwise least-recently-used eviction can consume an untouched back face, forcing a six-face rebuild and taking coverage away from another lamp. Rank demand by age, visible sample count and stable key. Reserve the complete group only when the page and work budgets permit it, including the first draw. Spend remaining work on refinement. The model charges one unit per clear and per caster and keeps physical generation, light revision, caster coverage and depth and tint completion together.

The [integrated test](proof/page_build_test.py) drives GL with seven physical slots for one lamp. Six hold roots and two requested fine pages compete for the last slot. Test age, removal and reuse separately from the [many-light pressure cases](evidence/page-updates.json). This is a synchronous submission model. The delayed completion and retirement checks use simulated fence values. Scheduling against live GPU timings, textured cutouts, arbitrary stacks, skinned caster extraction and transition stability at production resolutions remain open.

### Which depth information is sufficient?

The [scalar comparison](proof/opacity_models.py) puts panes at 2 and 5 m. Give the first pane 60% transmission and the second 20%, then exchange the materials. The nearest depth, farthest depth and product are identical in both scenes. A receiver at 4 m must get 60% in the first scene and 20% in the second. **No decoder of those three fields can be correct in both scenes.** At least one answer must miss by at least 20 percentage points. A depth range can still reject the whole stack before the first pane or accept its product beyond the last. Interior receivers need another representation or a fallback.

| Candidate | [Test result](evidence/opacity-models.json) | Design consequence |
|---|---|---|
| One depth and product | In the first scene, applying the entire product at the nearest depth yields 12% at 4 m. Applying it at the farthest yields 100%. | Reject for general surface transmission. |
| Discrete layer depths and RGB | Two stops give the correct plateaus in both orders. A third distinct depth trips overflow. | Keep per-layer samples as the correctness control. A sorted cumulative curve can answer the same queries. |
| Stochastic survival | Behind both panes the expected value is 12%. With 64 independent trials RMS error is 4.06 percentage points. Reusing the same threshold for both panes raises the mean to 20%. | Require independent layer sampling and test temporal noise before adoption. |
| Tapered cosine integral of optical depth | 32 coefficients give 57.98% at 4 m. Over 4,096 positions RMS error is 5.48 percentage points, with about 33 points of peak error near discontinuities. | This finite basis smooths thin surfaces too much in this test. |

These are calculations on one channel and two thin sheets. They establish information loss and numerical error. They supply no GPU cost ranking or verdict on general Fourier or adaptive volumetric shadow maps. Measure occupied layers per page, memory traffic, overflow frequency, disocclusion and total update cost on moving geometry before choosing a production layout.

### A bulb inside the shade

The [Slang caster](proof/shade.slang) draws a two-sided, open cylinder around a point source. The floor is 2 m below the source. A radius of 0.5 m and half-height of 0.625 m put the edge of the opening at a floor radius of 1.6 m. A darker band at absolute heights from 0.30 to 0.375 m projects between 2.67 and 3.33 m. Each ray through the side crosses the fabric once. A ray through either opening carries the original light. A receiver inside the shade has no sheet between it and the source.

The [geometric check](proof/shade.py) intersects the ideal circular cylinder independently at each texel centre. The GPU draws a 512-sided approximation into six complete 128 × 128 faces, 24 independently projected 64 × 64 fine pages and six 64 × 64 roots. Require bitwise agreement between the dense and reassembled fine faces. Compare each resolution to the ideal cylinder within one stored RGBA16 code per channel, including axial depth. In this fixture the light sits at the centre, so each ray has at most one forward exit. Overlapping folds, an offset bulb, animated geometry and layer collisions require further cases.

## Filtering and visual stability

**Keep the depth grid valid through a resize.** The [point-light replay](08-observations.md#point-light-detail-and-resizing) found false bands even on a plane without blockers. The page table must describe where the stored samples were drawn. Track the requested level, allocated rectangle and published sampling level independently. A larger allocation alone changes neither the texel centres nor the available detail.

1. Keep the current coherent version while the replacement is being built, subject to all light, caster, material and pose revisions. If the light or a caster invalidates the old projection, schedule the rebuild or use a valid complete ancestor. Never use an expired version to hide the change.
2. Relocation may copy the native footprint exactly, including its guard. Keep the source grid for projection, bias, receiver comparison and filter radii. Do this for every component of the version, including depth, dynamic overlays and transmission. If shrinking cannot hold the footprint, use an existing coarser version or draw one.
3. Publish new detail only when the replacement and the neighbours required by the filter are ready. Keep the old storage until its final readers retire. A resized nearest copy cannot be published as a new level.
4. Measure demand from the visible receiver footprint in light space. Prioritize visible contours for refinement. A complete low-resolution fallback can still erase a thin shadow. Check the lit floor, occluded floor, thin structures and both sides of a face edge at fixed and changing levels. Track the actual producer grid with each lookup to distinguish under-sampling from a deferred redraw.

**Treat adjacent face resolution as part of the visibility contract.** The [projector experiment](evidence/projector-edge.json) measures a jump across a cube edge even with populated guards. At 4 m the 1024 and 512 faces have 992 and 480 interior texels. Their 1.4 texel minimum radii cover about 11.3 and 23.3 mm respectively. The same ray can switch filter width and bias at a face boundary. A point light has the same adjacency problem on all twelve edges and at all eight corners.

Express the requested footprint in light-space angle or receiver metres. Collect the pages that cover the full footprint across faces, including the blocker search. At a transition compare a common valid mip for the footprint against independent per-tap fallback. Carry the chosen footprint into the bias and the filter on both sides. Retain the last coherent choice through a partial update only while its light and caster epochs remain valid. Include crossed edges, asymmetric residency, a missing neighbour, caster changes and a fixed receiver during promotion. Measure peak visibility jump and displacement of a known straight edge together so that extra blur cannot pass as higher resolution.

Begin with hard shadows, then a bounded manual percentage-closer filter. For each tap offset the face-plane direction, reconstruct its 3D ray, choose the dominant face again, recompute UV and axial comparison depth, and independently resolve its page and mip. Sampling adjacent physical memory at an atlas border is invalid. The fixture uses a 3×3 box with constant receiver radius, which is useful for detecting seams. For oblique receivers intersect the tap ray with a local receiver plane where well conditioned. Clamp grazing cases to a bounded alternative.

The [moving-page resolve](proof/page_resolve.slang) implements the plane comparison. Given a light-relative receiver p and geometric normal N, evaluate axial distance as `dot(N,p) / dot(N,r)` where r is the stored texel-centre ray with unit axial component on its actual face and mip. Reconstruct r **after** any ancestor fallback. Subtract the fixture's 1 mm bias once. The normal is unoriented. The fixture uses two spare single-light query lanes to store the first two components after choosing the upper hemisphere and normalizing the sum of absolute components to one. The paired-light control retains its original layout.

Flag the spherical fallback when the absolute incidence cosine is at most 0.1 or the intersection lies outside half to one and a half times the original comparison distance. These are exploratory limits for the [tilted wall test](evidence/page-build.json). Curved receivers, grazing-angle continuity and bias for thin geometry still need measurements.

**Preserve fractional coordinates through lookup.** Page identity alone cannot guarantee stable visibility. The [fixed receiver trial](evidence/receiver.json) found a one-third visibility jump at the edge of a hole while every shadow depth byte stayed identical. Keep the integer 3 × 3 kernel as an addressing control. Use the [weighted comparison](proof/weighted.slang) as the current full-residency stability control.

For face width N, compute `c = uv × N − 0.5`, `base = floor(c)` and `a = c − base`. The prototype takes the equivalent centred coordinates to preserve precision. For offsets −1, 0, 1, 2 use weights `[1−a, 1, 1, a]` per axis. The products sum to nine. This combines four overlapping 3 × 3 comparison windows using at most 16 distinct samples. Test each depth separately, accumulate visible weights, divide by nine and clamp to [0,1]. Interpolating raw depths across a silhouette would invent blockers.

Demand must include every nonzero sample, even across a face or virtual page. Retain the fractional coordinate independently of the physical layer. The weighted control rejects incomplete support. Before using it with limited residency, test the entire footprint at a common valid coarser level against the per-tap fallback, including mip transitions and eviction during a hold. Record which level each tap used. Camera movement can change demand without changing any light-space depth.

Derive bias in world units from projected texel footprint, geometric slope and precision. Bound it against thin blockers. With reversed depth, moving the comparison toward the light increases the receiver depth value. Recompute the projected value after displacement. Keep geometric and shading normals distinct. Validate self-shadow acne, detached contact, light behind a thin wall, seams, silhouette transitions, empty and missing pages, moving lights and subpixel motion before any soft-shadow enhancement. Do not introduce temporal reuse until history validity is proven. A point light's radius of influence does not define an emitter shape.

## Bounded sizing example

At 2048² texels per face with 128² interiors and no gutters, five levels require `6 × (256 + 64 + 16 + 4 + 1) = 2,046` logical pages per light. D32F costs 64 KiB per physical page. A 1,024-page pool occupies 64 MiB. Six roots cost 384 KiB per admitted light. Sixteen lights reserve 96 roots or 6 MiB, leaving 928 pages before in-flight copies. A 16-byte dense entry table for those 16 lights costs 523,776 bytes per version, excluding ownership, revisions, dirty bits and queues. Two copies double table storage. A 16-byte entry requires indirection for metadata that cannot fit. Query layer limits and partition pools accordingly.

These sizes are starting examples. Select quality from a measured operating curve of visible coverage, root demand, dirty page and caster cost, pressure, seam error and stability. When all lights or avatars move, caching can cease to help. Include a cold-cache traversal and all-dirty stress run. The decision to enable shadows by default requires both image acceptance and the frame-time gates.
