<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Vulkanstorm renderer redesign

Run **`build-vc180-m1/newview/M5Opaque/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly for [opaque geometry in the main G-buffer](67-opaque-geometry.md) and [first appearance at the requested mesh detail](69-first-appearance.md). [M5Batches](65-volume-batches.md) remains the separately staged control.

[Pose-aware reconstruction](68-posed-reconstruction.md) and [local hair history](70-local-hair.md) remain GPU experiments. Moving edges still need work.

The [surface motion investigation](57-surface-motion.md) and [atomic motion tests](60-motion-atomics.md) include [motion collection in the opacity draw](63-opacity-atomics.md). [Detail behind glass and grain in hair](64-glass-hair.md) compares the recordings with controlled GPU tests. [Temporal reconstruction](66-temporal-reconstruction.md) tests alternatives separately from the viewer. The [teleport integration review](61-teleport-review.md) records independent replays against the separate teleport branch.

The [alpha and shadow redesign options](58-alpha-shadow-options.md) compare memory requirements and define when either process warrants full replacement.

The M5Texture control retains the [live texture handoff](53-texture-handoff.md), [cloud reconstruction](54-cloud-edges.md) and [transparent depth fix](55-transparent-edges.md). The [initial investigation](51-stochastic-quality.md) separates both edge failures from the residual grain inside glass.

The M5Fit control retains the [oversized worn mesh repair](52-wearer-fit.md) and [first live solid sun draws](50-sun-live.md). The [M5SunParity comparison](49-sun-parity.md) passed in world across all four cascades. M5SunLive transfers complete, validated rigid solid draws while the existing passes retain all remaining geometry. See also the [measured removal stalls](48-teleport-lifecycle.md#m5sun-dispatch-timing).

The [signed-in M5Media comparison](46-media-records.md#signed-in-m5media-result) passed with zero mismatches across 605 sweeps. The previous [M5Fresh visit](evidence/m5-fresh-world.json) found 76 stale media comparisons across 200 sweeps. M5Media retains the [current-frame and selective records](44-current-records.md), [production tangent repair](39-mesh-store.md#generated-tangent-repair) and [independent vertex uploads](45-vertex-upload.md). The existing renderer still draws the world. The comparison executable remains in **`build-vc180-m1/newview/M5Media/RelWithDebInfo/vulkanstorm-m5-lod.exe`**.

The [M5Material signed-in run](43-material-handoff.md#signed-in-result) passed [live volume validation](41-live-records.md) over 48,215 frames. Existing world passes still draw. Check the rejected lamp inputs and missing texture names before transferring draw ownership. The executable runs directly from **`build-vc180-m1/newview/M5Material/RelWithDebInfo/vulkanstorm-m5-lod.exe`**. See the [GL worker checks](42-upload-context.md) and [C++20 file inventory](evidence/cxx20-files.csv).

The [OpenGL 4.6 candidate](40-cluster-fence.md) runs directly from **`build-vc180-m1/newview/M5Cluster/RelWithDebInfo/vulkanstorm-m5-lod.exe`**. It checks the Win32 core context at creation, preserves pending clustered-light data and routes overflow through direct lighting. Its [startup and resize checks](evidence/m5-cluster-viewer.json) are signed out. The [texture and palette control](38-gl46-modernization.md) remains in M5Core and the accepted full-diagonal build in M5Lod.

Run **`build-vc180-m1/newview/M5Lod/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly for the [M5 avatar LOD comparison](avatar-continuity.md). It restores the Firestorm 7.2.5 full diagonal on worn meshes and keeps the [frame recorder](34-frame-stalls.md). No launcher, timed route or user capture is needed. The previous M5Stalls executable remains the control.

The [M5.3](33-alpha-measure.md) control remains in `newview/M5/RelWithDebInfo/vulkanstorm-m5-alpha.exe`. The GL 4.6 device supplies the main view's stochastic transparency measurements to the live temporal blend. See the [first signed-in visit](evidence/m5-rooftops.json), [later Tracy capture](evidence/m5-stalls-trace.json) and [post-M5 candle and silhouette investigation](34-frame-stalls.md#post-m5-visual-checks).

The [mesh construction study](32-mesh-construction.md) measures the accepted Monarch’s trace upstream of draw submission. The [M5 static arena](31-static-arena.md) adds a private, multi-buffer geometry pass and reports reuse on the viewer device. True instancing is currently offline.

The [mesh pipeline design](35-mesh-pipeline.md) replaces the old draw batches as the source of world geometry. It stores each mesh once in its own coordinates and keeps placement, look, pose and order in small records. The [first offline comparison](37-mesh-vertex.md) reproduced the face writer on generated inputs with a private channel for legacy bump. Passes sharing depth must use the same position arithmetic. The [offline store](39-mesh-store.md) matched both pinned writers on 2,000 real faces straight from the corrected decoder. The [live journal and independent sweep](41-live-records.md) compare the viewer’s volume records while the existing passes draw.

The [first M5 viewer](30-viewer-device.md) runs directly as **`vulkanstorm-m5.exe`** in a separate runtime. It presents through the GL 4.6 device and connects the live render lists to the new scene and alpha planners. Existing passes still produce the visible world. The [signed-out checks](evidence/m5-viewer.json) cover startup, resize, both shadow modes and shutdown. World submission still needs a signed-in run.

The [transparency workload study](29-alpha-work.md) tests six full wearer poses and dense layers. It skips whole draws only with a current proof of zero contribution. The offline matte case benefits and reflective glass stays intact. The approved viewer remains unchanged.

The [stochastic transparency comparison](28-stochastic.md) submits the three ordered stages through the same indirect list. It measures the effect of skipping fully hidden faces and isolates variation in multisample half-float blending. The tests use synthetic materials and leave the viewer unchanged.

The [many-light replay](27-lamp-batches.md) tests fixed storage pressure, rotating wide projectors and groups of eight lamps against a full redraw. It combines the peak recorded projection layout with six separately recorded wearer poses. This is a controlled GL 4.6 stress test. The accepted Monarch’s viewer remains unchanged.

The [mixed world replay](26-mixed-world.md) draws both material families, a detailed avatar and its attachments, ordered glass, a point light and a projector on the same GL 4.6 device. It compares retained fixed shadows and a shared current pose against rebuilding every light for each view. The independent [PBR comparison](evidence/pbr-family.json) uses Firestorm 7.2.5.81788. M4 remains offline.

The [M4 world submission tests](25-world.md) connect the replacement scene lists, material selection, streamed image versions, lamp scheduling and fixed shadow history. The indexed GL replay compares direct and indirect work against the original moving scene. The Firestorm material controls use Slang compiled to GLSL 460. Everything in this step runs offline.

The [renderer and executable contracts](22-renderer.md) connect the design to native scene lists, a view scheduler, lighting updates, an indexed GL 4.6 scene replay with Firestorm subjects and bounded readbacks. The [migration ledger](23-cutover.md) maps 901 paths and 209 observed program loads to the 31 integration checks that remain open.

The [accepted viewer](24-residency.md) runs directly as **`vulkanstorm-resident.exe`**. The owner accepted its visual quality at Monarch’s as the baseline for further redesign. It removes the redundant copy of virtual depth and tint pages. The [live profile](evidence/resident-profile.json) averaged 15.92 FPS with the main sun lighting pass back below 1 ms on average. A later interval reached 27.8–30.2 FPS. The moving frame budget remains open.

The [grid control](21-grid-receiver.md) preserves the projector depth grid through growth, adjusts the opaque receiver at grazing angles and stabilizes fitted attachments. Its [live profile](evidence/grid-profile.json) failed the frame budget at 1.63 FPS. The main-view sun lighting pass alone took 457 ms per display.

The [previous proxy viewer](20-proxy-lamps.md) separated visible meshes from Stochastic lamp casters. It includes a fitted local wearer, simplified crowd attachments, full-avatar receiver comparisons, a native GL crowd benchmark and a separate Legacy startup control. Its [live profile](evidence/proxy-profile.json) averaged 15.60 FPS.

The [previous demand experiment](19-shadow-demand.md) prepared only requested composite casters, filtered detailed geometry against light reach and checked repeated movement notices before redrawing fixed pages. Its [live profile](evidence/demand-session.json) failed the frame budget at 3.96 FPS. The simplified floor pass left the detailed submission cost in place.

The [previous composite viewer](18-viewer-composite.md) introduced simplified avatar and attachment shadows on eligible static floors under point lights. It keeps the detailed path for avatar self-shadowing and uncertain coverage. Its first crowded-room profile supplies the performance baseline for the current experiment.

The [offline composite caster experiment](17-composite-casters.md) adds simplified rigged and rigid attachments to the shadow body, poses the selected vertices once for all point lamps and samples known alpha cutouts. It measures 36 complete avatar observations, shared shadows and the recorded room floor.

The [ground shadow experiment](16-shadow-coverage.md) tests a joint-driven human silhouette, eight samples per shadow texel, four filtered reads and the cost of updating only the area swept by a moving person. It runs offline on GL 4.6 and leaves the staged viewer unchanged.

The [static and moving shadow comparison](15-split-shadows.md) measures the 3.65 FPS walk, stationary page invalidation, cached avatar silhouettes and receiver-plane filtering. The Slang tests run offline. The experimental motion viewer keeps the protected shaders.

The [avatar geometry experiment](14-avatar-geometry.md) filters rigged shadow submissions against each guarded light view while sharing the current pose bounds across lamps. The direct viewer records the saved work during an ordinary walk.

The [virtual shadow viewer](13-virtual-shadows.md) removes nearest-16 point shadow eviction on GL 4.6 and tests 512² interiors for point lights and animated casters, including the memory cost and remaining in-world checks.

The [wide projector experiment](12-wide-projectors.md) tests camera-independent flicker during a lamp rotation and completes the required sides of an active projector before composing moving geometry.

The [phantom shadow experiment](11-phantom-shadow.md) reproduces a camera-dependent disc on bare geometry, checks a paired static-depth and lookup correction, and records the isolated viewer startup tests.

The [19 December receiver experiment](10-avatar-receiver.md) covers whole-avatar shadow accuracy, the two profiled walks and the ordinary-launch fixed redraw counters.

**Clean-room experiment · `codex/llrender-redesign` · 18 December 2026**

This branch is free to replace the renderer, its consumers, the pass structure, the build of the experiment and the interfaces between them. Release-branch constraints do not govern the exploration. Keep measurements, including failed ideas, and compare observable behavior with **Firestorm 7.2.5.81788**. The design below is the first hypothesis. It can change as we learn.

The branch starts at development commit `0fae08008da80a4f08343c72926aa8c87b3907c8` for repository continuity. The replay renderer runs independently of the viewer. A separate [producer test](proof/volume_probe.cpp) links viewer libraries to exercise actual volume geometry. The optional floor comparison loads viewer vertex shaders as test subjects. The [M0 and M1 report](08-observations.md) covers the signed Firestorm reference, the opt-in Vulkanstorm adapter and the independent packet reader.

**Firestorm parity and new shadow features have separate acceptance tests.** Firestorm 7.2.5.81788 defines ordinary point lighting, projector textures and scalar shadows. RGB transmission through materials under local lights and virtual shadow maps for point lights are independent extensions. Disable both for a reference comparison. See the [evidence boundary](01-oracle.md) and [extension controls](05-point-shadows.md).

## Offscreen lighting and lifetime

The [new GL 4.6 device](gl46/device.h) executes an independent [Slang light pass](shaders/deferred.slang) and the [pinned Firestorm subjects](proof/light_subjects.py) on identical inputs. The [lighting report](evidence/deferred.json) covers 174 images, both projector slots, point batches of 1 through 16 and four draws accumulated into one HDR target. [Chapter 7](07-proof.md) gives the comparison limits, the persistent upload failure and its control, and the [page timings](evidence/page-fbo.json). Run `python -B experiments/llrender/proof/deferred_test.py` from the repository root.

The [physical resource planner](core/resource_plan.h) carries versions, readers, writers and layout history across submissions. The [Vulkan adapter](vk/synchronization.h) translates the same dependencies to synchronization2. Both the RTX 5070 Ti and the Ryzen processor's integrated Radeon passed a partial depth rewrite and [headless lighting replay](evidence/headless.json). The [OpenGL rerun](evidence/headless-gl.json) covers NVIDIA. The viewer remains on its existing path.

The [headless runner](proof/headless_test.py) compares both physical GPUs to a cached, hash-checked Firestorm reference. On the original Windows machine run `python -B experiments/llrender/proof/headless_test.py --capture` once if the reference cache is absent. Subsequent runs use `python -B experiments/llrender/proof/headless_test.py` without a display or login. Add `--gpu amd` or `--gpu nvidia` to require one vendor. See [the procedure and limits](07-proof.md).

## First experiment

Can the desired output determine the work? The [native C++ frame compiler](core/frame_plan.h) resolves dependencies, rejects malformed graphs and removes unrelated passes. The [OpenGL executor](proof/probe.cpp) uses the resulting plan to run real GPU work. A depth-only capture omits visibility evaluation and produces byte-identical depth. [The measured results](07-proof.md) include both direct and batched indirect submission.

From the checkout root, run `python -B experiments/llrender/proof/run.py` on a provisioned Windows machine. Add `--models-only` for the portable Python checks. [The reference distribution check](01-oracle.md) is separate and requires the original package.

Build a new renderer around an immutable description of a scene and its views. The viewer decides **what belongs in each view**. A frame graph decides **which results that view needs and when storage may be reused**. A single OpenGL 4.6 core device owns **how work reaches the driver**. Shaders are authored in Slang and shipped as validated GLSL 460. Future Vulkan code consumes the same scene records, pass declarations and shader interfaces.

The first integration target is a deterministic offscreen view with a rigged, masked surface crossing a water plane, a point light, a sun shadow and a HUD label. That small scene forces the difficult boundaries to work together. Keep the existing viewer responsible for presentation until the replacement owns a complete, qualified frame.

| Decision | Consequence |
|---|---|
| Firestorm 7.2.5.81788 defines behavior | Collect paired captures and interaction outcomes against that exact build. Diagnose known differences before replacing a pass. |
| Separate policy, data, scheduling and execution | Preserve viewer semantics while changing memory layout, job scheduling and command submission. Keep live viewer pointers out of GPU work. |
| Use deferred opaque and masked materials with ordered forward blending | Keep alpha order, water boundaries, HUD, probes and post effects explicit. Enable conservative GPU culling and multi-draw only for eligible work. |
| Use one physical GL submission owner | Worker jobs can extract, prepare and decode in parallel. GPU lifetime ends on completion of the last use. |
| Make a light's visibility an independent input to its direct contribution | Ordinary point lights can acquire six-face virtual shadow maps without changing attenuation, projector semantics, ambient light or the material model. |
| Prove the portability boundary early | The same Slang compute entry ran through GLSL on OpenGL and direct SPIR-V on Vulkan. Both generated exactly the same 7,200 command bytes. |

## Read the design

For an offline edition, run `./experiments/llrender/proof/book.ps1` from the checkout root with PowerShell 7.2 or newer. It generates `experiments/llrender/Renderer.html` beside these chapters.

1. [Oracle, scope and parity](01-oracle.md) pins the reference, maps the renderer and its callers, and defines what counts as evidence.
2. [Architecture and ownership](02-architecture.md) specifies the module boundaries, extracted data, work scheduling, lifetime, memory and recovery.
3. [Frame and image contracts](03-frame.md) follows the work from visibility through lighting, alpha, water, probes, post, UI and readback.
4. [OpenGL, Slang and the Vulkan boundary](04-backends.md) defines layouts, binding, synchronization, capabilities and implementation choices for native Vulkan or ash.
5. [Virtual shadows for point lights](05-point-shadows.md) specifies projection, residency, caster invalidation, filtering, fallback and cost control.
6. [Migration and qualification](06-migration.md) assigns integration work, tests, budgets, failure responses and removal criteria.
7. [Proof and measurements](07-proof.md) gives the measured results, reproducible commands, negative tests and limitations.
8. [Firestorm observations and scene extraction](08-observations.md) separates the signed reference, a live scene replay and two subsequent recordings of unstable lighting.
9. [Point-light detail and animated casters](09-point-quality.md) covers native point grids, graphics-only demand, guarded page rasterization, moving residency, the whole-body proxy trial and the staged quality diagnostic.

## What passed

The [first fragment comparison](07-proof.md#cutout-shadow-pass) matched all 4,128,768 shadow-mask depth samples from three Firestorm 7.2.5 variants. The separate [virtual page tests](08-observations.md#sheet-capacity-on-recovered-room-geometry) preserve solid shadows when tint storage fills. Overloaded open rays can still lose tint. Coloured shadows remain experimental.

On one RTX 5070 Ti, the GL test prepared 360 indexed draw records, rasterized 30 deliberately shuffled depth pages and evaluated 17,506 receiver queries. All 122,880 depth texels met the analytic tolerance. There were zero mismatched visibility results. Single indirect draws and multi-draw produced byte-identical commands, depth and query results across five processes. Vulkan executed the command generator. Its graphics stages were compiled and validated offline.

Across 480 alternating pairs on the native graph path, batching reduced CPU submission time in **456**. The median paired saving in each process ranged from **33.55 to 34.60 µs**. GPU medians were close. This supports batching compatible draws and profiling frame-time tails in the viewer.

The [floor wedge](08-observations.md) reproduced with isolated Firestorm vertex shaders and no lighting. The corrected M1 world shaders retained the full tint at a 0.977 mm front gap across 24 synthetic views. At a 0.244 mm gap they still lost 127 of 245,760 samples. The [nearby-origin control](07-proof.md) lost none at either separation.

The [camera orbit](evidence/orbit.json) shows a broad gray band on a metal rim more often in steeper views. It motivated a [separate GPU experiment](evidence/receiver.json). At a synthetic opening edge, camera reconstruction could change visibility by one third despite unchanged shadow depth. Fractional weighting reduced that variation to 0.0000051 with all fine pages resident.

**Scope of the first experiment.** The standalone GPU proofs run independently. The original twelve world samples and three later [packet series](evidence/page-replay.json) come from different sessions. The viewer experiments change individual paths inside the existing renderer. Full frame parity, production shader coverage, the crowded-room budget, other drivers, shared-context shutdown and real-world shadow quality remain open.

## Evidence map

| Question | Evidence |
|---|---|
| What must be accounted for? | [595 reference paths](evidence/oracle.csv), [209 observed shader loads](evidence/programs.csv), [201 migration differences](evidence/migration-delta.csv) |
| What does a frame consume and produce? | [Executable model](proof/contracts.py), [26-pass schedule and allocations](evidence/frame.json) |
| How does the shader contract cross APIs? | [Slang](proof/point.slang), [generated vertex](evidence/glsl/caster.glsl), [fragment](evidence/glsl/cutout.glsl), [command generation](evidence/glsl/prepare.glsl), [visibility](evidence/glsl/resolve.glsl) |
| What did the GPU run? | [OpenGL](proof/probe.cpp), [Vulkan compute](proof/compute_vk.cpp), [independent reference](proof/vectors.py) |
| Did the floor tint pass the depth test? | [Slang](proof/floor.slang), [raster test](proof/floor.cpp), [analytic cases](evidence/floor.json), [isolated viewer vertices](evidence/floor-vertices.json) |
| How stable is a fixed receiver? | [Camera reconstruction](proof/receiver.py), [weighted Slang](proof/weighted.slang), [generated GLSL](evidence/glsl/weighted.glsl), [results](evidence/receiver.json) |
| Which results are reproducible? | [Runner](proof/run.py), [hashes and ABI](evidence/result.json), [five-process distributions](evidence/series.json), [strict capture comparator](proof/parity.py) |
| How are new shadows judged? | [Depth representation comparison](evidence/opacity-models.json), [plant, curtain and internal bulb](evidence/transmission.json), [virtual page checks](05-point-shadows.md) |
| Can moving casters reuse pages safely? | [GPU page generation and timing](evidence/page-build.json), [allocation and pressure](evidence/page-updates.json), [motion and the original diagnostic](evidence/motion-cost.json) |
| What survives real scene changes? | [Three M1 packet series](evidence/page-replay.json), [separate static and moving pages](evidence/page-split.json) |
| Why do point shadows lose detail? | [Recorded contours and controlled replay](08-observations.md#point-light-detail-and-resizing), [point faces across three walks](evidence/point-density.json), [direct rays and GL resize results](evidence/point-quality.json) |
| Can we redraw a recorded pose? | [Geometry and skinning](evidence/room.json), [native volumes](evidence/room-native.json), [Slang](proof/room.slang), [offline viewer](proof/room_view.py), [60-body trial](evidence/room-bench.json) |
| How do we collect a room? | [Capture procedure](08-observations.md#room-capture-and-independent-replay), [launcher](proof/room-capture.cmd), [startup checks](evidence/room-stream-startup.json) |
| How much of the avatar flashes? | [Walk results](08-observations.md#whole-avatar-walk), [visible area and projected back](08-observations.md#measuring-the-visible-avatar), [anonymous evidence](evidence/whole-avatar.json), [earlier timing evidence](evidence/room-lighting.json) |
| Does current-pose scheduling fix the whole avatar? | [Measured failure and scope](08-observations.md#dynamic-shadow-walk), [numerical results](evidence/schedule-walk.json), [triangle projections](08-observations.md#triangle-density), [reproduction](07-proof.md#reproduce-current-pose-scheduling) |
| Does the exhaustive schedule match a redraw? | [Whole-avatar and rear comparison](08-observations.md#exhaustive-avatar-walk), [evidence including the final unpaired display](evidence/complete-walk.json), [motion](evidence/complete-motion.json), [procedure](07-proof.md#reproduce-exhaustive-shadow-coverage) |
| Can the launch method change avatar shadows? | [Ordinary launch regression and correction](09-point-quality.md#ordinary-launch-and-shadow-coverage), [offline build and shader checks](evidence/quality-policy.json) |
| What can break venue shadows? | [Findings and limits](08-observations.md#venue-shadow-formation), [lamp layouts](evidence/venue-layouts.json), [GL blocker controls](evidence/venue-seam.json), [whole-lamp publication](evidence/venue-publication.json) |
| How far did M0 and M1 get? | [Observations, discrepancies and limits](08-observations.md), [live adapter](../../indra/newview/render_extract/recorder.cpp), [packet replay](proof/replay.py), [page invalidation](proof/residency.py) |

Use the [migration plan](06-migration.md) to distinguish ongoing experiments from decisions about adopting their results.
