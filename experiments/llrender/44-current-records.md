<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 44 · Current placement and selective records

[Baseline](43-material-handoff.md#signed-in-result) · [Viewer checks](evidence/m5-fresh-viewer.json) · [Mesh admission](39-mesh-store.md) · [Vertex uploads](45-vertex-upload.md)

**Signed-in result.** The [world comparison](evidence/m5-fresh-world.json)
failed on 76 visits with a stale `look.hasMedia` field. See the [media
notification fix](46-media-records.md) for the next executable and test.

**M5Fresh is a comparison build.** The viewer still owns the world,
avatar and shadow draws. The new reader exercises complete volume units
before main culling and checks them again after lighting. This stage can
reject a record without dropping a draw. It does not hand a draw to the
journal. Two changes affect live data outside collection, the shared
decoder repair and the vertex upload path.

## Current data and the frame boundary

The previous session's 17,097 queued IDs held a mixture of arrivals,
edits and removals. A FIFO of this size cannot supply current placement.
The [journal](core/record_journal.h) keeps a published row for comparison
and retirement. Its `ready` lookup requires a live generation with no
pending edits. The previous row remains readable through `find` by design.
Neither supplies placement for culling.

* [Before main culling](../../indra/newview/llviewerdisplay.cpp), after
  geometry and GL updates, the [frame reader](../../indra/newview/render_extract/record_frame.h)
  obtains placement directly from the producer. A request expands to the
  linkset or the wearer's attachment tree, independent of camera visibility.
  A seated avatar remains separate from the seat. The reader stores owned
  values. Borrowed objects and palette keys stay within a traversal.
* The display number and animation frame are separate from the fence serial.
  A ready unit gets one decision shared across views. Pending resources,
  orphaning, unknown bounds, an incomplete pose or exceeding the unit
  limit keep the entire unit with the producer. Old lifetimes cannot pass.
  Every unrequested unit and every view outside this interval, including
  earlier mirrors, also stays with the producer.
* The [pose reader](../../indra/newview/render_extract/mesh_source.h)
  handles animated child scale, active parent and inactive region transforms.
  A valid current palette can supply the joint matrices. Otherwise it walks
  dirty joints without updating the skeleton. Each actor and exact skin
  object shares one palette within a walk. Bind shape participates in the
  transforms. A hash alone cannot identify it. A missing joint or an
  unbuilt actor cannot certify a pose. Outer bridge bounds are observed in
  agent space. They never clip a moving caster.
* [On submission](../../indra/newview/render_extract/m5_display.cpp),
  **before** admission clears dirty flags, eligible units are reconstructed
  and compared. A change to membership, lifetime, availability, placement,
  bounds, parent transform or palette invalidates the unit. A late resource
  completion cannot promote it. The comparison discards these inputs at
  the end of the display. System bodies and conservative rigged bounds
  remain producer-owned even when attachment inputs agree.
* Validation requests up to 128 **seeds** per primary display, rotating
  through the object list with a 0.5 ms guard between units. Each request
  covers the entire group or rejects it. A walk is capped at 512 nodes.
  The publication recheck costs extra. This bounds elective work, with
  possible overrun for a large unit. It is not a full scene traversal or
  evidence of every pose in the world. A future drawing consumer must
  request every required unit, including off-camera casters, or use the
  existing path for all of that unit's passes.

## Selective publication

The [session](../../indra/newview/render_extract/record_session.h) uses
the coalesced mask and [component readers](../../indra/newview/render_extract/record_source.h).
Each row owns placement and skin values and shares immutable mesh layout
and appearance payloads. Updating placement avoids copying the texture
entries or walking the mesh. The reverse subscription follows the actual
mesh source. Rebinding and coarse requests refresh all components. Requested
LOD, drawable face counts, rigging, parent changes, appearance size and
transient UV, media and material state widen a request where necessary.
A group rebuild refreshes placement and appearance for each contributing
object, covering a neighbor whose face flags changed. Individual face
selection uses the same notification as whole-object selection.

The independent forward sweep always reconstructs everything and compares
logical fields, including exact float bits. It still reports a deliberate
setter bypass. It never uses the mask to repair a row. The reverse sweep,
512-object admission cap, 1.5 ms admission guard and retirement timeline
are unchanged. Both sweeps use the existing bounded coverage described in
[Chapter 41](41-live-records.md).

| Controlled edit | Placement reads | Appearance reads | Mesh reads | Skin reads |
|---|---:|---:|---:|---:|
| Move | 1 | 0 | 0 | 0 |
| Change glow | 0 | 1 | 0 | 0 |
| Skin notification | 0 | 0 | 0 | 1 |
| Coarse rebuild | 1 | 1 | 1 | 1 |
| Select or deselect a face | 0 | 1 | 0 | 0 |
| Neighbor face flags | 1 | 1 | 0 | 0 |
| Generate tangents on one mesh with two subscribers | 0 | 0 | 2 | 0 |

Counts cover journal component construction only. Bytes are logical
payload sizes, including optional storage and excluding allocator overhead.
Nanoseconds include the instrumentation. They exclude sweep, lookup,
comparison and driver cost. The previous 75.22% unchanged rate gives no
prediction of time saved.

## Checks and limits

The [standalone test](proof/record_journal_test.cpp) recreates the
17,097-entry peak twice with a 512-entry budget, once for arrivals and
once for removals. A moving tail row would have been stale for 33 of
34 displays in each case. The guarded choice is current on all 34.
Separate checks cover UUID reuse, a dirty sibling, late completion and
display or animation frame mismatch.

The [signed-out test](../../indra/newview/render_extract/record_fixture.h)
uses real viewer objects, a region partition, the shared mesh, materials
and a dirty joint chain. It checks a move before admission, stable rigid
publication, rejection of a late edit, and exact agreement with a joint
after parent motion without mutating its dirty state. The missing glow
setter is the sole expected fault. This fixture simulates a group face
change directly. An actual group rebuild and avatar outfit still need
world coverage.

In the first resize trial, Windows Graphics Capture returned a uniform
white client for the first two extents and a white and black client on
the third. Repeating with both the previous M5Material executable and
the candidate reproduced the same two colors and pixel counts. Those
captures cannot establish visual parity. The final signed-out fixture
therefore also reads the GL composition target and default back buffer
after the blit and before swap. All 3,504,640 RGB pixels agreed, with
118 occupied RGB444 bins. This verifies a nonuniform image and the GL
copy at one extent. It cannot verify compositor output or world pixels.
This synchronous check runs once only on an explicit record fixture
at the login screen, retains no pixels and never runs in world.

Windows capture recovered for the final three resize observations. The
[receipt](evidence/m5-fresh-viewer.json) compares these with the saved
signed-out M5Material run. At 1280 × 800, 1024 × 768 and 1280 × 800 the
counts of changed pixels were 538,159, 516,061 and 538,159 respectively.
The embedded browser panel changed in all three pairs. A blinking caret
accounts for 50 pixels at each larger extent. Every pixel outside those
two pre-existing comparison regions agreed exactly. The report retains
the raw comparison as well as the masked one.

For a same-session comparison, both pinned executables then ran in
sequence through `observe.launch` with new blank profiles, the login
screen and the same three resizes. At each size, capture the child
client after three seconds with [client.py](proof/client.py) and hash
its RGB8 bytes in row order. **Zero differing pixels across 2,834,432
pixels** including the embedded page and caret. The 1280 × 800 pair
returned to the same hash after the smaller size.

| Extent | RGB8 SHA-256 shared by M5Material and M5Fresh |
|---|---|
| 1280 × 800 | `b18a76475f01a0b6ed97907016795c7e99021c6c3ffebeb16465c6f3f6083387` |
| 1024 × 768 | `8c51ecca27805a65f445efc15bc810db04abe31b05eb00e5665e60ff513205cc` |

Run [m5_core.py](proof/m5_core.py) with `--fresh` before each of
`stage`, `contracts`, `build`, `probe`, `shadow-modes`, `smoke` and
`record` using the existing M1 toolchain. The comparison stage and symbols
are isolated from M5Material. Use
`python -B experiments/llrender/proof/live_records.py --current --world <log>`
after a normal exit. The check requires a complete session, pre-cull
coverage, pending work, current rigged poses, objects without a current
visibility stamp after drawing, selective reads and zero unexpected faults.
A missing visibility stamp does not establish a particular shadow draw.
The counts include repeated visits. An incomplete scenario is inconclusive.

For one combined owner run, let the avatar and surroundings load, move
and turn normally, change a wearable, and travel to another populated
area. Check whole-avatar continuity, lighting, normal-mapped highlights
and point-light shadows. If a suitable editable object is available, also
check the [separate material scenario](41-live-records.md#before-a-draw-can-use-the-journal)
on a disposable copy. The viewer records aggregates automatically.
The owner need not time a walk or make a recording. In-world appearance
and frame time remain open, as do the previous lamp and alpha resource
findings. No shader or Legacy mode change belongs to this step.
