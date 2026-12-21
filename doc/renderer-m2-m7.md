<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Renderer integration from the post-#700 release

The parent is `vkstorm-release` at `4030a94df6e4acdc01c99ffa6a9a908139dfcad1`.
The seven changes are cumulative. Review each against the preceding change.
Compare the combined viewer with that parent in the same scenes. The separate
[streaming checklist](renderer-streaming-todo.md) retains the longer qualification
and resource-management work.

## What becomes visible on a display

The outer world display consumes completed image and mesh work, prepares
geometry and publishes it before dependent views. Shadows can still discover
off-camera casters. Their sort finishes just the deferred buffers appended by
that view. An auxiliary display cannot drain the global queues or release
references held for the display. Changes to required fixed caster detail are
applied at the next preparation. Death and unlink cancel stale requests.

A texture worker owns no visible material state. A completed worker task
makes the result eligible for a nonblocking fence check. The display validates
the destination and content revision before publishing the name, mip and
alpha data together. The old usable mip remains available while work is
pending. A fast-cache row has no valid owner during a rewrite. A failed
write cannot advertise the new row. Startup and explicit requests retain
a synchronous path.

Mesh delivery separates accepting an asset from notifying instances. A
completion carries a range of registration serials. Delivery rechecks the
live instance, desired detail and asset before applying it. First appearance
waits for the wearer's requested detail and worn meshes. Later detail changes
retain the ordinary visible representation. New static world geometry can
wait when the slice expires. Current avatars, attachments, death and existing
geometry changes stay on the urgent path.

## Review and test boundaries

The following programs live under `scripts/tests`. Use the repository fixture
temporary directory. The GL comparisons require a native driver. The corpus
check reads a local sample and never checks in captured mesh data.

| Part | Review boundary | Targeted checks |
| --- | --- | --- |
| M2 | Private texture work, cache ownership, fences, retirement, publication and teardown | `upload_context.py`, `image_alpha.py`, `test_texture_streaming_fixes.py` |
| M3 | Indexed scene using the Slang G-buffer and skin palette, a CPU comparison and pinned Firestorm subjects | `renderer_scene_gl.py --require-oracle` |
| M4 | Fair mesh completion, priority scoring, stale results and first appearance | `mesh_delivery.py`, `mesh_submission.py`, `mesh_corpus.py <sample.bin>` |
| M5a | One scene preparation before consumers, with scoped ownership for nested calls | `test_renderer_scene_publication.py` |
| M5b | Successful frame required for readback, depth handling, cancellation, crop and restoration across cube faces | `test_renderer_frame_capture.py` |
| M6 | Shared region admission, bounded candidate discovery, neighbour progress and initial geometry | `scene_admission.py`, `test_renderer_scene_admission.py` |
| M7 | Deferred, coalesced caster detail changes and independent lamp controls | `test_renderer_shadow_cache.py`, `point_shadow_gl.py`, `point_shadow_pages.py --gl`, `lamp_transmission_gl.py` |

The scene test pins Firestorm 7.2.5 at
`4ac201fdc56127de27de34567286885f4e75d194`. Its analytical composition,
water, selection and label controls test their specified inputs. The oracle
comparison applies to the actual subject programs. Coloured transmission,
point shadows and the simplified avatar caster have independent references.

## Limits and exceptions

* The texture stages share the existing time allowance. The ordinary upload
  queue reserves up to 128 packets and 96 MiB apiece of CPU and GPU capacity.
  The preview lane has a separate 32 MiB batch. A single oversized upload
  can take the direct route. A deadline cannot interrupt an in-progress call.
* Mesh intake admits up to 64 assets or 8 MiB per pass, allowing one
  indivisible oversized asset to make progress. Notification is capped at
  256 waiting instances. Scoring and request limits are independent.
* Cached objects share the remaining count and deadline across regions.
  Candidate discovery may spend a third of the remaining interval. Failed
  attempts count. The oldest eligible neighbour gets first turn every
  fourth update. Startup, paused and unlimited modes stay distinct.
* Global geometry preparation shares the existing frame slice. One new
  build can still make progress after creation has spent the slice. Urgent
  work and indivisible group rebuilds can exceed it. This is a soft budget.
* Geometry arena, indirect submission, palette, local lamp packet and probe
  limits stay in force. The fixed shader sources, 512 × 512 point interiors,
  eight coverage samples, four-read smoothing and separate current-pose
  shadows remain the comparison baseline.

## Outstanding qualification

Run a combined check for crowded and build scenes, movement, teleport, late
arrival, detach and camera changes. Include capture cancellation, resize,
depth, HUD, 360° output and shutdown. Compare whole avatars and attachments,
floor coverage, directional shadows, lamp transitions, cloud shade and
transparent edges. Record CPU and GPU windows separately and identify the
number and duration of long frames. A stationary sample cannot establish the
moving floor or a 60-avatar result.

The original migration ledger includes 31 review boundaries. This stack
does not certify every world material, bake, UI, media, interaction and
device-loss case. The live scene still uses the viewer's mutable draw maps.
Retaining group references is insufficient to guarantee atomic replacement
of an entire linkset. Texture and mesh limits are local to those queues.
A unified charge from decode through residency and retirement, cold-arrival
backlog evidence and complete per-family equivalence remain open. Finer
virtual pages and retirement of the remaining legacy callers belong to M8
and M9 respectively.
