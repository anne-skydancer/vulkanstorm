<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Renderer charter and live coverage

The reference is the [original migration plan](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3ab2ea650d91d5649fe18e08e54387/experiments/llrender/06-migration.md)
and its [cutover inventory](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3ab2ea650d91d5649fe18e08e54387/experiments/llrender/23-cutover.md).
The [seven streaming and publication changes](renderer-m2-m7.md) have a narrower scope.
The part numbers on #701 through #707 identify reviews. They do not close the
corresponding milestones in the charter.

## What the seven changes establish

This baseline is the combined viewer at `68c578e8789`. An offline test proves
its own inputs. A successful build establishes compilation on that platform.
A feature is live only when its production consumer selects it. Retiring a
fallback also needs evidence that its former consumers are covered.

| Charter | Evidence in the baseline | Work still needed for the original exit criterion |
| --- | --- | --- |
| M0 and M1 · Reference and extraction | Firestorm 7.2.5 comparisons, real mesh samples and captured scene observations | Keep scenario inputs and the reasons for intentional differences with their tests. Complete versioned extraction through policy and ordered UI. |
| M2 · Device and shaders | Vertex and index arenas, fenced submission, upload completion, typed program tables and fallback | Demonstrate a complete device lifetime across producers, queues, resize and loss. Count CPU and GPU bytes until their respective retirement points. |
| M3 · First complete scene | #702 checks indexed output against Firestorm subjects and analytical pixels | Retain a repeatable scene including pose, masks, water, lighting, clipped HUD and picking. Distinguish comparisons using a reference program from synthetic controls. |
| M4 · World coverage | G-buffer fragments, some lamp programs, motion reduction, bounded geometry delivery | [Finish the shader producers](slang-migration.md), object-space mesh storage, current placement and material records. Check every material family, avatar, sky, terrain, water, particle and probe path. |
| M5 · Complete viewer | One global publication, local draw sorting, snapshots and panorama restoration | Replace the remaining mutable per-view geometry dependencies. Cover bakes, interaction, policy, UI, fonts, media, capture cancellation and lifecycle transitions on the actual device. |
| M6 · Measured optimization | Arena reuse, multi-draw submission, lamp packets and per-frame admission limits | Measure geometry reuse, shader and upload cost, visibility and pose work on comparable inputs. Preserve batching, first appearance and current poses. |
| M7 · Independent light controls | Solid depth, coloured transmission, proxy casters, separate lamp controls and fixed caster detail | Prove equivalent feature admission and rendering on every target. Retain solid depth on transmission overflow, separate fixed and current casters, and compare the four control combinations. |
| M8 · Virtual residency | Existing point-light cache, demand and sparse-storage mechanisms | Bound committed and retiring memory across lamps, roots, feedback, dirty work and pressure. Verify seams, movement and high-water usage over extended sessions. |
| M9 · Retirement | Existing working fallbacks remain available | Close the caller inventory with image, lifetime and platform evidence before removing old calls, cached state or shader assets. |

## Three boundaries that matter for portability

1. **Object space.** `LLFace::getGeometryVolume` still prepares vertices on
   the CPU. The arena and indirect commands in `indra/llrender/llgeometrygl.h`
   change storage and submission. They cannot by themselves share a mesh
   between placements. The [mesh plan](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3ab2ea650d91d5649fe18e08e54387/experiments/llrender/35-mesh-pipeline.md)
   calls for instances from 256 vertices up and vertex pulling below 256.
   Validate 255, 256 and 257 vertices with distinct placements and materials,
   a changed transform, a late texture, transparent ordering and an independently
   visible shadow caster. An old transform cannot wait behind mesh delivery.
2. **Shader ownership.** A generated file can contain a GLSL adapter. A
   program can use one Slang stage and one handwritten stage. Track both
   the source and the actual program selected after driver admission.
   Compare against the fixed shaders before switching consumers. In
   particular keep invariant position and the two dependent transforms
   through the compiler, including at high altitude. Validate standalone
   SPIR-V interfaces as well as linked GL outputs. A Vulkan backend still
   needs descriptors, lifetime tracking, synchronization and presentation.
3. **Platform admission.** The [Slang integration](slang-migration.md)
   selects the pose ring, lamp programs and transmission using GL entry
   points, limits and settings on both platforms. Sparse commitment also
   needs a supported page layout. Mesa D3D12 uses the existing direct upload
   path because redefining a font texture and filling it in strips can
   block startup. This choice leaves the frame budgets and worker policies
   intact. Check native drivers independently of the WSL translation path.

## Qualification

Use one combined in-world comparison at an integration boundary. Keep
the [streaming checklist](renderer-streaming-todo.md) for the longer runs.
For each measurement record scene, resolution, settings, load phase, camera
motion, active variants and CPU and GPU times. Count simultaneous visible
avatars separately from cumulative arrival messages. A nested shadow zone
cannot be attributed to the sun alone without separating local lights.
Neither one populated visit nor a shader microbenchmark establishes the
standing or moving frame-rate target.
