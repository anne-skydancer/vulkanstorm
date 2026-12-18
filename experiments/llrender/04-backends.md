<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 4 · OpenGL 4.6, Slang and Vulkan

[Design index](README.md) · [Next, point shadows](05-point-shadows.md)

## Device admission

The new path requires a real OpenGL 4.6 **core** context and GLSL 460. Request that profile through the existing Windows and Linux platform adapters. Resolve functions with the actual current context. Query the version, profile and shading language, required entry points, supported formats and framebuffer completeness. A driver advertising a version is insufficient to qualify it. Log a compact decision record with driver, capabilities, selected variants and rejection reason. Keep the existing renderer selectable at startup during migration. A platform unable to create this profile needs a separate support decision before final cutover.

| Facility | Baseline design | Capability-dependent choice |
|---|---|---|
| Objects and attachments | Direct state access, immutable storage, typed array views, named FBOs, explicit load and clear | Query renderability, filtering, dimensions, layers, color outputs, samples and format compatibility. Split pools or passes without dropping required values. |
| Streams | Immutable static arenas, persistent mapped upload ranges with fences, pack buffers, immutable VAO recipes | Query map, UBO and SSBO offset alignments. Use staged copies when frequent mapped reads or writes cost more. |
| Draws | Indexed triangles, instancing, multi-draw indirect for compatible bins | Compare direct draws for small lists. Use indirect count only when compaction pays. No mandatory bindless handles, sparse storage, mesh shaders or subgroup size. |
| Compute | Portable workgroups, bounded storage buffers and images, explicit dependencies | Query group dimensions, count, invocations and shared memory. Split dispatches. Select tested sizes without assuming a vendor wave width. |
| Materials | Sampler objects and bound page sets, compatible texture arrays, per-draw material indices | Check per-stage and combined texture, storage, uniform and image limits. Reduce batch diversity before modifying a material. Use instanced attributes or texture buffers where vertex storage slots are insufficient. |
| Diagnostics | Object labels, debug context and asynchronous queries for qualification | No shipping capture hooks or mandatory synchronous debug callbacks. Cache driver-specific timings outside the interface. |

Use the [OpenGL 4.6 core specification](https://registry.khronos.org/OpenGL/specs/gl/glspec46.core.pdf) for synchronization, buffer storage, limits, framebuffer feedback, drawing and clip control. Optional extensions may add an independently measured path only when the portable behavior remains tested.

### Offscreen device in this branch

The [Windows surface](gl46/context_win32.h) owns its hidden drawable, current core context and per-context function table. Its bootstrap context never draws. Diagnostic runs require a debug context. The non-debug route is tested on recreation. Request reset notification when WGL advertises it. On a reported reset, abandon mapped pointers and outstanding syncs, reject the old epoch and let the host destroy the lost context. The reset test injects the status with a real outstanding pack, then recreates the context. A hardware reset and a viewer surface transition remain outstanding.

The [device](gl46/device.h) admits immutable images, framebuffer attachments and linked programs on the submit thread. Its [handles](core/resources.h) carry a device epoch and an allocation ID. Validate the program ABI before publication. Reject unsupported layouts, uninitialized reads, feedback and budget overruns before drawing. The budget counts requested image, staging and pack bytes including pending retirements. Driver-private allocations and program binaries are outside it. Submit a fullscreen colour pass with a clear or additive load, optionally returning a pack ticket. Readback polling can report pending without writing the destination. Retiring a handle prevents new references immediately. [Fence completion](gl46/timeline.h) releases its storage and planner state.

The initial upload route uses a single submitter with a [three-slot persistent ring](gl46/upload_ring.h). Uniform offsets obey device alignment. Worker-owned source memory can disappear after the copy. A full ring identifies the oldest blocking serial. Poll with zero timeout and wait only for necessary progress under pressure, explicit consumption or shutdown. Explicit flush covers the used range and includes a uniform barrier for the observed mixed UBO and indirect reuse failure. The coherent variant passed without that barrier. See the [repeated trials](evidence/deferred.json). A shared upload context remains an alternative to measure on a texture-heavy teleport before choosing viewer policy.

## Pipeline and packet encoding

A graphics pipeline key includes shader interface and specialization, vertex layout, topology, render formats and sample count, culling and front face, polygon offset, per-target blend/equation/write mask, depth and stencil functions and writes, sample mask, multisample policy, clip distances and sRGB state. Bind the framebuffer, viewport, scissor, resource ranges, sampler set, dynamic uniforms and VAO explicitly. The current context owns the cache of applied state. Invalidate it on any external entry, context switch, epoch transition or compatibility boundary. At pass entry restore the full baseline including pixel-store state and clear masks. Do not query GL to reconstruct it per draw.

A multi-draw range has one pipeline, VAO, index type, binding page and compatible ordering. Each indexed indirect record is **20 bytes**, with `uint32 count` at 0, `uint32 instanceCount` at 4, `uint32 firstIndex` at 8, `int32 baseVertex` at 12 and `uint32 firstInstance` at 16. The buffer offset to the record is bytes. The first index is measured in index elements. Validate both units, signed arithmetic and limits. In the proof the first instance selects an integer page attribute with divisor one. This avoids conflating instance ordinal with base instance or relying on a draw identifier spanning multiple calls.

GLSL sampler array indices must meet the applicable dynamic-uniformity rules. Do not assume arbitrary per-fragment material indices can select opaque samplers. Use a single compatible array texture with varying layer, or batch on a fixed set of sampler bindings and select a legal variant. Never resample incompatible material images just to form an array. Keep an optional, separately qualified bindless route outside the baseline.

## Slang source and build contract

Slang is the only authored shading language in the replacement. Treat generated GLSL as a versioned product. The Slang project documents [limited OpenGL support and different binding namespaces](https://docs.shader-slang.org/en/stable/external/slang/docs/user-guide/09-targets.html) and [specific GLSL limitations and combined samplers](https://docs.shader-slang.org/en/latest/external/slang/docs/user-guide/a2-04-glsl-target-specific.html). The compiler must earn admission for each supported feature.

1. Define modules for coordinates, vertex decode, deformation, coverage and alpha, material decode, lighting response, shadow visibility, environment, post and overlay. Give each pass a narrow entry point. Share deformation and coverage between shadow, mask, picking and color where their observed semantics agree. Maintain numeric CPU references for independently executable algorithms.
2. Generate an explicit manifest with source/import hashes, compiler binary and version, flags, target, stage, entry point, constant set, I/O locations, bindings, access, scalar kinds, offsets, strides, matrix layout, workgroup size, attachment formats and resource classes. Constrain variants to legal combinations. Use data for continuous parameters, compile-time variants for layout or control differences with measured cost. Fail on missing required combinations.
3. Start with one descriptor set and unique logical slots for a portable pass. Reserve ranges by lifetime in the schema. Later Vulkan sets may split by cadence through a generated remap. GL flattens logical slots into its per-kind namespaces. Budget slot numbers as well as counts. No assumptions that the GL and Vulkan binding spaces coincide.
4. Use `std140`-compatible uniform blocks and `std430`-compatible storage records with fixed-width scalar fields. Use aligned four-component vectors or explicit padding at array boundaries. Store host flags as integers. Specify matrix orientation, multiplication order and packing separately. Test a non-symmetric matrix and nonuniform transform through both targets before admitting matrices. The current proof uses no matrix ABI.
5. Compile offline to `glsl_460` with separate vertex, fragment or compute entries and JSON reflection. Reject Vulkan-only layout syntax, unsupported extensions, implicit bindings or mismatched built-ins. Validate with glslang, compile and link in actual GL drivers and compare active interface introspection with the manifest, allowing documented optimized-out fields. No general regex rewriting of emitted code. An unsupported construct changes the Slang module or its typed target wrapper.
6. Compile the same entries directly to SPIR-V, validate for the chosen Vulkan environment and compare decorations and layouts with the same schema. The [runner](proof/run.py) checks the fixture subset including a deliberately broken field offset. Compile success alone cannot establish equal images.
7. Stage generated GLSL, manifest, fallbacks and required assets through Autobuild. Supply reproducible generated artifacts or a pinned host compiler step for clean builds. Verify hashes before packaging. Load only a complete compatible set. Cache GL binaries opportunistically by driver, device, binary format, full source and interface digest. Discard invalid binaries and relink from GLSL. Never carry a binary cache across incompatible contexts or ship the SDK as runtime code.

## Synchronization and the portability boundary

Use an access declaration including earlier and later stages and full ranges. The following table covers common **shader-write** edges. GL entries abbreviate `GL_*_BARRIER_BIT`. Combine needed bits once at the hazard boundary. Vulkan entries describe the intended dependency, including a layout transition where applicable. See [OpenGL section 7.13](https://registry.khronos.org/OpenGL/specs/gl/glspec46.core.pdf) and [Khronos synchronization examples](https://docs.vulkan.org/guide/latest/synchronization_examples.html).

| Next use | GL consumer bit | Vulkan destination stage and access |
|---|---|---|
| Dispatch, draw or count arguments | COMMAND | DRAW_INDIRECT / INDIRECT_COMMAND_READ |
| Vertex or index input | VERTEX_ATTRIB_ARRAY or ELEMENT_ARRAY | VERTEX_INPUT / VERTEX_ATTRIBUTE_READ or INDEX_READ |
| Storage buffer | SHADER_STORAGE | Actual consuming stage / SHADER_STORAGE_READ or WRITE |
| Uniform block | UNIFORM | Actual consuming stage / UNIFORM_READ |
| Sampled image or buffer texture | TEXTURE_FETCH | Actual consuming stage / SHADER_SAMPLED_READ |
| Image load or store | SHADER_IMAGE_ACCESS | Actual consuming stage / SHADER_STORAGE_READ or WRITE |
| Attachment access | FRAMEBUFFER | COLOR_ATTACHMENT_OUTPUT or EARLY and LATE_FRAGMENT_TESTS / applicable attachment access |
| Copy, update or pixel transfer | BUFFER_UPDATE, TEXTURE_UPDATE or PIXEL_BUFFER for the actual operation | TRANSFER / TRANSFER_READ or WRITE |
| CPU reading persistent noncoherent mapping | CLIENT_MAPPED_BUFFER and wait for completion | HOST / HOST_READ, fence wait, invalidate noncoherent range |

For compute writes the Vulkan source includes COMPUTE_SHADER and SHADER_STORAGE_WRITE. A depth attachment producer needs the depth test stages and depth/stencil write access. For normal sequential GL framebuffer writes followed by sampling from a separate pass with no feedback, use ordinary GL ordering. No generic memory barrier is necessary for that transition. Use separate storage for read-modify-write image effects. Neither a barrier nor a fence legalizes an illegal feedback loop. Explicitly handle subsequent writes after old reads, aliasing and previous submissions. Never use `glFinish` at a pass boundary.

**Coordinates.** Use right-handed view space with positive distance along −Z, column-vector mathematics, homogeneous clip Z in [0,w] and reversed depth where validated. GL uses `glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE)`. For finite near n and far f, `z = n(f−d) / [d(f−n)]`, with d the positive axial distance. Reconstruct with `d = nf / [n + z(f−n)]`. Test clear/background, nearest and farthest samples, far-plane equality, oblique clips, mirrors, bias sign, depth resolves and UI separately. Keep forward-depth compatibility views explicit while migrating. Reversing the depth test alone is insufficient.

**Vulkan.** Compile the same graph to explicit command buffers, pipelines, descriptor updates, attachment load/store, layouts, stage/access dependencies and retirement values. Begin with a single graphics-capable queue and binary fences if needed. Add transfer or compute queues only with measured concurrency, ownership transfers and semaphores. Track per-subresource states across frames, acquire and present separately, and rebuild swapchain-dependent views on surface changes. Match the upper-left presentation convention with one explicit viewport transform and test front-face orientation, fragment coordinates, scissors, texture orientation and readback using an asymmetric pattern. See [Vulkan viewport and clipping rules](https://docs.vulkan.org/spec/latest/chapters/vertexpostproc.html).

Use native calls in a C++ backend or ash in a future Rust backend. Each owns its device and allocation destruction. Neither API leaks into feature policy, asset IDs or the frame schema. The original proof uses Vulkan 1.2 compute. The [synchronization2 adapter](vk/synchronization.h) translates physical steps to Vulkan 1.3 image and buffer barriers, keeping the current layout on same-layout dependencies. It has run on NVIDIA and AMD. The final Vulkan version, presentation path and language remain open.
