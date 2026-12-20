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

The fixture does not exercise a live simulator, the selection UI or the
original sequence of streamed assets. A clean signed-in run is still
needed. No frame-rate change or visual qualification is claimed.
