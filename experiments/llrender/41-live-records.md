<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 41 · Live mesh records

The [signed-in M5Material run](43-material-handoff.md#signed-in-result)
passed the volume comparison over 919 sweeps and two teleport arrivals.
M5Validate stopped on a glTF assertion after 440 full sweeps.
The baseline is M5Cluster. M5Records is the failed first experiment.
The visible passes, shadow casters, primary stochastic measurement and
shader arithmetic are unchanged. No draw or visibility decision consumes
the journal. Its first job is to find missed updates.

## What went wrong in the first run

The [in-world sample](evidence/m5-records-negative.json) covers the first
10,800 primary frames. At that point 5,798 volumes were live, the queue was
empty and the sweep had completed 225 passes. It had compared 2,665,657
texture entries on matching records. There were 7,616 failed comparisons.
These are visits, so one stale object can fail many times. The first twelve
failures all reported face zero and `mesh.layout`. That build stopped naming
fields after twelve failures. Neither the number of unique objects nor the
cause of every failure can be inferred from that log.

An object setter alone cannot cover all changes. For example, generating
tangents for one face changes a shared LLVolume in place, including the
normal data. Another object may never receive an event. A mesh arriving
from a worker can also replace a shared set of faces. The [observer](../../indra/llmath/llvolumeobserver.h)
now reports face generation, asset copies and first tangent creation on
the display thread. The session keeps a reverse index, checks current
ownership, marks all subscribers and drops the old subscription on rebind
or removal. A second request for already present tangents emits nothing.
The new diagnostic names individual layout fields and counts each failing
field separately. A clean signed-out test does not qualify the live scene.

## Collection and checks

* [Events](../../indra/newview/render_extract/record_events.h) feed the
  [journal](core/record_journal.h) from the viewer object list, drawable,
  volume, object and pipeline. Each UUID has a fresh serial on reuse. A
  stale sender must still be the current viewer object to affect the journal.
  Only the display thread has a listener. Workers publish through existing
  main-thread callbacks.
* [Rows](../../indra/newview/render_extract/record_source.h) contain local
  placement, relative and inverse-transpose matrices, parent and region
  identity, attachment, HUD, actor, visibility flags, bounds, requested and
  resident detail, shape, face layouts, skin identity and exact bind shape.
  The skin hash alone omits bind shape. [Looks](../../indra/newview/render_extract/record_look.h)
  include legacy and GLTF values, overrides, resolved map IDs, UV animation
  and pending states. The collector avoids getters that can change texture
  bindings or force a drawable visible. A pending mesh is still an object.
* The [display session](../../indra/newview/render_extract/record_session.h)
  admits once on primary world submission using the device receipt. A change
  coalesces at object granularity. A changed row retains its old bounds
  through fence completion. Admission stops at 512 objects or a 1.5 ms
  deadline between objects. A separate forward pass checks up to 128 list
  entries or 0.65 ms per display, including off-camera objects. These limits
  are work guards. They do not predict frame cost. Table limits are 262,144
  keys, 262,144 queued IDs and 8,192 retired bounds.
* The forward pass reconstructs the source directly from the object list,
  without consulting draw batches or using dirty masks to choose fields.
  A second cursor checks up to 48 journal entries in ID order for silent
  deletion. Pending entries count as deferred. A discrepancy latches a
  failure and does not repair the row. The viewer continues rendering.
  The log uses a session-local serial, field and face. It records counts
  of matched volume visits with an actor, attachments, HUDs, rigging,
  current poses and pending poses. No pose is recomputed or reused to
  satisfy a check.
* Scope is LLVOVolume and its associated faces. Terrain, sky, base avatar
  body draws and other object types are outside this journal. The current
  sweep compares CPU input fields and mesh layout, not all vertex bytes,
  pose matrices or pixels. The two reads use the same schema and cannot
  discover a missing field by themselves. List compaction can move a
  surviving object behind the cursor until a later pass. A pending or
  short-lived record may never be compared. A sweep count is not proof
  of complete scenario coverage.

## Before a draw can use the journal

The items below describe the M5Material baseline. [Chapter 44](44-current-records.md)
implements pre-cull reads and component updates in M5Fresh. The
[decoder comparison](39-mesh-store.md#generated-tangent-repair) now uses
the production repair. Signed-in qualification of these changes is separate.

The [first completed session](evidence/m5-material-world.json) passed
comparisons of published rows. It deferred 6,015 visits. The checks below
remain open before the [sun caster comparison](35-mesh-pipeline.md#stages).

**Current placement and pose.** The 17,097 peak counts queued IDs. They
can include arrivals, edits and removals. The oldest entry missed 33
admission opportunities. The log does not identify that object or show
33 stale rendered frames. The live collector currently advances at world
submission, after the viewer has drawn the scene.

The [backlog test](proof/record_journal_test.cpp) places one moving object
behind 17,096 arrivals, then repeats with 17,096 removals. At 512 per
display with no time cutoff, both cases take 34 displays. Looking up
the published row by lifetime alone returns stale bounds on 33 displays.
Selecting the current producer while pending gives correct bounds on all
34. This CPU test simulates the selection. It does not submit a draw.

Before culling, obtain current placement, parent transforms, bounds,
visibility and the pose for this display for every required view, including
off-camera casters. Allow the journal to defer resource preparation. Check
lifetime and readiness again at publication. If the necessary data is
pending, keep the current viewer path for the complete affected unit across
its passes. Exclude deleted lifetimes immediately. No missing or partial
avatars, duplicate submissions or stale shadow casters are acceptable.

**Split updates.** Of 10,614,873 write-or-unchanged outcomes, 7,984,619
(75.22%) compared equal. This measures counts, not CPU time. The
[live reader](../../indra/newview/render_extract/record_session.h)
ignores the dirty mask when rebuilding a snapshot. Separate placement,
appearance, mesh and skin updates and compare the result with the existing
independent full snapshot. Cover coarse rebuild notices, parent and active
state, animated texture coordinates, lazy tangents and shared mesh edits.
Measure reads, bytes and time by component. Keep the missed-setter control.

**Mesh admission.** The [raw corpus](39-mesh-store.md#generated-tangent-repair)
contains 101 undefined tangent directions on 29 faces, four weighted.
Keep that negative control. Check a fresh viewer decode against the
repaired reference before submitting to the strict store. Only the invalid
XYZ lanes may change. Preserve valid bits, handedness, indices and face
count. Include normal-mapped highlights in the visual comparison.

**Shared glTF behavior.** The completed run did not log a recovery and
does not establish edit behavior. In a separate controlled in-world check
use a modifiable object with tinted, transformed faces and an untouched
neighbor. Apply and clear an override, change the base during loading,
hide and restore PBR, then reload the object. Compare tint, UV transforms,
material identity and the untouched face before and after each operation.
Use the signed-out fixture to control the exact order of delayed completions.

## Evidence and reproduction

[First signed-out control](evidence/m5-records-viewer.json) ·
[Corrected signed-out viewer](evidence/m5-validate-viewer.json) ·
[Shared GL worker](42-upload-context.md)

The [signed-out fixture](../../indra/newview/render_extract/record_fixture.h)
runs only by explicit test switch at the login screen. It creates a local
region, a six-face box with a drawable and a second volume waiting for
geometry. It waits for complete list passes, including terrain entries.
The first two sweeps matched four object visits and fourteen texture
entries. The second object then joins the first mesh. Two tangent requests
produce one event and two updated rows. Deliberately changing face 1 glow
without its setter must fail exactly once with `look.glow`. A normal setter
then publishes the correction. Both deaths, all subscribers and all
retired bounds drain. The deliberate failure is part of the signed-out
test only. It must never appear in a world qualification run.

Use the configured Windows M1 tree and the include path from
[Chapter 38](38-gl46-modernization.md). Run [m5_core.py](proof/m5_core.py)
with `--validate` before each of `stage`, `contracts`, `build`, `probe`,
`shadow-modes`, `smoke` and `record`. The stage isolates the executable,
symbols, 24,571 runtime files and 256 pinned shader assets. Signed-out
tests use blank profiles. [live_records.py](proof/live_records.py) runs the
standalone journal, look and post tests. With `--world <log>` it checks
a single closed session with normal shutdown, rejects missing, empty, deliberately faulty and
overloaded runs, and prints aggregate counts. Gate walking, edits,
outfit changes, teleports and LOD transitions individually before using
these rows to draw.

## C++20 handoff

The [file inventory](evidence/cxx20-files.csv) records the first line for
each detected feature across `indra` and `experiments/llrender`. Regenerate
with `python -B experiments/llrender/proof/cxx20_inventory.py --record`
and check with the same command without `--record`. The scan strips
comments and strings. It sees inactive branches and cannot resolve types
or prove that modernization rules have all run. Member calls require
receiver review. For example, `llviewerregion.cpp` uses an unordered map
and `llmeshrepository.cpp` an unordered set. The selection helper in
`llvovolume.cpp` is a project method with the same spelling. Keep CI
checks enabled until the relevant rule has passed against the current
file and configuration. No workflow was changed.
