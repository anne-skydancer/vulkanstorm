<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 43 · glTF material recovery during a geometry rebuild

Run **`build-vc180-m1/newview/M5Material/RelWithDebInfo/vulkanstorm-m5-lod.exe`**
directly. The viewer collects [live volume records](41-live-records.md)
automatically. Let the region load, move and turn normally among streamed
objects, then exit through the viewer. An exact route and a recording are
unnecessary. Leave M5Validate in place for symbolizing the original crash.

## What stopped M5Validate

At 08:04:56 UTC on December 20, 2026 the viewer stopped at the strict
assertion in `LLTextureEntry::getGLTFRenderMaterial`. The Windows dump and
the matching M5Validate PDB identified face 0. The instruction that
raised the access violation was the deliberate fatal assertion trap.

The [redacted evidence](evidence/m5-validate-incomplete.json) gives the
stack and cumulative counts. Stable sun cascade generation called shadow
sorting and a priority group rebuild. In revision `186c0da496b`,
`LLVolumeGeometryManager::rebuildGeom` called
`LLViewerObject::updateTEMaterialTextures` at `llvovolume.cpp` line 6169.
The first getter at `llviewerobject.cpp` line 5602 ran before the material
ID check and before queued overrides were replayed. A nontrivial override
existed without a published render copy. The dump establishes the failed
read. It lacks the object memory needed to identify the preceding update.
Neither the live journal nor the upload worker was on the failing stack.

All 121 progress reports recorded zero comparison faults, pressure events
and rejected notifications. The last report at 08:04:52 UTC covered
36,000 frames, 440 sweeps, 4,394,009 matched records and 11,564,654 face
visits. There were 15,092 live volumes and 335 pending entries. These
are cumulative visits with repeats. The session ended without its closing
record. The validator rejects this run.

## Material lifetime

* A copied texture entry inherits base and override values. The object
  publishes a separate render copy for each face that needs one, including
  newly grown faces with an existing material ID. A locally predicted
  material ID is visible immediately. A geometry rebuild repairs a missing
  publication before reading the strict getter.
* A fetching asset supplies provisional values. Completion checks that the
  object is alive, the slot exists and the face still uses the same asset.
  The render copy inherits material values and load success. Callback
  queues, texture entry subscribers and fetched texture bindings stay with
  their owners. A repeated texture refresh on a resolved face registers no
  additional callbacks.
* A removed base releases the face's old shading values. A face with an
  attached base preserves UV transforms on a private override. The
  region can replay its authoritative copy. An explicit override clear
  during a fetch takes effect immediately because the cache omits cleared
  sides. The selection restore path holds its saved override across the
  setter that can replace the saved slot.
* Recovery logs identify the method, face index, assigned ID presence,
  base presence, fetch state and action. The once-only logging policy
  suppresses repeats. These lines cannot be used to count affected objects.
  No object ID, asset ID, account, chat or raw memory is in the evidence.

## Reproduction and limits

The [signed-out test](../../indra/newview/render_extract/record_fixture.h)
uses viewer objects, a real texture-entry copy and two locally registered
materials. It checks independent copies, provisional values, stable callback
counts over 32 refreshes, completion, replacement and shrinkage, removal
and late failure, a copied face with no assigned ID, override replay, private
render state, a clear during fetch and face-list growth. The existing
shadow test reproduces the older pending-face assertion in a controlled
double. The original strict getter and shader files are unchanged.

Use [m5_core.py](proof/m5_core.py) in the configured M1 tree with
`--material` before each of `stage`, `contracts`, `build`, `probe`,
`shadow-modes`, `smoke` and `record`. The [candidate receipt](evidence/m5-material-viewer.json)
pins the build, controls, shader inventory and signed-out checks. All 11
material checks passed. The one logged mismatch was the fixture's deliberate
face 1 glow edit. Cold and warm starts, Legacy bypass, resizing, lower GL
cap rejection and clean shutdown passed. All 256 staged shaders matched
the prior pins.
[The log checker](proof/live_records.py) with `--world <log>` requires a
closed run, normal shutdown, nonempty coverage and clean counters.
On an interrupted run it reports the last checkpoint and recognizes the
specific assertion without guessing the calling pass.

## Signed-in result

The [December 20 M5Material session](evidence/m5-material-world.json)
passed the live volume comparison. It reached the world at 08:32:54 UTC,
included two teleport arrivals and shut down normally at 08:42:51.
The material assertion did not recur. No recovery diagnostic was emitted.
The signed-out fixture remains the direct test of the failed condition.

| Counter | Result |
|---|---:|
| Primary frames checked | 48,215 |
| Completed sweeps | 919 |
| Matched volume visits | 5,789,725 |
| Face visits | 12,645,994 |
| Shared mesh updates | 343,113 |
| Deferred visits | 6,015 |
| Mismatches, pressure events, rejected journal events | 0 each |

These are repeated visits. Pending entries can defer comparison. The
queue peaked at 17,097 and reached zero again. It was empty at the last
periodic report, frame 48,000. Shutdown notified all 31,063 deaths and
detached every subscriber. It processed 24,206 removals before the final
report, leaving 6,857 queued rows when the session was destroyed. The
test covered shutdown with pending removals, not a fully drained journal.

The ordered alpha recorder accepted all 48,215 submissions. The device
published 48,199 world packets. Its first unavailable packet followed
the logout request. All 16 unavailable packets fall in teardown. The five
intervals of one second or more occurred before world entry. Shorter
stalls remain. This run does not qualify performance or visual parity.

**Before switching draw ownership**, address the independent world
extractor. Six of 322 sampled reports each recorded eight lamp input
rejections. They may refer to the same lamps. The existing
[light capture](../../indra/newview/render_extract/m5_world.cpp) combines
all invalid-argument reasons in one counter. Distinguish invalid inputs,
projection limits and basis errors before changing admission. A rejected
capture does not tell us whether the existing renderer drew the light.
Separately, 66 of 162 alpha reports included a texture with no GL name.
The recorder includes optional maps. Check sampled bindings and fallbacks
against the current pass before handing those draws to the new renderer.
