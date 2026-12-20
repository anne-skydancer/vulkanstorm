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
