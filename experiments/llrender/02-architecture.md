<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 2 · Architecture and ownership

[Design index](README.md) · [Next, frame and image contracts](03-frame.md)

## Dependency direction

The first native experiment uses C++20 with a standalone build. The proposed integration split puts rendering in `indra/llrender` and viewer policy in `indra/newview`. Those boundaries, language choices and directory names are open to replacement on this branch. Judge them on lifetime safety, observed behavior, portability, development cost and measured throughput.

```text
 mutable viewer                    bounded producer queues
 world, camera, environment        decode, mesh, media, fonts
 tools, UI, appearance             completed bytes + revisions
           │                                    │
           └───────────────┬────────────────────┘
                  seal simulation tick F
                           │
           immutable scene revisions + leases
             ┌─────────────┴────────────────────┐
       view requests                  spatial world census
       visible receivers              old/new caster bounds
       ordered overlays               pose and light revisions
             │                                  │
       page demand ──────────┐        invalidate cached pages
             └───────┬──────┴──────────────────┘
           page selection, caster queries and uploads
                           │
             pass declarations and draw bins
                           │
          graph compiler → resource plan + ordered work
                           │
        ┌──────────────────┴────────────────────┐
        │ GL 4.6 executor today                 │ Vulkan executor later
        │ context, DSA, FBO, VAO, MDI, fences   │ raw Vulkan or ash
        └──────────────────┬────────────────────┘
           present, readback tickets, completion values
                           │
           retire leases and deliver tagged feedback
```

The [M1 experiment](08-observations.md) separates visibility for a particular view from world membership. Build the proposed long-lived spatial index from full producer revisions. Keep the camera and every light as independent clients of that index. Retire a deleted caster only after generating its last dirty footprint. The first implementation replays sampled snapshots to test that contract.

| Proposed module | Owns | Dependency rule |
|---|---|---|
| `newview/render_extract` | Caller adapters, settings snapshot, policies, visibility masks, sort semantics, origin rebasing, resource keys | Only module that can traverse mutable viewer objects. Access occurs on their owning thread. |
| `llrender/scene` | Value types, spatial proxies, immutable page tables, view and packet validation | No window, driver, shader compiler or viewer types. |
| `llrender/features` | Pass declarations, specialized CPU builders, view-local lists, residency demand, history requirements | Depends on scene and graph contracts. No backend calls or mutable viewer callbacks. |
| `llrender/graph` | Versions, dependencies, lifetimes, resource classes, diagnostics, executable plan | Accepts typed uses. Emits abstract work and access edges. |
| `llrender/device` | Capabilities, handle generations, resource descriptions, pipeline schema and submission timeline | Exposes operations at pass or batch granularity. No per-vertex virtual dispatch. |
| `llrender/gl46` | One context owner, native allocations, linked programs, state application, command submission, synchronization and queries | Only rendering implementation allowed to issue GL. Platform context creation stays in the window adapter. |
| `newview/render_output` | Presentation, snapshot encoding, UI callbacks, feedback routing, cancellation | Reads completed tickets and immutable metrics. Cannot mutate an executing frame. |
| Build-time `shaders` | Slang modules, variant definitions, reflection, generators and staged outputs | Can depend on declarative layouts. The installed viewer needs no compiler SDK. |

A compatibility adapter can receive an immediate draw, triangulate quads with the observed winding, capture matrices, material, texture semantics and scissor, and append an ordered packet. It cannot reach into native state or flush the entire pipeline to answer a getter. Keep queries that truly require immediate completion behind a named synchronous boundary with timing and a retirement plan.

## Data contract

Use dense hot arrays for traversal and sparse immutable backing pages for infrequently changing data. A frame references page versions. Never deep-copy the full object graph every tick. Use logical IDs throughout. Byte layout in GPU storage is a separate, validated ABI.

| Record | Minimum contents | Rule |
|---|---|---|
| ResourceRef | Kind, device epoch, slot, generation | Validate all fields at extraction, binding and completion. Quarantine a slot on generation wrap until the epoch can advance safely. |
| SceneSnapshot | Tick, scene and region epochs, double world origin, immutable page references, change journal, policy version | One atomic commit. Freeze all resources used together or retain the last complete compatible set. |
| Instance | Stable object and face IDs, current and previous transform, signed handedness, normal transform, geometry/pose/material refs, visibility and caster flags, old and new world bounds | Bounds cover deformation and animation. A missing previous transform marks a discontinuity. |
| GeometrySlice | Vertex schema, packed stream handles and byte offsets, index width and range, base vertex, topology, bounds, LOD and revision | Checked 64-bit multiplication and addition before narrowing. Reject impossible ranges, invalid joints and nonfinite transforms. |
| Material | Family, alpha mode and cutoff, factors, texture refs and color roles, per-slot UV transforms and samplers, sidedness, emissive, fullbright, glow and shadow coverage policy | Resolve once per material revision. Sampling a newer texture revision requires matching classification and alpha metadata. |
| Pose | Skeleton identity, pose revision, immutable joint transforms, influence schema, previous pose validity, conservative bounds | All views for a tick agree on deformation, including shadows and picking. |
| Light | Stable generation, kind, position, orientation where relevant, range, falloff, linear color, eligibility, projector descriptor, shadow handle and influence bounds | Light intensity and geometric visibility are separate. A shadow miss cannot remove a light. |
| ViewRequest | View family, ID, eye, owner and generation, extent, crop, viewport, clip planes, jittered and unjittered matrices with inverses, environment, exclusions, policy, output and history key | No main-camera defaults leak into probes, HUD, previews, shadow views or tiles. |
| DrawPacket | View, phase, pipeline, material page, stream class, instance range, stable order key, pass-specific constants | An ordered span is an indivisible ordering constraint. Split only at valid transitions. |
| Ticket | Request ID, source version, crop and orientation, row pitch, format, completion value, recipient generation and policy stamp | An obsolete, cancelled or newly restricted recipient never sees stale bytes. |

Use double precision for region-space anchoring. Transform to a common camera-relative origin before conversion to GPU floats. Compute previous positions with their own origin or a compensated origin difference. Use inverse transpose for nonuniform scaling, account for mirrored winding and tangent sign, and classify a singular transform explicitly. On region or origin discontinuities invalidate dependent history and reproject bounds conservatively.

### Minimal execution interface

```text
seal(tick, publishedDeltas, viewRequests) -> SceneSnapshot + LeaseSet
prepare(snapshot, jobs, budget)         -> DrawBins + UploadPlan + DirtySet
declare(snapshot, prepared, views)       -> Passes + RequiredOutputs
compile(passes, imports, capabilities)  -> OrderedPlan | ErrorWithPath
submit(plan, leases, surfaceEpoch)       -> CompletionValue + Tickets
collect(completedValue, currentEpoch)    -> RetireList + DeliveredResults
```

The API carries slices with explicit count, alignment and lifetime. Keep record layouts independent of the C++ standard library and pointer width. A future Rust consumer can decode the same schema with fixed-width fields, checked offsets and generated `repr(C)` layout assertions. A future process boundary would need serialization, validation and ownership transfer. The design requires no new OS subprocess or Rust line.

## One frame in flight through the CPU

1. **Admit changes.** On the viewer thread, drain bounded producer queues at a tick boundary. Match resource generation, request sequence and content revision. Handle destroyed, muted and restricted objects before publishing. Drop obsolete results. Coalesce superseded updates while preserving deletion and previous bounds.
2. **Freeze.** Capture policy, cameras, environment, animation and UI order. Swap immutable pages with release/acquire publication. A worker sees a const snapshot plus a local arena and an explicit cancellation token. No worker follows a live drawable, texture, joint or window pointer.
3. **Build.** Use existing job facilities with coarse ranges by cell, visible chunk or avatar. Run spatial update, view culling, packet emission, pose packing and transfer preparation with declared prerequisites. Avoid jobs per triangle or tiny draw. Merge thread-local bins by immutable ordinal. Keep the serial path for small lists and compare identical results at 1, 2 and N workers.
4. **Budget.** Prioritize main-view correctness, UI and ready uploads. Defer elective probe faces, background uploads and finer shadow pages. Enforce byte, job, time and queue-depth limits. Keep physical visibility conservative under pressure. No dropped alpha draws, skipped restriction checks or silent light truncation.
5. **Execute.** Initially the existing display thread is the GL owner. Prepare the next snapshot in parallel only where dependencies permit. Avoid an extra queued frame of camera latency. Start with two reusable frame slots and at most one submitted frame ahead of the displayed one. Increase slots only after measuring stalls, memory and input latency. A frame slot is storage, not permission to queue unbounded work.
6. **Collect.** Poll the oldest completion values without blocking. Commit completed callbacks on their owning threads. Report queue age, dirty cells, packet counts, occupancy, transfer volume, CPU wait time, GPU intervals and lagged demand with tick IDs.

## Residency, uploads and memory pressure

Separate **asset identity**, **content version**, **resident mip range** and **allocation identity**. Asset decoding, cache policy, media production and font layout remain CPU work. A decode result supplies dimensions, format, compression block geometry, color role, row stride and owned bytes. Validate levels, block alignment, strides, products and final span, including the last partial row. Reject mismatches before mapping or creating a texture.

Use immutable texture storage with explicitly bounded initialized mip ranges. Publish a new view after its upload is ordered before the first consumer. Never expose a half-written mip chain. For a stream shrinking or changing format, allocate a new version and retire the old one after its last use. Keep black, white, flat-normal and missing-image fallbacks distinct by slot and observed behavior. Preserve linear data in masks, normals and material channels. Convert legacy luminance and alpha through explicit channel semantics and swizzles. Preserve compressed texture orientation, wrap, anisotropy when supported and alpha-edge coverage.

Keep static mesh arenas separate from per-frame skinned output, mapped upload slices, indirect buffers, and pack buffers for readback. Coalesce small transfers into aligned ranges. A persistent mapping permits address reuse only after completion. For noncoherent writes flush the modified region on the owning context. Hand off mapped bytes through CPU synchronization before issuing consumers. For coherent writes use the same host publication protocol. A GPU memory barrier alone cannot complete CPU ownership transfer.

**Budget model.** Reserve bytes for persistent textures, geometry, transient targets, shadow pool, probes, stream rings, fallback allocations and in-flight retirement. Compute mip and block-rounded image sizes, array layers, samples and alignment before admitting work. Track committed and retiring bytes and a high-water mark by category. Example at 2560×1440, four single-sample color targets totaling 24 B/pixel plus D32F occupy 98.44 MiB. Two RGBA16F intermediates add 56.25 MiB. This is sizing arithmetic for a candidate layout, excluding driver alignment, history and all other resources. Inspect real allocation and traffic before committing to that layout.

On pressure, deny optional growth, release inactive histories and finished caches, retire unpinned coarse-priority assets, reduce optional work, then request coarser streaming within existing policy. A blocked ring first attempts another free slice, then a bounded spill, then waits on the oldest necessary submission with telemetry. Required work that still cannot fit reports a controlled failure. Never silently reduce feature semantics or write through an in-flight allocation.

## Ownership across resize, shutdown and failure

| Event | Required transition |
|---|---|
| Resize or DPI change | Latch new extent and generation. Suspend zero-area views. Allocate and verify replacement attachments as a set, update projection and UI scale together, invalidate size-dependent histories, retire old generations after the last ticket. |
| Shader reconfiguration | Build and validate an entire compatible program set. Publish at a frame boundary. Retain the prior working set on failure. Invalidate pipelines, caches and histories whose semantic version changed. |
| Worker completion after cancellation | Release its CPU lease exactly once, discard stale output and never run a GPU destructor on the callback thread. |
| Shared GL worker during transition | Inventory every context and caller first. An existing worker may own its own local objects only. Transfer shareable resources by explicit producer fence and flush followed by consumer wait and rebind. Keep VAOs, FBOs, queries and state local. No global pool teardown from a worker. |
| Normal shutdown | Stop admissions and callbacks, cancel and drain jobs while servicing any owner-thread dependency, join producers, finish outstanding tickets or cancel recipients, retire GPU generations on their contexts, release local containers before backing storage, destroy contexts and then the surface. Re-entry is harmless. |
| Context loss | Stop submission, advance the device epoch, abandon dead native names and invalid fences, fail affected tickets, recreate from retained CPU descriptions, invalidate all histories, restore essential UI and fallbacks before world work. Fail clearly if required capability or storage is unavailable. |

The CPU reference tests exercise a subset of lifetime transitions. They cannot establish safe destruction of a live shared-context viewer. A caller and thread audit, failure injection, repeated shutdown and an owner-assisted in-world Release run remain mandatory before that claim.
