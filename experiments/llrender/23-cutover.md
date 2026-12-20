<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 23 · Moving the viewer onto one renderer

[Design index](README.md) · [Qualification scenarios](06-migration.md) · [Consumer ledger](evidence/cutover.json)

The replacement takes ownership of a complete output at a process boundary. During development, feed immutable packets to a separate replay runner. For the first integrated route, choose the renderer before creating the window context. One owner presents every frame from startup to exit. If admission fails, preserve diagnostics and restart into the last accepted viewer. Avoid retaining two interpretations of GL state, object lifetimes or the back buffer.

The [audit](proof/cutover.py) assigns work. **All 31 checks are open.** Assignment, a successful link, a cache hit and matching pixels on a single control are different observations. A passing audit says nothing about current frame rate or parity in world.

## What is assigned

The [M5 viewer](30-viewer-device.md) exercises the display boundary in its own executable. Its first [live transparency pass](33-alpha-measure.md) feeds the existing temporal blend. The ledger assigns the display adapter to Device, nested window-target restoration to Surface and the two live input adapters to Geometry and Alpha.

| Primary review stage | Boundaries | Paths | Firestorm cache events |
|---|---:|---:|---:|
| M4 · World producers, resources and consumers | 15 | 371 | 139 |
| M5 · Complete viewer, device integration and output | 12 | 443 | 70 |
| M9 · Private hooks, extension decisions and retirement | 4 | 93 | 0 |

The [reference inventory](evidence/oracle.csv) has 595 paths. The [integration delta](evidence/migration-delta.csv) has 143 changed rows and 58 additional candidates. The union retains 653 paths and every one of the 23 first review owners. Of these paths, 594 current LF-normalized files match the integration blobs and 59 differ. The audit adds another 256 paths through the expanded scope below, including the [volume observer](../../indra/llmath/llvolumeobserver.h), the [record collector](44-current-records.md), [sun capture](47-solid-sun.md), [live sun claims](50-sun-live.md), [region teardown recorder](48-teleport-lifecycle.md) and the [window profile check](../../indra/llwindow/llwindowgl46.h) assigned to Surface. Outside the pins can mean an older header newly included by the audit. It does not imply new code.

The [cache log](evidence/programs.csv) has 209 events, 206 distinct labels and 49 proposed comparison groups. Join `program_groups[].events` to `event`, retaining the integer even when the name repeats. Each group has a `boundary`, whose entry in `boundaries` specifies its replacement, `scenarios` and `open_check`. Each `paths` entry has one primary boundary and optional `also` dependencies. Historical entries preserve `first_review_owner`. For example, the HUD material variants split out of Overlay, and the upload thread in `llimagegl.cpp` needs Image, Surface and Device review alongside Upload. Counts in the table use only primary assignments. The stage indicates when to close that work. Dependencies can start earlier.

### Shader coverage

Keep three independent inventories until an integrated capture supplies a join.

* **Requested programs.** Exercise all 16 material and 16 skinned material entries at events 57–88. Check indexing, rigging, mask threshold, texture transfer and position at pass boundaries. Exercise the point program, 16 multi-light entries and both projector draws at 103–121 with identical lists inside and outside the light volume. Preserve every FXAA and SMAA quality step at 176–191. An observed cache load does not establish a draw or an equivalence class.
* **Available assets.** The current trees have 255 files under `shaders` including four generated GLSL outputs, and 13 under `shaders_slang` including the manifest. The ledger records every path, directory counts and the four declared source, entry, stage and output relationships. It checks paths and owner alignment. It does not regenerate outputs or claim they are active. The three M5 programs in `proof/generated` belong to Shader. Private lamp helpers retain the Recorder queue. [The current viewer registry](../../indra/newview/llviewershadermgr.cpp) can splice a helper into another program at runtime. A source filename alone misses that program.
* **Submitted variants.** At link and first use, record the view kind, pass, material flags, rig, alpha mode, texture addressing, shader class, attached helpers, program generation, reflected layout and output formats. Key the replacement by these semantics. Use Slang modules for shared arithmetic, typed specializations for meaningful variations and a staged GLSL 460 manifest. Preserve the compiler and final linked input fingerprints. Test a missing helper, bad layout and cache invalidation through cold and warm starts. Rebuild and publish a complete generation together. Keep the prior valid generation on optional reload failure.

Resolve each cache event by a passing fixture, demonstrated equivalent output with identical applicable state, or an explicitly proven unreachable platform or feature predicate. Include dynamic variants discovered outside that cache run. A single observed material or quality level cannot close its group. The [position](evidence/position-contract.json), [floor](evidence/floor-vertices.json), [masked-shadow](evidence/shadow-mask.json) and [deferred-light](evidence/deferred.json) controls are starting checks with bounded inputs. Preserve the fixed transform and alpha paths as controls until generated alternatives pass the same tests.

## M4 · Publish world data once per tick

Use the [snapshot lifetime rules](02-architecture.md) and [frame ordering](03-frame.md). The viewer retains mutable objects. The renderer accepts stable identities, generations, immutable ranges and explicit view requests. A pending transfer may delay publication. It cannot change a range already consumed by a frame.

| Producers and consumers | Replacement and decisive comparison |
|---|---|
| Frame, Geometry, Targets | Freeze previous and current bounds, origin, face IDs, winding and visible draw ranges. Declare depth ownership, sample counts, clears, resolves and subresource taps per view. Rebase, detach and resize during an occlusion query. Check both leaked rear pixels and lost front pixels in Q03, then verify auxiliary views cannot contaminate the main view in Q09 and Q13. |
| SurfaceMaterial, Avatar, Bake, Alpha | Publish a pose once per actor and tick. Share it across color, shadow, motion and ID draws. Keep bake layers versioned until complete. Retain the original sort ordinal for transparent spans on either side of water. Test the whole moving body, hair, eyes, attachments, impostor switches and an older bake completing last in Q02–Q05 and Q10. |
| Land, Sky, Water, Probe | Bind one frozen environment to a view family. Request water copies explicitly. Track per-face completion and filter a consistent cube generation before swapping it in. Test terrain seams, waterline crossings, time changes, mirrors, recursion exclusions and incomplete probes in Q05, Q06 and Q09. |
| Light, Shadows | Preserve a direct ordered light loop and independently inspect eligibility, projector image, shadow lookup and contribution. Keep extensions disabled for Firestorm comparisons. Include shadow-only casters and overlapping light volumes in Q07 and Q08. Gate colored lamp transmission and virtual point shadows separately in M7–M9. |
| Image, Upload | The fetch, cache and decode workers provide bytes plus extent, mip, row layout, color space and recipient generation. The display owner verifies revision and budget, schedules the upload and publishes a ticket. Keep the last complete valid version while pending. Recheck the recipient at completion and recycle staging bytes only after retirement. Stress eviction, pressure, teleport and cancellation in Q10, Q14 and Q16. |

The [geometry upload comparison](evidence/room-uploads.json) covers twelve paired views and vertex and index bytes. Texture streaming still needs a texture-heavy transition with matched arrivals. Measure queue age, retained bytes, visible mip latency, CPU waits, GPU transfer time and frame pacing. Start with one owner and a bounded staging ring. If testing a shared uploader, require producer fence and flush, consumer wait and rebind, context-local state and explicit cancellation. Compare the alternatives against Firestorm before selecting a production path.

## M5 · Complete the shell and all outputs

**Device, Surface, Encoder and Shader.** Move target allocation, state, vertex formats, synchronization and program lifetime behind the [device boundary](04-backends.md). Preserve primitive order, matrix stack results, vertex color and clipping as packet data. No caller receives a native name or relies on a previous pass leaving state set. Run Q01 and Q14 under profile rejection, poisoned state, loss, resize, reload and repeated exit. Count pending leases, callbacks, contexts and retired handles at shutdown.

The current [image thread](../../indra/llrender/llimagegl.cpp) can serve texture and media updates. It creates a shared context, makes it current, initializes and shuts down `gGL` on the worker, then destroys its context. The analogous [vertex worker](../../indra/llrender/llvertexbuffer.cpp) is behind `ENABLE_GL_WORK_QUEUE`, currently defined as zero. Keep the disabled path visible during retirement. Stop admission, cancel stale work, release CPU leases, drain each live context on its owner and join its worker before destroying the window. A worker shutdown cannot clear display-owned pools. Test both a failed context creation and a shutdown during upload.

**Overlay, Font and HUD.** Emit painter-ordered commands with logical and pixel extents, a nested clip stack and immutable atlas versions. Coalesce only adjacent compatible commands. Glyph geometry retains baseline, shaping, color and fallback decisions. Hold the sampled atlas through its final reader. HUD depth, zoom and visibility have an independent view. Q11 and Q13 compare nested text, icons, menus, focus, minimap, HUD names and inclusion in world-only, HUD and UI output at mixed DPI.

**Media.** Follow the plugin producers through [the media bridge](../../indra/llplugin/llpluginclassmedia.cpp) and [viewer recipient](../../indra/newview/llviewermedia.cpp). A dirty update carries a safe byte lease, row pitch, active and allocated sizes, orientation, clipped rectangle and recipient generation. Check bounds before taking any pointer offset. Keep click conversion paired with the displayed generation and origin. Resize or close while an older frame is pending. Q10, Q11 and Q14 must detect a stale frame, flipped click, row bleed or plugin memory released during copying. Listing plugin source does not establish which plugins ship.

**Aux, Tools, Policy and Post.** Freeze output identities and permissions at request time. Check permissions again when delivering a pick, readback or tile. A revoked request discards the result. Compare face and UV through deletion and scale changes. Check preview, physics, thumbnail, tiled and panoramic output, cancellation, exposure history, bloom, AA, gamma, focus and UI ordering at named taps in Q11–Q14. M4 owns the wearable layer content. M5 also owns completion, presentation and cancellation of its offscreen work.

## M9 · Retire each bypass

The current scan covers all 56 files in `indra/llrender`. It finds **1,696 native call-shaped tokens in 80 files**, including 13 headers and 68 files outside the library. Eleven tokens belong to the [signed-out copy check](../../indra/newview/render_extract/record_fixture.h). It also flags 97 files with immediate-style `gGL` expressions. The reference inventory's 47 outside-library `context` candidates use a different file and token filter. Comparing those counts as growth or progress would be misleading.

| Compatibility candidate | Required resolution |
|---|---|
| [`LLGLState::resetTextureStates`](../../indra/llrender/llgl.cpp) | Replace the client texture unit reset with explicit descriptor state. Poison previous bindings and compare the next batch. |
| [`LLGLSSpecular`](../../indra/llrender/llglstates.h) | Resolve positive shininess and destructor resets through material records or document absence of live users. Check neighboring draws. |
| [`LLOverrideFaceColor`](../../indra/newview/lldrawpool.cpp) | Compare byte and float overrides, including the `glColor4ubv` overload, against the ordered color packet. |
| [`LLPostProcess::doEffects`](../../indra/llrender/llpostprocess.cpp) | Attribute stack operations have a profile guard. Verify reachability, declare explicit state and test the following pass. |
| [`LLImageGL::getIsResident`](../../indra/llrender/llimagegl.cpp) | Audit the `test_now` branch. Replace residency polling with image availability and budget state where callers need it. |

1. Close the Fixture queue on test-only adapters. Remove Recorder dependencies from product targets, generated inputs and switch handling. In LampExtension, separate shared projector behavior from experimental admission. Q15 and Q17–Q19 require dense or analytic controls. Q16 also measures still and moving performance and memory under crowd pressure.
2. Audit [the viewer build](../../indra/newview/CMakeLists.txt), [library target](../../indra/llrender/CMakeLists.txt) and [staging rules](../../indra/newview/viewer_manifest.py). Stage from empty directories. Compare asset and variant manifests, linked imports, indirect loader names and call traces across supported platforms. For example, [sparse page commitment](../../indra/newview/llshadowpages.h) looks up a function by name. A call to a local function pointer evades the token inventory.
3. Keep only the approved device and window adapters as native entry points. Require an owning target, platform predicate, evidence location and tested replacement or removal for each remaining exception. Re-run each affected Q case, absence checks and full startup through shutdown. Keep a restorable accepted build until owner-assisted Release in-world acceptance. Neither a deleted path nor a regenerated ledger closes a check.

## Repeat the audit

From the repository root with Python 3.10+ and local Git objects available, run

```powershell
python -B experiments/llrender/proof/inventory.py
python -B experiments/llrender/proof/cutover.py --test
python -B experiments/llrender/proof/cutover.py --check
python -B experiments/llrender/proof/cutover.py --raw --queue Device
```

The first command verifies historical pins against local trees. The synthetic checks cover lexical filtering, native bypass routing, deleted historical rows, CRLF comparison, duplicate and misclassified events and an unassigned native caller. The full audit checks input digests, exact event partition, scenario references, current paths and the Slang output set. Use `--queue Media` or any other queue for its dependencies. Use `--record` to refresh only `evidence/cutover.json` and review the diff before accepting new assignments.

The scan uses tracked and nonignored untracked files under `indra` and `experiments/llrender/proof/generated`. It preserves pinned rows, explicitly includes library and shader trees, selected lifecycle, packaging and private paths, and scans C-family sources and headers. UI-only and scene-only indicators in otherwise unselected headers are excluded. It removes ordinary comments and literals and counts spelling patterns, including macro bodies, declarations and inactive branches. It does not preprocess, build a call graph, inspect binaries or observe runtime reachability. Filename rules give a review destination, including for shared shader helpers. Indirect calls, aliases and unrecognized wrappers need additional review. `working` compares each historical path with its integration blob using LF normalization. Changes within an already changed file can leave this ledger unchanged. Keep exact source fingerprints and parity evidence in the individual test receipts.
