<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 35 · Mesh pipeline: resident meshes, records and drawing

[Design index](README.md) · [Data contract](02-architecture.md#data-contract) · [Mesh construction](32-mesh-construction.md) · [Static arena](31-static-arena.md) · [Transparency workload](29-alpha-work.md)

**Status, 20 December 2026.** The owner decided that the mesh redesign belongs in this renderer, as its mesh store and its world input. [The offline vertex comparison](37-mesh-vertex.md) covers generated faces. [The offline store](39-mesh-store.md) passed the 2,000-face comparison using the production tangent repair. [Current placement and selective records](44-current-records.md) run beside the existing renderer. Line links refer to `0aea79bbf49`.

## The problem

The [world adapter](../../indra/newview/render_extract/m5_world.cpp#L207) builds its draws from `LLDrawInfo` and reads positions and indices from the [CPU mirrors of `LLVertexBuffer`](../../indra/newview/render_extract/m5_world.cpp#L66). Those are the finished product of the old pipeline. The [arena](core/mesh_arena.h) therefore stores geometry that has already been transformed, and compares its bytes on every sample to find out whether it changed. The old code still decides what can be shared, grouped and drawn.

The old pipeline writes object state into vertices. [`getGeometryVolume`](../../indra/newview/llface.cpp#L1298) bakes the transform, colour, glow and texture coordinates into every vertex. Changing any of them means converting and uploading vertices again.

| Behaviour today | Source | Replacement |
|---|---|---|
| Transform, colour, glow and UV transform baked per vertex | [llface.cpp](../../indra/newview/llface.cpp#L1298) | Placement and look records |
| Texture slot stored in the bits of `position.w` | [llface.cpp](../../indra/newview/llface.cpp#L2130) | Material index in the draw record |
| A change of more than 0.64 in the direction from the camera to a group marks its blended order dirty. The rebuild re-converts every bucket of that group, opaque included | [llspatialpartition.cpp](../../indra/newview/llspatialpartition.cpp#L696), [llvovolume.cpp](../../indra/newview/llvovolume.cpp#L6061) | Sort an index list |
| A colour, LOD or sculpt change dirties the whole group | [llvovolume.cpp](../../indra/newview/llvovolume.cpp#L2381) | One record write |
| Faces beyond 4,096 per bucket, or beyond the node size limit, are dropped without a message | [llvovolume.cpp](../../indra/newview/llvovolume.cpp#L5610), [node limit](../../indra/newview/llvovolume.cpp#L6326) | No limit per group. Storage grows, or the draw degrades with a named reason |
| Visible groups rebuild inside the sort, in the middle of the frame | [pipeline.cpp](../../indra/newview/pipeline.cpp#L3995) | Changes are admitted once, before list building |
| Batches end at 4 indexed textures or 65,535 vertices | [llvovolume.cpp](../../indra/newview/llvovolume.cpp#L6831) | Indirect runs, limited by the texture units available to one call |
| Every buffer keeps a CPU mirror of its full size | [llvertexbuffer.cpp](../../indra/llrender/llvertexbuffer.cpp#L520) | No mirror. The decoded mesh remains the CPU copy |
| Rigged draws are found by adding 1 to the pass number, and blended vertices get their own buffer through a spare mask bit | [llvovolume.cpp](../../indra/newview/llvovolume.cpp#L5733), [mask](../../indra/newview/llvovolume.cpp#L6577) | Named fields in the draw record |

## Five kinds of data, by how often they change

These implement the `GeometrySlice`, `Instance`, `Material`, `Pose` and `DrawPacket` rows of the [data contract](02-architecture.md#data-contract).

| Data | Contents | Written when |
|---|---|---|
| **Mesh** | Object-space streams for one asset, LOD and face, plus bounds | Never. A new revision replaces it |
| **Placement** | Object transform, its normal transform, the previous transform, mesh reference | The object moves or changes LOD |
| **Look** | Colour, glow, shininess, UV transforms, material reference | Someone edits the face, or its texture is animated |
| **Pose** | One joint palette per avatar and skin | Once per frame while it moves |
| **Order** | Draw list per view | Every frame |

The vertex shader combines them. No move, edit, LOD change or camera movement may write a vertex. The [special producers](#special-producers) below are the only exceptions.

## Mesh store

* Keep every LOD the creator uploaded, vertex for vertex. No simplification or generated LOD for visible meshes. Impostors are a separate whole-avatar representation, never a substitution for individual missing parts.
* Use separate streams for position, for shading (normal, tangent, texture coordinates) and for skin weights. Depth passes read position only, adding weights or texture coordinates where a caster needs them.
* Use local indices with `baseVertex`, so nothing is rebased. Keep the width the source has, with a page set for each index type.
* Identify a mesh by asset, LOD, face, vertex schema and revision. Equal identity replaces the byte comparison in `StaticArena`. Keep that comparison as a development check.
* Prims and sculpts use the same store, keyed by their generation parameters.
* Allocate 16 MiB pages with `glNamedBufferStorage` and `GL_DYNAMIC_STORAGE_BIT`, and fill them with `glNamedBufferSubData`. In the November bench, vertex pages that were persistently mapped cost 10.5–11 ms more GPU time. Small per-frame records and palettes may stay mapped.
* Use one VAO per vertex schema with separate attribute formats and bindings.
* Publish a replacement only when it is complete. Retire the old range after the fence of its last reader.

## Records and the change journal

Each setter that affects drawing appends an object key and a change kind: placement, look, material, mesh, skin, attachment, visibility or removal. The frame admits the journal once, coalesces by object and writes the affected rows. Removal keeps the old bounds until every caster view has used them, as the [architecture](02-architecture.md#dependency-direction) requires.

The risk is a setter that forgets to write. A development build sweeps all live objects over many frames, rebuilds each record from the object and compares it with the stored one. A difference names the object and the field, and fails the run. The sweep is the gate for drawing anything from these records.

## Visibility, level of detail and order

* Keep world bounds in flat arrays and test them per view on workers. Keep the late occlusion answers and the size and distance rules of 7.2.5.
* Keep 7.2.5's LOD rule. For rigged attachments on a regular avatar use the **full diagonal of the wearer's animated bounds**. Control avatars use half the diagonal. Retain the compatible current LOD until its replacement is complete and usable. A lamp view can choose its own LOD. The existing [lamp pin](../../indra/newview/llvovolume.cpp#L1849) applies across views for eligible scenery. Its [eligibility check](../../indra/newview/llprojectorshadows.cpp#L2032) excludes rigged meshes and attachments.
* Sort blended draws as 7.2.5 does, by group and then by distance within it. This is a sort of indices.
* Sort opaque draws by program, texture set and mesh, with the stable object and face ID as the last key. Today's keys include pointers, so coplanar ties can differ between sessions. The new order is fixed.

## Drawing

* Submit runs of compatible draws with `glMultiDrawElementsIndirect`. The instance index arrives as an integer attribute with divisor 1, offset by `baseInstance`. In the November bench this cost 0–1.7 %, against 3–13 % for an SSBO lookup through `gl_BaseInstance`.
* **Instancing for the large, vertex pulling for the small.** This is the owner's rule. Instance copies from 256 vertices up, which is where the bench crossed over. Pull smaller ones from the same records.
* Select textures from a table bound for the run, indexed per draw. [`ARB_shader_draw_parameters`](https://registry.khronos.org/OpenGL/extensions/ARB/ARB_shader_draw_parameters.txt), core in 4.6, states that the draw ID is dynamically uniform and that this "allows accessing resources per-draw". An instance ID has no such guarantee, so all copies in one instanced command share their textures.
* Solid shadow casters need no textures. A cascade becomes a few runs, split by schema, page and cull side.
* Use no compute shader, bindless texture or vendor extension on the OpenGL path. The compute skin reuse listed under M6 in the [migration plan](06-migration.md) does not apply to it.

## Avatars and rigged meshes

**A visible avatar disappearing, even for one presented frame, blocks cutover.** Apply [Q04 whole-avatar continuity](avatar-continuity.md) before splitting the outfit into draw runs. Below the full-avatar limit, the ordinary path must preserve the complete visible outfit through camera motion and LOD changes. A valid whole-avatar impostor is the maximum permitted degradation. A nameplate, partial body or shadow caster cannot satisfy this requirement. Explicit visibility restrictions still take priority.

Store a rigged mesh once for all its wearers. Build one palette per avatar and skin per frame, and let every view and pass read it. One November frame uploaded 2,329 palettes for 332 distinct ones. The current [palette buffer](../../indra/newview/llskinpalettessbo.cpp) is the starting point.

Skin in each pass at first, through one shared function. Writing posed vertices once took 7.1 ms for 60 full avatars, so adopt it only where a measurement shows a gain. Keep the fitted [composite casters](17-composite-casters.md) and the approved shadow path unchanged.

## Decode and publication

Workers decode, validate, build tangents, optimise and compute joint bounds. They publish one immutable revision that includes the bounds. This also removes the risk recorded in [chapter 32](32-mesh-construction.md#asset-loading-and-skin-bounds), where copying faces on the [main thread](../../indra/newview/llmeshrepository.cpp#L5244) can lose them. The display owner uploads ready revisions within a time and byte budget per frame, under the [bounded work rules](34-frame-stalls.md#bounded-work-for-the-integration).

## Positions

Faces vanish when two passes round the same vertex differently. Every pass calls one Slang function. It first takes the vertex from object to region space in float, as 7.2.5 does on the CPU. The steps after that depend on the view:

* **Main view:** the view matrix, then the projection matrix. 7.2.5 uses one combined matrix, but the release replaced that for world geometry in `08a8aff003d`, because faces flickered in high skyboxes. Keep the fix. Use the combined matrix only for exact comparison with 7.2.5.
* **Shadow views:** one combined matrix prepared on the CPU, as 7.2.5 and the release both do for unrigged casters.

All of it is `precise`, and `gl_Position` is `invariant`. The build fails if the qualifiers do not survive in the generated GLSL.

The [rounding comparison](37-mesh-vertex.md#why-the-passes-must-change-together) found different final positions when the old and new arithmetic policies were mixed. Migrate depth-sharing passes together. Retain private UV1 for legacy bump until a replacement is proven.

In the November bench, the object step followed by one combined matrix produced no difference in about 1.14 billion floats on NVIDIA, in hand-written GLSL. Composing the matrix on the GPU changed 17.5 % of them. Repeat the test with Slang output, and on AMD, which is untested. The camera-relative anchoring proposed in the [data contract](02-architecture.md#data-contract) changes the rounding, so qualify it as a separate change.

## Special producers

| Producer | Treatment |
|---|---|
| Flexible prims | Private streams, rewritten while they bend |
| Planar texture mapping | In the vertex shader if bit-exact. Otherwise private texture coordinates |
| Texture animation | Look record, every frame |
| Legacy bump offset | In the shader. Today it uses the [sun direction at the last conversion](../../indra/newview/llface.cpp#L1733) |
| Classic avatar bodies | Private streams, rewritten when the shape or a morph changes |
| Animated objects | As avatars |
| Attachments, HUDs, linksets, vehicles | Ordinary records. A HUD is a separate view |
| Selection and transparency highlights | Extra entries in the order list, no copied buffers |
| Trees, grass and particles | Vertex pulling, after the stages below |
| Terrain, water and sky | Outside this design |

## Transparency

Start from the shaders of [pull request 687](https://github.com/anne-skydancer/vulkanstorm/pull/687), merged into `vkstorm-devel` on 19 December and missing from this branch. Its gain is not measured yet.

* The stochastic pattern is seeded by a face value and `gl_PrimitiveID`. New grouping changes the primitive number, so the draw record carries the face seed and the first primitive number. [Chapter 28](28-stochastic.md) keeps the stage order.
* A clear but glossy piece can still reflect a lamp. Omit a draw only under the complete proof in [chapter 29](29-alpha-work.md#decision).
* With one entry per piece, a piece found fully hidden in the transmittance stage could be skipped in the depth stage. The saving has not been counted.

## Expected effect

| | Measured | Expected |
|---|---|---|
| Mesh construction, [Monarch's](32-mesh-construction.md) | 0.387 ms median, 6.191 ms p95, 26.599 ms maximum | No construction for moves, edits or camera movement. Arrivals remain, within the budget |
| Partition culling, all views, same capture | 3.258 ms mean | Lower. A rough synthetic check took about 0.08 ms per view for 45,000 boxes on one thread, covering test, sort and commands. It leaves out occlusion, LOD and real data |
| Sun cascade draws, Rooftops, 19 November | 9,834 of 18,304 draws | A few runs per cascade for solid casters. Masked casters remain limited by textures |
| Main-view draws, same frame | 6,724 in 5,631 runs | Fewer, limited by textures |
| Mesh memory, Rooftops and a home region, same day | 955 MB and 397 MB | About 260 MB and 140 MB less. The count separated meshes by texture settings, so sharing can only improve |
| CPU mirrors | Not measured | Gone |

The Rooftops and home figures come from a local development census that is not in this tree.

**Do not expect this alone to raise the frame rate of a crowded room.** The [later M5.3 capture](34-frame-stalls.md) averaged 19.46 ms of GPU time in stochastic transparency, 15.62 ms of it in accumulation. The expected benefit is main-thread time, pacing and memory. The multi-second stall in that chapter has no established cause, and this design does not claim to fix it.

## What changes on screen

Comparison runs reproduce Firestorm 7.2.5. Two differences would follow only if the owner approves them:

1. Faces that are dropped today in very dense groups appear.
2. Blended order and legacy bump offsets update at once, not at the next rebuild.

A coplanar tie can also resolve differently from one particular session of 7.2.5. Afterwards it stays the same.

## Stages

Each stage has a gate that can fail. The old path remains until the last one. For meshes, this puts shared geometry and instancing before the rest of M6.

| Stage | Work | Gate |
|---|---|---|
| Offline store | Mesh store, records and shared vertex function in a replay | Every attribute of every face kind equals `getGeometryVolume` bit for bit, or is a named exception |
| Live records | Journal and sweep in the viewer, drawing nothing | [Current data under backlog, split updates, tangent admission and material edits](41-live-records.md#before-a-draw-can-use-the-journal) through walking, editing, outfit changes and teleports |
| Sun shadows | Solid casters, then masked | Identical depth, less main-thread time, owner check in world |
| Opaque surfaces | Main view, probes and HUD | Identical G-buffer, owner check in world |
| Rigged meshes | Avatars and animated objects | The same, plus [Q04](avatar-continuity.md) with zero missing or partial avatars below, at and above the full-avatar limit |
| Transparency | Order lists for the sorted and stochastic methods | Same order and pattern, owner check in world |
| Retirement | Special producers moved, old mesh path removed | Nothing creates an `LLDrawInfo` for a mesh |

Sun shadows come first because they have the most draws, the fewest textures and an exact comparison. Follow the [acceptance matrix](06-migration.md#acceptance-matrix), especially Q03–Q05, Q08, Q10 and Q14.

## Open decisions for the owner

1. Draw the faces that are dropped today, after the comparison with 7.2.5. Recommended.
2. Update blended order and legacy bump offsets at once, after the comparison. Recommended.

## Sources

Read for this design, in full or in the relevant part:

* [GPU Gems 2, chapter 3](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-3-inside-geometry-instancing): a shared mesh with attributes per instance, and the limits of static batching.
* [GPU Gems 2, chapter 4](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-4-segment-buffering): merging placed copies into one buffer, which is what the old pipeline does.
* [GPU Gems 2, chapter 5](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-5-optimizing-resource-management-multistreaming): streams split by use.
* [GPU Gems 2, chapter 6](https://developer.nvidia.com/gpugems/gpugems2/part-i-geometric-complexity/chapter-6-hardware-occlusion-queries-made-useful): the previous frame's visibility as a guess. It corrects a wrong guess in the same frame. This design keeps 7.2.5's late answer.
* [GPU Gems 3, chapter 2](https://developer.nvidia.com/gpugems/gpugems3/part-i-geometry/chapter-2-animated-crowd-rendering): one pose store indexed per instance.
* [GPU Gems, chapter 28](https://developer.nvidia.com/gpugems/gpugems/part-v-performance-and-practicalities/chapter-28-graphics-pipeline-performance): batching, small vertices and work per object.

Known only in outline: [GPU-Driven Rendering Pipelines](https://advances.realtimerendering.com/s2015/aaltonenhaar_siggraph2015_combined_final_footer_220dpi.pdf) (SIGGRAPH 2015), which culls with compute, and [Approaching Zero Driver Overhead](https://www.gdcvault.com/play/1020791) (GDC 2014). **The text of Real-Time Rendering, third edition, was not available for this design.** The change journal and its sweep come from none of these sources.
