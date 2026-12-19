<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 8 · Firestorm observations and scene extraction

[Design index](README.md) · [Acceptance matrix](06-migration.md)

**18 December 2026 · M0 has 13 signed-viewer world images. M1 has replayed 12 populated world samples.** Two later recordings show changes during camera motion and holds. The floor wedge has a depth and blending diagnosis. The lamp rim and stepped table shadow remain separate investigations. The opt-in CPU adapter makes no GL calls.

## A change to the renderer model

A camera draw list loses a shadow caster as soon as the caster leaves the view. A light can still see that caster. Worse, if the object is deleted, the next draw list contains no bounds with which to invalidate its old shadow.

Use **two independent sets**. Keep the world census, including off-camera objects, separate from the views requesting work. The shadow system maintains a light-relative history of the census. The camera, reflection and HUD views can have different exclusions. The view determines where to request shading and shadow pages. A light's caster query determines how to fill a page, including casters that no camera submitted. In particular, never replace real caster geometry with the camera's avatar impostor by default.

The [reader](proof/replay.py) compares successive complete samples. It keeps retired generations and rejects stale publications before mutating history. An update carries its old and new spatial footprints with their respective origins. A deletion contributes only the old footprint. A new light generation retires every page under the previous identity. A bone change propagates to linked attachments. Camera motion, the visibility stamp and nearby-light ranking alone do not evict unchanged casters. A gap, origin discontinuity or uncertain caster bounds forces a conservative reset. Unknown coverage is dirty on every sample.

The [page test](proof/residency.py) clips each resident page against a dirty volume using the spherical range and four guarded cube-face side planes. It accepts a volume intersecting more than one face, includes every resident mip and avoids dividing by a near-zero depth. A caster moving off camera in the [fixture](proof/extract_test.py) touches **9 of 126 pages** across three mip levels. Changing the light range invalidates **126 of 126**. These counts describe the synthetic layout. The test visits every page and makes no demand prediction. For a live implementation, use a spatial index to select candidate lights and pages, then test against this conservative control. Redraw every affected page from its complete current caster set.

## M0 observations

The sole reference is the [signed 7.2.5.81788 distribution](evidence/firestorm-windows.json) at the [pinned tag](01-oracle.md). The machine reported NVIDIA GeForce RTX 5070 Ti, OpenGL 4.6.0, driver 621.47. The signed executable was run from a separate extraction. The installer did not run. The observer checked executable identity and restricted capture to the process's client window. Windows Graphics Capture returned RGB8 observations with the top row first after removal of window decorations and the compositor's unused alpha byte. The cursor was excluded.

| Evidence | Actual outcome | Limit |
|---|---|---|
| [World observations](evidence/m0-world.json) | 13 frames at 2560 × 1369 in three sets of 3, 6 and 4 after the owner signed in. Crowded indoor scene, moving avatars, furniture, specular surfaces, local lighting, overlays and HUD. | No controlled camera transform, time tick, capture of intermediate attachments or guarantee of identical resident assets. |
| [Firestorm startup and world telemetry](evidence/m0.json) | Cold and warm starts, then 51 display-statistics samples from a separate attended session. Median reported FPS 44.4, range 0.1–55.4. | Includes startup, focus changes or stalls and concurrent work. No controlled motion route or verified avatar count. No frame-floor verdict. |
| [Three-launch retry and M1 control](evidence/m1-startup.json) | Each successful launch captured two samples each at 1280 × 800, 1024 × 768 and 1280 × 800 again. All six launches in this control exited with code zero and logged shutdown. | Web pages, caret, timing and product UI differ. A whole-window mismatch cannot diagnose a shading difference. |

The five adjacent pairs in the middle world set changed **13.63–18.95%** of pixels. Between **4.66% and 7.44%** changed by more than eight levels in at least one channel. The mean absolute channel change was 1.65–2.55 on the 0–255 scale. These are measurements of temporal variation in this particular session. Do not turn them into a parity tolerance. The [strict comparator](proof/parity.py) still requires complete scene, settings, seed, camera, tick, surface and raw byte identities. Nothing here supplies missing fields by inference.

### Difference ledger

| Observation | Evidence and classification | Consequence |
|---|---|---|
| Firestorm shader cache | In the completed three-launch series, cold / warm / warm reported **0 / 209 / 0** failed binary loads. Each run ended with 210 cache files totaling 4,781,271 bytes. The earlier two-launch series independently reported 209 failures on its warm run. | Metadata read and binary reuse must be measured independently. Zero reported failures alone proves no hit count. Keep failure, fallback, link success and cache replacement as distinct events. No root cause established. |
| Firestorm startup stall | Before the successful three-launch retry, a third launch failed to reach login. Its final warnings included a full function queue at 1,048,576 entries and a full window-message queue at 1,024. The compiler was active. A fresh-profile retry after the build completed all three starts. | Record the stall as an unresolved reference observation. Queue saturation and simultaneous compilation are correlations. No fix is claimed. |
| Expected UI divergence | The Firestorm client displayed live web content even with a login-page override. Vulkanstorm displayed its own layout. None of the 20 equal-size cold reference/candidate comparisons matched. | Separate branding, live web content and input focus from shared drawing tests. The launch options do not guarantee network isolation. |
| Recorder side effects | Same Vulkanstorm executable, enabled and disabled. Four of 20 equal-size cold pixel comparisons matched exactly. The other pairs include different content or animation phases. The disabled run created no packet directory. | This checks switch-off and a subset of outputs. Do not claim universal equivalence. |
| Rejected data | The original PrintWindow experiment returned a blank surface. An early pre-login exit exceeded its timeout. | Exclude both from successful capture series. Use the PID-scoped compositor and require a completed process for an accepted login run. |

### Coverage against the matrix

| Cases | What is established | Remaining observation |
|---|---|---|
| Q01, Q14 | Repeated signed starts, cache transitions, two extents, return to original extent and shutdown. One separate stalled launch. | Controlled corruption, feature reload, minimize, cancellation, context loss and shutdown under transfer pressure. |
| Q02–Q05, Q07–Q09, Q11–Q12 | The live room provides final-color examples for appearance, lighting and overlays. | Controlled material chart, geometry, masks, skinning, impostors, explicit lights, probes, shadow boundaries, UI clipping and post stages. No causal inference from a reflection or a dark pixel. |
| Q06, Q10, Q13 | No controlled reference. | Terrain and water, streaming and dynamic updates, previews, snapshots and restrictions. |
| Q15 | Analytic point-shadow control, GL execution and CPU invalidation checks. | Moving dense-versus-virtual comparison under residency pressure. This is an extension with its own correctness control. |
| Q16 | Uncontrolled room telemetry. | Matched still and moving runs with the intended crowd and quality controls, frame-time distributions and owner assessment. |

## What changes as the camera settles

The [owner's recording measurements](evidence/held-views.json) cover only the clip ending at 08:28:01 UTC. The video starts at 08:24:44 according to its metadata. It has 5,910 frames at 30 Hz, 2558 × 1438. The title identifies Vulkanstorm-Release 1.0.1.82579. The overlapping viewer log identifies the staged experimental directory. This is diagnostic evidence from the existing Vulkanstorm drawing path. Firestorm 7.2.5.81788 remains the sole parity reference. The earlier Firestorm camera saw the wall from farther away. No matched close-up exists.

The [measurement](proof/flicker.py) verifies the source SHA-256 before decoding. It reads the 8-bit Y plane directly with FFmpeg. These are encoded luma values. They cannot measure linear light energy. The patches were chosen visually. For each of two separate reference areas, find the integer translation within ±4 pixels that minimizes mean absolute error against the first frame. Count a returning pixel if the middle frame differs by ≥8 codes from each neighbor and the neighbors differ by ≤4. These thresholds describe the selected cases only.

| Subject and elapsed time | Zero-based frames | Mean Y in the same patch | Returning pixels | Largest reference shift on either axis |
|---|---|---|---|---|
| Floor beside the doorway, 01:33.067–01:33.133 | 2792–2794 | 53.98 → 83.19 → 53.89 | 1,902 / 2,304 | 0 px |
| Metal table edge under the lamp, 01:46.333–01:46.400 | 3190–3192 | 25.26 → 71.81 → 25.63 | 138 / 144 | 1 px |
| Floor beneath the wall display, 03:11.267–03:11.333 | 5738–5740 | 110.31 → 92.92 → 109.94 | 2,247 / 4,096 | 0 px |

The doorway shows a straight-edged bright wedge. It returns at frame 2796 and stays bright through 2808. A pale arc appears on the table rim. At the wall, the floor darkens again at frame 5743. Frames 5744–5773 then stay between 109.87 and 110.26. Both floor cases have zero whole-pixel displacement at both reference areas throughout their respective 17- and 36-frame windows. This supports a **move, settle, hold, reverse and hold** test. It leaves subpixel motion, changing scene state, presentation timing and compression unresolved. There is no measured pitch threshold or proof of a shared cause.

The early projector hypothesis came from the final image and a view-dependent lookup in a lighting shader. The subsequent pool evidence and isolated depth tests give a better explanation of the floor wedge. For any remaining flashes compare surface depth, material, normals and alpha coverage before inspecting direct light, visibility, reflected contributions and temporal resolve.

## Shallow and steep views of the same table

The [09:26:21 recording](evidence/orbit.json) supports a strong association between viewing angle and the broad, dull gray band on the metal rim. At **00:17.233, 00:17.267 and 00:17.300** the band appears for the middle frame while the viewpoint is already steep. At **00:25.400** it covers much of the rim. It stays on the left through a later hold lasting 4.6 seconds. A steep view can expose the effect without determining which frames have it.

The title reads Vulkanstorm-Release 1.0.1.82579. The file has 13,549 frames at 30 Hz, 2558 × 1438. The creation tag gives 09:18:50 UTC. The session log spans world entry at 09:04:51 through shutdown at 09:26:39. The earlier Tracy sample ended before this recording began. No matching frame trace or signed Firestorm view is available. The [measurement tool](proof/orbit.py) checks the source digest and uses zero-based frames. Reproduce with Python 3.11+, NumPy and FFmpeg using `python -B experiments/llrender/proof/orbit.py "<local recording>"`.

| Elapsed time, end exclusive | View | Apparent table height / width | Frames with broad band signal | Peak share of sampled rim area |
|---|---|---|---|---|
| 00:04–00:13 | Shallow orbit | 0.30–0.32 | 0 / 270 | 1.25% |
| 00:17–00:31 | Steeper orbit | 0.68–0.84 | 129 / 420 | 10.60% |
| 00:31–00:35.600 | Steep hold | 0.83 | 138 / 138 | 2.37% |
| 00:36.200–00:38 | Shallow return, partial rim | 0.26 | 0 / 54 | 0% |

The table silhouette was marked by hand and interpolated between observations. For each frame, measure the annulus from 80% to 112% of the marked ellipse radii. Count 8 × 8 blocks where every Y code is in 50–108, its range is at most five and the mean U and V are in 118–126 and 129–136. The table reports frames where at least 2% of those blocks qualify. These settings describe flat, nearly neutral areas in this clip. They cannot identify a material, a light or a shadow. Repeating at 4 × 4 gives 4 shallow, 164 steep and 138 held frames. At 8 × 8, varying the share from 1% to 3% gives 5 to 0 shallow and 164 to 104 steep. The held strip falls below 3%. The difference between the two orbits survives those changes.

The sample windows and detector were selected after viewing the clip. Foreshortening itself can hide narrow bands. Azimuth, distance, highlights and projected coverage also vary. The return view cuts off part of the left rim, so it cannot establish that the same patch cleared. Counts include repeated video frames. Do not infer a pitch in degrees, a universal cutoff or independent probabilities.

### A second observation at the doorway

At **00:59.800–00:59.933**, an abrupt diagonal crosses the herringbone floor. Frame 1794 precedes it, frames 1795–1797 show it and frame 1798 returns to the preceding appearance. In a 96 × 96 patch below the line the mean Y codes are **79.60, 110.37, 110.37, 110.47, 79.80**. A separate 96 × 96 patch above it stays between **20.66 and 20.78**. The brass threshold and rug both register at zero whole-pixel translation across all five frames using the same ±4 search as the first recording.

Subtract frame 1794 from the average of the three bright frames. In each of 17 strips, locate the strongest positive step between successive 12-row averages. Over 640 horizontal pixels the locations fit a straight line with 1.16 pixels vertical RMS error. This gives a precise spatial target for an intermediate-buffer comparison. The sign of the change in this patch is a **brightening**. A moving cast shadow, missing attenuation and an additional reflection can all change final luminance. The movie cannot distinguish them. Keep the rim and floor as separate cases.

### A change in the shadow outline under the second table

The round shadow below the wooden table between the chairs has a stepped outline at **02:45**. At **02:59.567 and 02:59.600** (frames 5387 and 5388) it changes from stepped to smoother in consecutive recorded images. The view moves laterally, with the centre of the measurement window following the shadow by 65 pixels. At row 850, using Y ≤ 24, the dark span grows from 244 to 256 pixels. Across the middle 210 columns, find the last dark pixel between rows 840 and 917 and fit a cubic to each lower arc separately. The RMS vertical residual falls from **1.75 to 0.63 pixels**. Cuts at Y ≤ 23 and Y ≤ 25 give the same direction of change. This measures the recorded contour. It cannot recover shadow-map resolution or the active filter. Keep this transition separate from the gray rim and the diagonal floor flash.

**Design consequence.** Test shallow and steep orbits, then stop, reverse and revisit the same view. Track a fixed surface point, its reconstructed light-space coordinate including fractional texels, the raw visibility, direct light before shadowing and reflected contribution. A held camera must also be tested with scene updates frozen and advancing. For the contour change, compare shadow allocation, level, redraw and filtering across the transition. The [point-shadow experiment](07-proof.md) found a discontinuity in our own synthetic filter with unchanged depth. It does not identify the viewer defect.

## Floor wedge diagnosis and correction

The owner's independent review attributes the entire wedge at three views to `POOL_ALPHA_POST_WATER`. A thin 30.5 × 49 m blended tint sheet above the PBR floor loses part of its coverage in the depth test. The exposed floor is brighter because it misses the tint. The private pool dumps were not available to this experiment. Their object identity and coordinates are omitted. The reported 40–260× error reduction and depth-code range belong to that review. The [new measurements](07-proof.md) use independently chosen camera poses, gaps and tessellation.

The four original static vertex paths in M1 matched Firestorm 7.2.5.81788. Premultiplying projection and model-view in binary32 combines a large translation with the small quantities used for depth. Rounding in the resulting clip Z and W can affect the two differently triangulated surfaces differently. At grazing or steep angles the sign and magnitude can change. A wedge can therefore brighten while the light, shadow map and object remain fixed. The same mechanism reproduced with the reference vertex files. Classify restored coverage on separated surfaces as an intentional correction to a shared defect.

The M1 integration viewer now computes eye position before projection in 16 deferred world vertex shaders, including [opaque PBR](../../indra/newview/app_settings/shaders/class1/deferred/pbropaqueV.glsl), [PBR blend](../../indra/newview/app_settings/shaders/class1/deferred/pbralphaV.glsl), [alpha](../../indra/newview/app_settings/shaders/class1/deferred/alphaV.glsl) and [materials](../../indra/newview/app_settings/shaders/class1/deferred/materialV.glsl). Those four reuse the same eye position for the varying and clip calculation. The alpha path also reuses its clip result. The separate PBR HUD branches retain their old projection. The depth test, bias, shadow and lighting algorithms are unchanged. Some other vertex paths previously consumed only the combined matrix. Count the cost of those paths and changed uniform traffic separately before claiming a frame-level saving.

The [pre-login observations](evidence/m1-floor-startup.json) use a fresh scratch profile, first cold and then warm. Both starts reached login, captured six frames across the resize sequence and exited cleanly. The second read cache metadata. Neither reported a failed binary load. The [observer](proof/observe.py) and [attended launcher](proof/qualify.py) verify the staged bytes of the 16 files against source and record their collective SHA-256 separately from the executable hash. Changing shader assets need not change the executable. The set digest hashes each sorted filename, a zero byte and its binary SHA-256 digest.

The next in-world check is coverage on the original floor through both tilt directions, a hold and lateral motion. Compare the same camera and settings with the original capture. If any wedge survives, test actual surface separation, depth precision, layer offsets and blend routing before altering lighting. No updated in-world result is claimed.

### One attended floor sweep

Open [floor-capture.cmd](proof/floor-capture.cmd) on the staged Windows host. It checks the executable and all 16 vertex assets against the cold and warm records. Sign in manually, frame the affected floor at a shallow angle, then press Enter in the launcher and return to the visible viewer. Over 40 seconds, hold, tilt slowly to steep, pause, and return. Keep the same patch of floor in view. Exit normally after the last pair so the viewer writes the private angle trace.

This mode samples **12 pairs** from 5 to 38 seconds after Enter at three-second intervals. It uses no Tracy session. Each group records both digests, the compositor timestamps and client pixels. Match the time span with the trace before assigning pitch to the images. The trace stops at 32,768 frames. A missed pair leaves the available groups intact and marks the sweep incomplete. Preflight with `experiments\llrender\proof\floor-capture.cmd --check-only`. The two schedules, missed observation and identity rejection paths have been exercised with simulated input. The image sequence from the actual floor is still pending.

## What M1 captured independently

The [world census](evidence/m1-world.json) came from the attended scratch session ending at 08:12:05 UTC. The last packet was written at 08:11:51. The external observer timed out before sign-in. There are no paired client pixels or Tracy timings from that session. The in-process recorder continued and produced five startup and twelve world samples. The original executable SHA-256 was `672ac61f92dac82db09af59e57fabb237272b2c95a148f9a1c2000305b3a4172`.

The strict decoder initially rejected negative zero. The [recovery tool](proof/recover.py) parses the v1 field layout, clears only the sign bit of IEEE negative zero in typed floating fields and writes to a new directory. It changed 5,303 sign bits across the 17 packets. The originals remain untouched. Two replays agree, including the dirty journals, and recovery from the originals reproduced the recorded digests. The producer now canonicalizes the bits directly. Tests preserve subnormal numbers and integer patterns while rejecting infinities, NaNs, truncation and trailing bytes.

At sample 17 the viewer had **24,019 objects, 93,010 faces, 63 avatar records, 46 impostors and 8,379 joints**. Of 520 emitters, 464 met the adapter's eligibility predicate, split into 204 ordinary points and 260 projectors. The nearby list contained 439 matches. Eligibility and a nearby stamp do not establish which lights contributed to a pixel. The sampled camera moved from about 12.58° downward to 61.02°, 31.52°, 52.87° and 31.97° toward the end. Three or four directional cull calls occurred in those later samples. Cull counts cannot identify a sampled cascade.

**The old data requires a conservative reset on every world sample.** At sample 17, 17,440 objects had uncertain bounds, 17,302 of them attachments. Of the uncertain objects 17,146 were potential casters. The recorder had checked the geometry-built flag on the enclosing spatial bridge. Its outer bounds are published through spatial insertion. The revised adapter checks the child drawable's geometry readiness and requires a live indexed bridge with finite, ordered, nondegenerate extents. It preserves unknown coverage on failure. The [later captures](evidence/page-replay.json) show the remaining sky and controller cases in different sessions. They cannot isolate the effect of this change at matched scene state. The existing display does not consume that journal.

## Separate live cost sample

The revised 1.0.1.82579 viewer was already in-world in an outdoor scene. A [client burst](evidence/m1-outdoor-burst.json) of eight 2560 × 1369 images preceded a process-scoped 14-second Tracy capture. The [measured cost](evidence/m1-outdoor.json) belongs to this run alone. This launch supplied no matching M1VT trace. The setting, scene and time differ from the indoor recording.

| Inclusive scope | CPU elapsed mean / p95, ms | GPU mean / p95, ms |
|---|---|---|
| Main shadow generation | 11.79 / 16.70 | 2.86 / 3.71 |
| Shadow generation across all views in a display | 11.88 / 17.10 | 3.00 / 4.10 |
| Deferred lighting across all views, including forward work | 1.22 / 2.73 | 12.89 / 15.80 |
| Clustered point lighting | 0.058 / 0.075 | 0.072 / 0.085 |
| Stochastic alpha accumulation | — | 4.71 / 6.42 |

The export contains 799 CPU display scopes, 1,018 shadow-generation calls and 11,742 invocations of the shadow renderer. Use CPU scope containment inside `display - 2` to separate the 799 main shadow calls from the 219 others. Despite the function name, `generateSunShadow` includes the local shadow pool. GPU zones are grouped by their CPU submission stamps and timed with their GPU timestamps. There are 797 covered displays for main shadow generation and 796 for deferred lighting. Missing scope timings are excluded. CPU elapsed time includes any waits. Parent and child zones overlap, as do CPU and GPU execution. Do not add these rows or interpret them as independently removable costs.

The mean interval between display starts was 17.58 ms, about 56.9 starts per second. The p95 was 23.07 ms and the slowest interval was 46.54 ms. This was an instrumented session without controlled camera motion, crowd or asset state. It cannot certify the frame-rate floor. For the redesign, measure caster queries, repeated per-view submissions, waits and cacheable work separately. The large shadow CPU interval and the GPU cost of blended surfaces warrant different experiments.

The [offline GPU reader](proof/tracy_gpu.cpp) links against the Tracy 0.11.1 server with statistics enabled. The installed CSV exporter reports CPU zones only. The local analysis build omitted live symbol disassembly and loaded the trace with optional events disabled. No reader library ships with the viewer. [The grouper](proof/shadow_cost.py) accepts a private trace, `--exporter` pointing to `tracy-csvexport.exe`, `--gpu` pointing to the reader and `--out` for aggregate measurements. No profile messages or screen contents enter the summary.

## M1 integration audit

The integration points below refer to the development-based adapter. Only measured Firestorm behavior is used as the visual reference.

| Boundary | Ownership, assumptions and checks |
|---|---|
| [Display](../../indra/newview/llviewerdisplay.cpp) | Scope startup drawing and the connected outer world display. Extract after scene work and before UI. A nested call cannot start another publication. Incomplete scopes discard samples. Capture begins in-world only after the viewer reports STATE_STARTED. |
| [Cull and masks](../../indra/newview/pipeline.cpp) | Observe updateCull with camera ID, basis, vertical FOV, aspect, planes, HUD and current pass flags plus enabled render types. Type zero is disabled. Observe the actual mask at each call because push, clear and pop alter it for subsidiary views. A cull invocation is an observation of a request. Views bypassing updateCull and final GPU draw order remain outside this trace. |
| [World producer](../../indra/newview/render_extract/recorder.cpp) | On the viewer thread, take live drawable-backed objects with stable UUIDs from the full object list. Private lookup assigns local numeric keys. Copy visual TRS, LOD, current visibility stamp, policy flags, linked pose identity, joint-local TRS, face classifications and light facts. Use the enclosing bridge box for local partitions. Unknown bounds cannot justify page reuse. No object pointers, UUIDs, widget text or account strings cross into the writer. |
| Light and material policies | Record registered-light eligibility, attached-light policy and nearby selection separately. Retain projector kind, parameters and a session-local cookie token. Store legacy/PBR classification, cutoff, base factors, UV transform, glow and available legacy mip data. Avoid the face texture getter that can change texture display state. Unknown alpha stays unresolved. Preserve original draw-pool ID as an observation. |
| [Widget traversal](../../indra/llui/llview.cpp) | Observe the two child dispatch paths in submission order, on the same thread, using local rectangles, offsets and depth. This gives a widget trace. Glyphs, scissor commands, native overlays and individual triangles require a later encoder. |
| [Framebuffer](../../indra/llrender/llrendertarget.cpp) | Existing bind selects draw buffers, viewport and previous target. Flush balances the target stack and restores the previous target or window viewport. The recorder never binds, clears, reads or swaps a framebuffer. The compositor is a separate observer. Preserve depth ownership, resolves, viewport, encoding and final presentation as explicit future contracts. |
| Shutdown | The app calls display_cleanup before viewer-window GL teardown. Stop recording and drain the one outstanding writer there. The image worker in [llimagegl.cpp](../../indra/llrender/llimagegl.cpp) and optional shared-context worker in [llvertexbuffer.cpp](../../indra/llrender/llvertexbuffer.cpp) also call gGL.shutdown on their own contexts. No recorder cleanup belongs in that shared function. The viewer window cleans the pipeline before wearables and texture resources, then shuts down GL and vertex buffers. |

### Sample contract

[scene.h](../../indra/newview/render_extract/scene.h) defines version 1. All fields are little-endian 32-bit words or binary32 except the three binary64 origin coordinates. There is no native struct padding. Floats must be finite and signed zero normalizes to positive zero. The first bytes are `M1SP`, version, sample number, world flag, window width and height, then the origin. Count-prefixed views and their masks, ordered widget visits and slot-sorted objects follow. Objects carry optional light data and counted face and joint records. The independent Python decoder checks lengths, order, references, numeric constraints, trailing bytes and the digest after re-encoding all fields.

Use an empty, absolute directory in `VKSTORM_EXTRACT` to opt in at process startup. Omit the variable to disable. At most five startup and twelve world samples are admitted. A writer still busy causes capture to skip a frame. Files appear by rename only after a complete write. The writer processes copied values and touches no viewer or GL state. The object census and local data copies still cost CPU time on the viewer thread. The adapter is a measurement tool, with no production throughput claim.

A tick is a **sample number**. The two successive complete packets supply previous and current bounds. Generations detect disappearance across observations. An object that disappears and returns between samples, changes to texture bytes under the same token, mesh edits with unchanged counts, unsampled deformation and discontinuous motion all need live producer revisions or conservative invalidation before continuous page caching. M1SP alone omits mesh and texture payloads, complete material slots, skin weights, full environment and GPU attachment data. The older sessions support metadata and dependency replay only. The room recorder adds a geometry file for each new sample.

### Frame observations between samples

The following light lists, projector pool and whole-avatar timing observations describe **the Vulkanstorm M1 adapter**. They expose workload and failure cases for the redesign. Only the pinned Firestorm build defines ordinary lighting parity. The virtual-page experiments run separately offscreen.

The [M1VT v1 stream](../../indra/newview/render_extract/tilt.h) covers up to 32,768 completed main displays independently of the twelve slow world packets. Snapshot displays are excluded. Recording starts at the main camera cull and ends after the display's swap call. The viewer keeps the frames in memory, then publishes `angles.bin` at normal display shutdown. A crash can lose this stream. It has a 12-byte header and 944 bytes per record, at most 29.5 MiB of payload. A sample number of zero means no paired census on that display.

The [decoder](proof/tilt.py) reports the camera basis and pitch, position deltas corrected for origin shifts, UTC and steady clocks, surface extent, shadow mode and alpha decision. When the main local-light pass runs it hashes the exact view and projection matrices, origin and size together. A skipped pass leaves the comparison unknown. Directional cascade records distinguish rendered, reused and unobserved fits. With `--point X Y Z`, transform one fixed point in the first frame's agent coordinates through the observed cascade matrices. This gives possible sample locations. The actual choice and visibility still require pixel data.

Five paths distinguish clustered points, box and fullscreen points, and box and fullscreen projectors. For each, record the candidate count, sequence, membership and center/radius/color fingerprints before any backend limit. Record the two legacy slot owners, targets and weights or the actual pool tile placements and frame revisions supplied for shadow lookup. The fingerprints are diagnostic 32-bit summaries that can collide. They omit texture bytes, some lamp parameters and the depth content itself. A GPU capture is still needed for a definitive per-pass attribution.

The [timed window observer](proof/capture.cpp) can collect up to 12 images per burst within 256 MiB. It records source and receipt times in 100 ns units. [Two isolated pre-login runs](evidence/bursts.json) each collected eight images at 1280 × 800, eight at 1024 × 768 and eight after restoring 1280 × 800. Both exited cleanly. Within bursts the signed Firestorm source intervals ranged from 16.67 to 50.02 ms and the revised M1 intervals from 16.67 to 20.84 ms. Some images repeat. Receipt minus source ranged from −3.05 to +83.25 ms across both runs. Compare windows of time around a transition and preserve that uncertainty. Matching row numbers across the CPU and compositor streams would give a false frame identity.

### Moving avatar under overlapping lights

The separate walking defect has a reproducible mechanism in the M1 adapter. The cause of the particular recorded flashes still requires a frame-aligned measurement. At 13.77–14.33 s the legs alternate. At 15.33–16.30 s the back is bright about every third distinct image. At 18.33–19.27 s the dress, arm and leg change together across 19 consecutive alternating images. The mean encoded luma of the back switches between 17.23 and 29.71. The nearby floor stays at 21.33 and 21.44 and the hair at 21.62 and 21.70. Video duplicates were collapsed. The images have no shared display ID with the old trace.

The [scheduler](../../indra/newview/llprojectorshadowpool.h) marks visible faces intersecting the user's avatar as due every frame. Its selection protects them even when the predicted budget is exhausted. The [draw loop](../../indra/newview/llprojectorshadows.cpp) stops own-avatar updates after 24 faces or 4.5 ms of measured work. The [execution gate](../../indra/newview/llownshadowbudget.h) retains both limits. An unserviced face can keep the earlier avatar in its live depth texture. As the avatar moves away from a lamp, that earlier surface can lie between the current skin and the lamp. The shader then treats the earlier pose as a blocker. An old face gets priority next time. Repeated skips can create a regular pulse.

The old scene packets make the geometry plausible. Three wide projectors match in two separate scene censuses. A receiver estimated 2.6 m down the camera axis recedes from one of them by a median 13.0 cm per display in the first interval, 12.4 cm from another in the second and 11.8 cm from a third in the last. The third also covers the return pass. Varying the inferred video alignment by ±100 ms and receiver range from 2.2 to 3.0 m leaves the final interval inside the cone with median recession of 11.1–12.2 cm. These are selected candidates. The trace cannot recover exact skin positions, prior face ages, visibility through other geometry, or the contribution of any one lamp.

#### Controlled reproduction

[The native test](proof/avatar_test.cpp) calls the viewer selector and execution gate. [The harness](proof/avatar_test.py) compiles the actual cube lookup, bias constants and stochastic filter as an external subject on a hidden GL 4.6 context. It supplies planar D32F inputs normal to a fixed lamp, no other screen-space occluder, and a 15 cm step away from the light. The costs below are injected to test the two limits independently. The [measurements](evidence/avatar.json) cover 192 displays, each with a live, fresh and static lookup at four sites.

| Own faces | Input ms per face | Condition | Dark with cached layer, out of 24 | Dark with current pose, out of 24 |
|---:|---:|---|---:|---:|
| 24 | 0.125 | Fits | 0 | 0 |
| 48 | 0.125 | Count limit | 12 | 0 |
| 72 | 0.125 | Count limit | 16 | 0 |
| 24 | 0.375 | Time limit | 12 | 0 |
| 36 | 0.375 | Time limit | 16 | 0 |
| 36 | 0.375 | Stationary | 0 | 0 |
| 36 | 0.375 | 5 cm toward lamp | 0 | 0 |
| 36 | 0.375 | Fixed wall in front | 24 | 24 |

This establishes a failure mode of the adapter independently of the floor correction. The runtime scheduler still uses its existing policy. A larger cap could mask the symptom and exceed the frame budget. The next design should prioritize visible receivers and require current caster coverage before accepting a dynamic shadow page.

#### The room recording and diagnostic cost

The later recording shows a different room. The viewer counter falls to 8.4 fps around 1:48 and 6.6 around 1:58. It reads 82.0 around 3:34. The original probe skipped its screen reads when any joint left the frame. That can change cost dramatically as the camera moves. The 30 Hz recording cannot measure an 82 Hz presentation rate. These values come from the viewer overlay.

The [viewer log counter](../../indra/newview/llviewerdisplay.cpp) divides the display count by ten each time at least ten seconds have elapsed. Cumulative counts from the first report after world entry give an approximate join to the avatar records. Of 27 complete intervals within the clip, the ten with every display sampled had a median of **7.1 fps**. The three with zero samples had a median of **71.0 fps**. The ten below 5% sampled had a median of **64.2 fps**. Shifting the join by 30 displays in either direction still gives 7.4 and 65.4 fps for the groups above 95% and below 5%. The camera and scene vary. The controlled replay below isolates the diagnostic cost.

The [first diagnostic](evidence/avatar.json) converted four 5 × 5 patches from each screen-sized RGBA16F source to floats. With N lamps it issued `4 × (3N + 2)` readbacks and synchronously fetched the result. The [replacement](../../indra/newview/render_extract/avatar_gpu.h) copies the original half-float texels into a private 5 × 640 strip. One conversion fills a pixel pack buffer. Four fenced slots preserve order and keep the display metadata with the corresponding samples. The main thread can wait on a full ring, during teardown or on a fence failure. No colour, depth or shader changes are required.

The [paired test](proof/avatar_test.cpp) compiles both implementations in one process. It forces completion after each trial and checks the same three shadow inputs and the main target. The following [results](evidence/avatar-packed.json) are milliseconds for the synthetic replay and readback on the RTX 5070 Ti at 2560 × 1350. Each method ran three warmups and 31 timed trials. The in-world viewer was also open.

| Lamps | Original median | Original p95 | Packed median | Packed p95 |
|---:|---:|---:|---:|---:|
| 1 | 47.280 | 55.308 | 0.153 | 0.234 |
| 6 | 191.698 | 199.623 | 0.399 | 0.464 |
| 10 | 299.777 | 315.246 | 0.755 | 0.869 |

An earlier six-lamp isolation trial took 241.473 ms with separate reads, 0.379 ms for draws alone and 0.591 ms with the packed prototype. The fixture establishes a large observer cost. World shadow draws, real material shading, presentation and frame pacing still need separate measurement. The replacement passed the 192 shadow controls and 1,920 ordered site and variant checks. Cold and warm login-screen runs passed resize, cache, empty world streams and clean exit. Windows Graphics Capture timed out or returned an unusable surface for the final build. Those checks used Win32 dimensions and viewer logs.

For a reproducible snapshot of the original walk, use completed display IDs 2 through 20,000 inclusive. Of 19,999 observed displays, 8,063 produced comparisons for four to ten lamps each. All 45,734 measured faces were current projectors. All four sites matched the fresh replay at recorded precision. Excluding dynamic avatars changed the pelvis value in 8,393 comparisons, with a peak absolute change of 0.456 in linear luminance. Every one of the 4,095 stale candidates lacked a usable screen sample. The original probe therefore supplies no measured stale-face comparison and no point-light comparison. Its result leaves the earlier club flicker open.

#### Completed session

The final trace contains 31,166 main displays and 31,164 diagnostic records at display granularity. Of those, 19,228 supplied 101,559 usable projector comparisons. All four sites matched the fresh replay at recorded precision. All 4,095 stale candidates on 640 displays lacked a usable sample. There were no measured point faces. The earlier club flicker remains open.

The nominal recording interval includes 9,451 main cull starts. The table measures elapsed time from each start to the next. The video clock is approximate. Both groups still include experimental work and they cover different camera paths.

| Original diagnostic | Displays | Median ms | p95 ms | Over 40 ms |
|---|---:|---:|---:|---:|
| Screen reads | 1,320 | 136.762 | 180.481 | 1,320 |
| No screen reads | 8,131 | 13.453 | 18.072 | 3 |

With the viewer closed the [paired six-lamp replay](evidence/avatar-packed.json) took 104.681 ms with separate reads and 0.374 ms with packed reads. This isolates the observer cost. The moving-avatar target remains 25 fps minimum, preferably 30–35 fps, with in-world frame pacing still unqualified.

#### Motion and the update budget

The [closed-session analysis](proof/motion_cost.py) pairs 31,163 diagnostic displays with the next main cull start. The final display has no successor. The [anonymous summary](evidence/motion-cost.json) separates camera motion from rapid changes in chest-to-projector distances. At least three lamps must be common to both endpoints of a 250 ms window, allowing 150–350 ms between samples. The rapid group requires two or more range changes of at least 0.30 m/s. In the quiet group all common ranges change by at most 0.02 m/s. Animation and lamp motion can change the ranges too.

| Complete session | Intervals | Median ms | p95 ms | Over 40 ms |
|---|---:|---:|---:|---:|
| Rapid ranges with the original screen reads | 537 | 162.556 | 201.056 | 537 |
| Rapid ranges without screen reads | 0 | — | — | — |
| Quiet ranges without screen reads | 9,794 | 14.414 | 17.793 | 4 |

Changing the window to 150 or 500 ms still yielded zero rapid intervals without reads. The eye moved faster than 1 m/s in 5,372 quiet intervals without reads. Camera movement therefore cannot supply the missing walking measurement. The 537 rapid intervals contained no stale candidate and no observed exhaustion of the own-avatar update allowance. The session cannot attribute a lighting defect to a missed update during that motion.

**The dynamic skip counter missed part of the pressure.** The 4.5 ms allowance was reached on 543 displays. On 542 of them just one update had run. The dynamic skip counter identified 303 displays, of which 302 ran one update. The other 240 had static work waiting and accounted for 1,771 stale candidates, all without a usable lighting comparison. Elapsed time across the 543 displays had a median of 12.229 ms and p95 of 14.943 ms, including CPU and driver waits. Checking elapsed time after the first face cannot bound its cost. Reserve work before the draw, measure GPU time asynchronously and report static and dynamic backlogs separately.

#### Projector edges and cube-face transitions

At 2:35.9 the curved shadow beneath the sofa shows repeated steps. At 4:24.9 three steps on the wardrobe measure 10–11 native pixels vertically. At 3:02.8 and 4:10.1 the owner identified two separate effects. The light inside the sheer shade produces the correct pattern on the floor. Keep those rings as a positive control. The bright line follows the leaf shadow on the wall. Only the central area projector reaches that part of the wall according to the owner. The recording locates the problem. It cannot supply per-ray shadow data.

In one census, 20 nearby square projectors shared a projection texture. Four had a field of view of 0.92 radians, eight 1.65 and eight 3.0. At 1.65 radians the half-angle tangent is 1.0825. The current 1.05 threshold gives this family a front and four side faces. On a side face of a square projector, the axial ratio ranges from 1 / tan(FOV / 2) to 1 within the beam. This covers just 3.81% of each side face before filtering, shadow guards or the texture mask. A single projection for that family would reduce the group's potential face count from 84 to 52. This is a geometric count. Actual work also depends on resolution, culling, caching and redraw.

The [GL fixture](proof/projector_test.py) checks three projected-light functions against the Firestorm 7.2.5.81788 tag and runs the unchanged viewer shadow filter. A white texture isolates the horizontal cone falloff. It agrees with the analytic profile within 0.000001. Empty and opaque controls pass. A straight blocker at 2 m casts an edge on a wall at 4 m. Two receivers 0.02 mm apart straddle the front and right face boundary at the same screen coordinate. The shader sees identical rotation for both queries. The [measurements](evidence/projector-edge.json) use nine blocker offsets. Jump is the median across offsets of the maximum absolute difference in linear visibility. Edge error integrates visibility along the wall and compares the resulting edge position with the exact half-plane.

| Layout | Edge RMS error (mm) | Median jump (percentage points) | Worst jump (percentage points) |
|---|---:|---:|---:|
| Cube 256 / 256 | 4.756 | 0.560 | 0.654 |
| Cube 512 / 256 | 3.797 | 23.753 | 39.168 |
| Cube 1024 / 256 | 3.545 | 37.793 | 45.160 |
| Cube 1024 / 512 | 1.755 | 23.124 | 24.827 |
| Cube 1024 / 1024 | 1.079 | 0.044 | 0.083 |
| Single 1024 | 1.112 | 0.037 | 0.082 |

Coarse faces move the edge. A mismatch also introduces a discontinuity. The viewer sizes and resizes each face separately. Of 148 changes in the face selected for the same lamp on consecutive displays in the snapshot, seven changed size by a factor of two. The original probe recorded only the chosen face. Simultaneous adjacent sizes in this scene remain unknown. No filmed step can yet be assigned to that seam. The single projection uses the existing perspective near plane and removes the cube switch for this beam. Before adopting it, check close casters, non-square beams, projected textures, true wide lights and cost at matched quality. Keep the 3.0 radian and point-light controls. The live policy is unchanged.

#### The bright edge along the leaves

The historical F22 commit `59c7b3f0393c3aaba72694c7761831f049765ee8` made the one-line change below. Its strip simulation covered one sheet. The release history later removed the pass in `fecfa24e0cd`. The redesign keeps the failure as an independent regression case. Firestorm supplies the baseline for projector behaviour with the extension off.

Use the central projector alone to reproduce the defect. On one side of the test edge its light crosses fabric before reaching the wall. On the other side an opaque leaf intercepts the ray first. Also reverse those blockers as a control. The viewer's [isolated filter](proof/projector_overlap.py) uses a depth-tested transmission atlas and a wider opaque filter. Where the leaf blocked the transmission write, the atlas holds white. Near the edge this white leaks into the separately filtered result.

At 12.5% transmission the [existing filter](evidence/transmission.json) reaches **29.31%** on the boundary, 16.81 percentage points over the brighter side. Reversing the layers removes this overshoot at the tested filter width. The test reproduces this failure for an early opaque depth writer. A solid core in a blended face also writes zero transmission and shows no positive excess in this control. The distinction matters for identifying the in-world mechanism. The recording does not identify a draw pass or supply the affected depth and transmission samples.

**Keep the depth test in the viewer.** The proposed change in [renderAlphaObjects](../../indra/newview/pipeline.cpp) replaces `LLGLDepthTest trans_depth(GL_TRUE, GL_FALSE, GL_LEQUAL)` with `LLGLDepthTest trans_depth(GL_FALSE, GL_FALSE)`. The comparison reproduces both states on the GPU. It draws synthetic planes with the viewer's classic and PBR alpha fragment programs into D32F depth and RGBA16 transmission attachments. The first pass writes depth with colour disabled. The second multiplies RGB and keeps the nearest sheet depth with depth writes disabled. Both material families give the same outcomes below.

| Linear visibility | Depth tested | Test disabled | Expected |
|---|---:|---:|---:|
| Peak along an opaque edge in front of a 12.5% sheet | 29.31% | 12.50% | 12.50% |
| Wall with a 60% sheet in front | 60% | 60% | 60% |
| Wall with a 20% sheet behind it | 100% | 100% | 100% |
| Wall between both sheets, either draw order | 60% | 12% | 60% |
| Wall with the front sheet and a hidden solid alpha core | 60% | 0% | 60% |

With the test disabled, the nearer sheet supplies a depth in front of the wall while the RGB product includes the hidden sheet. The receiver cannot separate that product. The state change would affect static local-light tiles and the sun cascades that use transmission. The dynamic avatar pass runs without transmission.

The [independent Slang resolve](proof/transmission.slang) combines visibility and transmission on each ray before filtering. The [GPU test](proof/transmission_test.py) compares 1,117 receivers in each of ten scenes to a double-precision calculation. Maximum absolute error was 0.00000382 in linear visibility. It also checks stale owner, light and caster revisions, layer overflow, invalid addresses and missing roots.

The independent depth control moves a receiver along the same ray. A 60% pane at 2 m and a 20% pane at 5 m give 100%, 60% and 12% visibility at 1, 4 and 6 m. Inserting a solid wall at 4 m changes only the final sample to zero. The wall receives the front pane's light and blocks it from reaching the last receiver.

With only the area light in range there is **zero overshoot**. Varying the out-of-range shade lamp from zero to eight times the area light's incident intensity, or invalidating its pages, changed none of 769 wall samples. A nearer receiver retained the folded pattern within 0.0000015. A separate stress case deliberately allows both lights to reach the wall. Their sum matched independent contributions exactly on this device. The distances and intensities are fixture parameters.

The RTX 5070 Ti ran four fresh processes with five warmups and 31 timed dispatches each. The table gives the range of medians and the largest p95 in milliseconds for 262,144 receivers. Timers cover the compute dispatch and storage barrier. The small synthetic pages were already resident. The tests exclude page generation, materials, actual beam textures and presentation.

| Visibility work | Median range, ms | Largest p95, ms |
|---|---:|---:|
| Original weighted opaque control | 0.03658–0.03686 | 0.03789 |
| New kernel, opaque pages | 0.04051–0.04064 | 0.04189 |
| Area projector eligible, shade lamp out of range | 0.04682–0.04685 | 0.12003 |
| Both projectors eligible | 0.09146–0.09242 | 0.24901 |

#### Bulb inside a sheer shade

The flat patterned sheet above tests light selection. A separate [inside-out raster test](proof/shade.py) places a point source at the centre of an open shade and checks the [analytic exits](05-point-shadows.md). This combines coloured transmission and virtual point shadows. Neither has a Firestorm reference image.

| Receiver or map | Observed result |
|---|---|
| Six independent full faces versus 24 reassembled fine pages | All 98,304 texels identical in all four channels |
| Full faces and fine pages versus the ideal cylinder | Largest axial error 0.14659 mm |
| Six coarse roots versus the ideal cylinder | Largest axial error 0.16542 mm across 24,576 texels |
| 26 directions sampled inside and outside | Six axes, twelve edge midpoints and eight corners passed |
| 320 floor receivers | Correct opening, fabric and darker ring. Maximum absolute linear RGB error 0.00000470 |

The coarse roots exceeded the initial exploratory limit of 0.16 mm. The recorded test uses one stored code for the total difference between the ideal cylinder and the rasterized mesh. At 16 m in RGBA16 that is 0.24414 mm. Using reciprocal clip W instead of carrying a separate axial varying gave the same maxima. The comparison at matched resolution requires exact bytes. These measurements cover a stationary source and a single exit surface.

From the checkout root, run `python -B experiments/llrender/proof/projector_overlap.py` for the viewer comparison, `python -B experiments/llrender/proof/opacity_models.py` for the scalar storage models and `python -B experiments/llrender/proof/transmission_test.py` for the independent GPU experiment. The latter compiles Slang to GLSL 460 and executes it under OpenGL. It also validates SPIR-V 1.5 for Vulkan 1.2. The transmission and shade programs have yet to run on Vulkan. None of these commands starts the viewer.

#### Moving casters and page updates

The [GPU test](proof/page_build_test.py) now draws the opaque and transmitting geometry directly into virtual pages. The [measurements](evidence/page-build.json) cover one point light, six 128² faces and six 64² roots. Firestorm has no reference for this extension.

* With a leaf covering half the filter and a 60% red transmission sheet at either 1 or 3 m, the distant receiver saw 0%, 30% and 60% across the edge. The leaf was at 2 m. The occluded half contributed zero in both orders. With separate 60% and 20% panes at 2 and 5 m, a wall at 4 m received 60% and blocked everything behind it. The two sheets together transmitted 12% without the wall. Reversing draw order and coincident sheet depths passed separate controls.
* **Opaque depth survives overflow.** At `475162c1148` one three-sheet stack made four receivers on a common fine page and root fully lit. The expected red channels in order were 0 behind the stack and a wall, 1 for an overloaded open ray with tint explicitly unavailable, 0.12 through two clean panes and 0 behind a separate solid. The repaired lookup returned those values at both levels in both draw orders. In a nine-tap test, losing tint for one tap raised red from 0.12 to 0.217778, exactly the weight of the lost factor. Rebuilding with no overflow restored 0.12. This fallback still transmits too much light through the affected stack.
* With a duplicated flipped surface, the GPU received one sheet and a distinct rear pane. Red between them was 0.562493 and behind both 0.112499. Marking the two coincident faces as genuinely different sheets gave 0.316399 behind the pair. These tests use explicit surface identity before upload. The room packets cannot establish that identity from depth coincidence alone.
* A bare wall at z = 4 m lit correctly at the centre but received only 50% at x = 0.75 m under the constant-radius calculation. Inward taps placed the receiver behind its own surface. The [plane comparison](proof/page_resolve.slang) restored 100%. All 257 positions on a tilted wall crossing the −X/+Z edge remained visible at each resolution. A blocker 5 mm in front blocked every position at both resolutions. The grazing control explicitly flagged the bounded fallback. This reproduces a fault of the experimental kernel. The source of the recorded avatar flicker remains unresolved.
* A moving silhouette with an offset transmitting attachment crossed a page boundary and the +Z/+X face boundary, then disappeared. Including the starting pose, 25 poses × 193 queries agreed exactly with a complete GPU redraw on both submission paths. Headers, depths and active sheet data matched after canonicalizing atomic slot order. The independent analytic comparison reproduced device edge snapping for 11 primitive samples. Peak axial error was 0.1933 mm or less and the maximum sheet error was one RGBA16 code. Stale fine and root stamps yielded an explicit miss, a late old completion stayed unavailable, and a fresh root then a fresh fine page restored coverage.

#### Sheet capacity on recovered room geometry

The [CPU replay](proof/room_overflow.py) re-skinned available geometry for ticks 12, 14 and 16 of the earlier whole-avatar walk. It selected 16 nearby point lights per sample, 27 distinct lights in all. The [rasterizer](proof/room_overflow.cpp) counts transmitting fragments in front of the nearest solid hit at every root and fine texel centre. It tests cutout coverage with bilinear alpha, depth rejection and reversed winding separately. A light's own emitting object is excluded. No camera receiver weighting or projector cone is involved.

| Sample | Texels over two sheets, both resolutions | Fine texels containing solid depth | Solid texels unreachable under the old rule | Of those, texels fitting two sheets |
|---|---:|---:|---:|---:|
| 12 | 155,697 | 1,028,221 | 374,852 | 315,092 |
| 14 | 5,047 | 462,383 | 121,851 | 121,676 |
| 16 | 5,669 | 617,585 | 150,822 | 149,979 |
| Total | 166,413 | 2,108,189 | 647,525 | 586,747 |

Across 5,898,240 texel locations, **2.82%** exceeded capacity. One sample contributed 93.56% of the excess locations. The old rule rejected 263 of 1,152 fine pages and 109 of 288 roots. In 262 cases the rejected fine page also lacked a usable root. This made 30.71% of stored fine solid depths unreachable. Most (90.61%) were within capacity themselves. Restricting fragments to the modelled light reach still left 440,779 unreachable solid texels. A visible leak would additionally require a receiver behind the blocker.

The [Firestorm mask comparison](07-proof.md#cutout-shadow-pass) changed the replay's classic cutoff. Relative to using the PBR rule for all masks, two more texels exceeded capacity and 15 fewer solid hits were exposed to rejection. The same 262 fine pages lost both levels. The experiment's 0.02 and 0.98 blend thresholds remain explicit modelling choices.

The [capacity sweep](evidence/room-overflow.json) found a peak of 78 counted layers. Four slots still overflowed at 84,409 texels and eight at 22,198. Merging coincident 16-bit depths removed just three overflows. Counting at most one hit per object reduced the total to 1,715 by also discarding distinct crossings. Neither shortcut establishes physical identity. Keep two slots as a fast-path experiment. Compare a compact list of excess hits against a complete ordered ray reference before choosing a storage budget.

**Coverage limits.** The three samples contained geometry for only 2,003 of 17,515, 1,654 of 17,817 and 1,414 of 17,577 candidate objects respectively. Some meshes were incomplete. The main count omits unknown alpha modes, missing blend and mask textures and placeholder bodies. Missing sheets and missing blockers bias the result in opposite directions. The reported counts describe the recovered geometry under the stated material policy. They cannot establish a venue-wide frequency, a screen-space error rate or the cause of an observed flash.

#### What the three room captures invalidate

The [packet replay](proof/page_replay.py) checks 12 world samples in each of two later floor sessions and the original avatar session. Each also includes five startup packets. The generic journal reset on all 36 world samples. Every one contained two sky objects with unknown bounds. Excluding only the two sky types from local point-shadow work reduced resets to one per floor session. The avatar session still reset on all 12 samples.

Removing those resets **did not recover a single combined page** on the last transition of either floor session. Among changed caster bounds, two distinct boxes in the first session and one in the second each enclosed every unchanged point source. Conservative projection therefore touched all six faces of every remaining source. This is a property of the recorded bounds. It does not imply that the geometry fills those faces.

The [static trial](evidence/page-replay.json) considers 30 potential pages per eligible point source at sample 17. Choose a base at sample 16 using only the preceding history. In the table, a caster must be unchanged for three consecutive samples including sample 16, have known coverage and material classification and be independent of avatar poses. Any later change or deletion evicts the old static footprint. The moving set must still supply all other casters. New and changed sources retain no pages.

| Last transition | Eligible points | Potential pages | Combined retained | Static retained | Current overlay candidates |
|---|---:|---:|---:|---:|---:|
| First floor session | 216 | 6,480 | 0 | 3,095 | 13,382 |
| Second floor session | 145 | 4,350 | 0 | 1,538 | 13,481 |
| Avatar session | 66 | 1,980 | 0 | 1,498 | 3,789 |

Five and seven held samples increased apparent reuse by shrinking the base. For example, the first session retained 3,450 pages with seven samples but held only 282 base objects, leaving 17,175 for the overlay. Choose the policy by total work and coverage. Page hits alone reward nearly empty pages. The snapshots cover initial loading and have no continuous deformation or mesh payload. These are potential page counts, independent of actual receiver demand and GPU timing.

At the last avatar sample five animated mesh controllers still had unknown bounds. Nineteen objects were linked to them. The [viewer](../../indra/newview/llvoavatar.cpp) omits the control avatar's system body and uses its rigged volumes. M1SP v1 cannot certify complete current bounds for every volume in a linkset. The scheduler declines the combined shadow while such coverage is unknown. The static-only figure does not authorize sampling it alone.

#### Static and moving geometry on the GPU

In the [split test](proof/page_split_test.py) the scrim and wall live in ten static slots covering +X and +Z. Ten disjoint slots hold the moving silhouette and its transmitting attachment. Both sets must supply the same ray at a common valid resolution. The shader multiplies their contributions before filtering. The test removes fine or root validity independently in each set, including opposing failures where neither resolution is complete.

On both GL paths, 4,825 moving queries and a separate grid of 262,144 receivers were bit-identical to the combined map. All ten static pages including counters stayed byte-identical across 111 overlay updates. The [lookup timing](evidence/page-split.json) shows the cost. The core median rose from 0.06544 to 0.08384 ms for the grid. The layered submission gave 0.06570 and 0.08429 ms. The two sets add table and texture reads. Recovering that cost requires avoiding sufficient caster work. There is no measured net saving in the recorded rooms yet.

In the split overflow control, the two solids and a separate pane passing 20% red occupy one partition. The other contains the stack. Both solids blocked fully. The open overloaded ray retained the other pane's 20%, and the neighbouring complete stack passed 2.4%. Swapping partitions and forcing the common root gave identical colours. Aliasing two sheet ranges flagged the open rays and left both solid results at zero.

#### Page budgets under motion

The [scheduler and GL writer](proof/page_build_test.py) replayed a second movement with seven physical slots. Six held roots and the two demanded children competed for the last slot. In each scene 53 updates reused slots 46 times. The 50 receiver checks split into 24 fine, 24 coarse and two deliberately missing. A budget of two could not pay for the first job. Both receivers reported the miss on that display and recovered on the next. Every available sample retained the nearer shade with the moving receiver present. Repeating the test with a wall blocked every available sample.

The separate [many-light model](evidence/page-updates.json) runs 24 displays after warm-up with two requested pages per lamp per display. A work unit represents a clear or a caster. These units do not estimate milliseconds.

| Case | Fine | Root | Missing | Longest wait for fine detail, displays |
|---|---:|---:|---:|---:|
| 12 stationary lights and held pose | 576 | 0 | 0 | 0 |
| Moving pose, 24 pages and 72 units, roots pinned late | 72 | 472 | 32 | 10 |
| Same movement, current roots pinned before allocation | 288 | 288 | 0 | 1 |
| Same movement, 54 units | 144 | 432 | 0 | 3 |
| 36 lights, 24 pages and 72 units | 0 | 1,152 | 576 | 24 |
| Six moving lights, 12 pages and 72 units | 0 | 96 | 192 | 24 |
| Three lights, 12 physical slots | 0 | 96 | 48 | 24 |

Pinning preserved the necessary roots before eviction could claim them. Severe overload still lost coverage for one or two consecutive displays and exhausted all refinement capacity for the duration. This is a visible failure mode. Root admission, fine quality and missed coverage need independent counters. A low update time cannot compensate for missing shadows.

#### Page timings

The GPU timer enclosed submission on an RTX 5070 Ti with driver 621.47. Entries are median / p95 milliseconds over three 24-step walks after warm-up. Receiver rows include 262,144 queries. The cached row holds the initial pose. Uploads and diagnostic readbacks are outside the GPU queries. Each timer is read only after the series.

| GPU work | Core GL 4.6 | Optional layered draws |
|---|---:|---:|
| All pages, opaque only | 0.2483 / 0.4774 | 0.0088 / 0.3947 |
| All pages with transmission | 0.3602 / 0.5243 | 0.0177 / 0.5110 |
| Changed pages with transmission | 0.0298 / 0.7320 | 0.0163 / 0.8377 |
| Cached receiver lookup | 0.0676 / 0.0698 | 0.0677 / 0.0699 |
| All pages plus lookup | 0.3853 / 0.6157 | 0.0845 / 0.2548 |
| Changed pages plus lookup | 0.0967 / 0.4876 | 0.0836 / 0.4069 |

The 24 updates rebuilt 111 of 720 pages, including 33 roots. Grouping the old and new pose bounds and testing root faces before children reduced Python planning from 0.756 to 0.033 ms per step, with the same page set on each step. The larger envelope may retain extra pages for longer movements. Median core submission for drawing and lookup fell from 0.0946 to 0.0192 ms. Under layered draws the GPU medians were almost tied and Python preparation with uploads rose from 0.0736 to 0.1083 ms. Full layered draws are competitive for this tiny scene. Keep both paths until representative workloads establish a crossover.

Individual build timers had long tails. The measurements include driver scheduling and possible queue starvation. Separate trials cannot be added or subtracted to predict a frame. The test omits viewer extraction, skinning, material textures, lighting and presentation. It cannot certify 25 fps while walking. The Slang stages executed as GLSL 460 and their SPIR-V validated for Vulkan 1.2. The new page shaders have not run on Vulkan.

#### Attended comparison

Use [avatar-capture.cmd](proof/avatar-capture.cmd) once. Sign in manually, wait for the room to load and keep the avatar fully visible from behind. Walk past the bar twice along the same route, pausing at each end. Close normally. No recording, key press in the console, settings change or second login is needed. The launcher checks both binaries, all sixteen corrected vertex shaders and the stochastic lookup. A fresh private profile disables automatic login and credential saving. The existing M1 capture ceiling is 32,768 main displays.

The opt-in probe uses the same frame and pose for all three draws. For up to ten nearby stationary lamps with the avatar on the caster list, it tests one face per lamp, preferring chest, pelvis then knee. It copies neighbouring faces from the live atlas and rebuilds just the tested face on a private D32F target. Each submitted light draws normally. [The comparison](../../indra/newview/render_extract/avatar_gpu.h) replays its bound program, input buffers and uniforms over a private colour target with three depth bindings. These are the live atlas, the one-face replacement and the lamp's entire static atlas. The static control excludes all dynamic avatars. Transmission stays unchanged. The probe reads linear luminance over 5 × 5 patches at the projected joint centres and a lateral control, plus the main target before and after local lights. The samples precede forward transparency and tone mapping. A joint projection can land on clothing or another object. Missing, moving, unseen or unmeasured lamps cannot be cleared by a negative result.

The local session under `reports/llrender/observations/*-avatar/` holds `packets/angles.bin`, `packets/avatar.csv` and [the automatic report](proof/avatar.py) in `comparison.json`. Display numbers start at one. Use the same display and lamp to inspect the signed effect of replacing one face. Look for large repeatable changes on skipped faces with only the user's avatar in both caster lists, small age-zero differences, coincident changes in total lighting and a stable control. Compare the cadence before and after applying the measured delta. A difference on age-zero controls points to a different defect. If the strobe survives the fresh replay, local shadow age alone cannot explain it. Inspect the pre-light and post-light signals separately.

The packed build retains any visible joint. The sites bitmask uses 1 for chest, 2 for pelvis, 4 for left knee and 8 for the control beside the first available site. Missing fields are empty. The private [layout trace](proof/light_layouts.py) in `packets/layouts.bin` records submitted sizes on the same display, even when the avatar leaves the screen. It identifies adjacent pairs and excludes opposite faces. It also stores display clocks so completed records can be read with `--live` before shutdown. The launcher checks the counts and clocks against the main trace and writes `layouts.json`. A submitted face can be invisible or have zero lighting contribution. Keep pixel attribution separate.

The probe adds up to ten shadow draws, three scissored light draws per measured lamp, a private depth atlas (256 MiB at 8192²), a screen-sized RGBA16F target and a readback. Its timing cannot qualify performance. It requires the GL 4.6 M1 Windows build. Rebuild with the [diagnostic target override](proof/avatar.targets) on the configured M1 stage, keeping the original executable and PDB. The pinned evidence identifies the tested binaries on this machine. A rebuild requires repeating the startup and shader checks and recording the new digest.

```powershell
python -B experiments/llrender/proof/avatar_test.py --compare-readback
python -B experiments/llrender/proof/projector_test.py
python -B experiments/llrender/proof/avatar_rows_test.py
$props = (Resolve-Path experiments/llrender/proof/avatar.targets).Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B experiments/llrender/proof/observe.py --avatar --runs 2 --burst 2
experiments\llrender\proof\avatar-capture.cmd --check-only
```

### Room capture and independent replay

**One attended run supplies both geometry and lighting.** [room-capture.cmd](proof/room-capture.cmd) selects the separate `vulkanstorm-room-stream.exe`, checks its [startup identity](evidence/room-stream-startup.json) and the protected builds, verifies the sixteen corrected world vertex shaders and the stochastic filter, and requires 24 GiB free. It starts a fresh profile with automatic login and password saving disabled. Launching the executable directly leaves recording disabled.

1. Sign in at the club and keep the avatar fully visible from behind. Start moving as soon as the room is visible. During the first minute walk past the bar twice, pausing at each end. Include the plant, lamp and floor in the view if practical.
2. Stay in-world for about two minutes from entry and close normally. The first world geometry sample is due at entry. Up to eleven more follow at intervals of at least ten seconds. A busy writer delays the next sample. The avatar measurement runs at display cadence independently of these snapshots. Both can slow the viewer.
3. Let [the launcher](proof/room_capture.py) finish. It checks display clocks, computes the [whole-avatar report](proof/whole_report.py), joins lamp layouts to sampled displays and redraws the room offline. Missing measurements are reported separately. Keep every file under the ignored `reports/llrender/observations/<timestamp>-room/` directory private. It contains a profile, scene geometry, texture samples, diagnostic traces and locally rendered images.

Open [room-view.cmd](proof/room-view.cmd) to inspect the latest replay without a login. Drag to orbit, use the wheel or W A S D to move, Q and E for height, the arrow keys to step between poses, Space for playback, L for point lights and R to restore the recorded view. Before the first recording the control scene opens automatically. The sequence shows sampled poses. Timing between poses is illustrative.

#### Capture contract

The [adapter](../../indra/newview/render_extract/recorder.cpp) copies values on the display thread. [Admission order](../../indra/newview/render_extract/mesh_order.h) considers visibility, proximity to the surface and controller groups, including off-camera candidates. M1GM v3 stores repeated streams once per sample after a byte comparison. Each instance retains its own palette, transform and material. Limits are 384 MiB of stored geometry, 1.5 GiB expanded and 1,024 base images of 64 × 64 RGBA pixels. [Texture sampling](../../indra/newview/render_extract/swatch_source.h) can retain CPU thumbnails at successful upload before source data disappears. Geometry requires no additional downloads or GL readbacks. A worker validates the copies, expands bounds outwards and writes the [M1GM companion](../../indra/newview/render_extract/mesh_packet.h) before publishing the census. Tick, byte count and CRC bind each companion to its census. Each object and texture record carries a checksum.

The [volume reader](../../indra/newview/render_extract/mesh_source.h) takes indexed positions, normals, UVs, four joint influences and the current matrix palette. The [classic body reader](../../indra/newview/render_extract/body_source.h) takes active meshes and morphs. The [controller reader](../../indra/newview/render_extract/control_source.h) enumerates a root and its linked members independently. Accept the union of their posed bounds only when all expected members and generations agree, including rigid children. Retain the controller as a dependency and suppress a duplicate body. Missing skin data, pending rigging, invalid indices, omitted members or exhausted capacity leave coverage unknown.

The [decoder](proof/room.py) verifies the packet, re-skins in double precision and checks the reported bounds. It tracks separate geometry, material and pose revisions. Three stable samples admit an eligible independent caster to the static set. A transfer invalidates both footprints. Linked members stay on the moving side even during a held pose. Missing alpha samples prevent static promotion. These are candidate sets for subsequent page tests. Sparse samples cannot certify continuous visibility or shadow reuse.

#### What the independent renderer proved

The [GL 4.6 renderer](proof/room_gpu.py) runs [Slang](proof/room.slang) as GLSL 460. The same entries validated as Vulkan 1.2 SPIR-V offline. It subtracts the eye in double precision from palette translations, uses reversed D32F depth, classifies point lights in 16 × 16 tiles and submits indexed multi-draw commands. Masked surfaces test alpha. Blended faces sort by depth and preserve opaque depth. The batch replay reuses vertex and index storage when only the pose changes.

* The [nine-sample test](evidence/room.json) at 3,576 m produced identical bytes with 1, 2, 4 and 8 jobs. Thirteen corrupt pairs were rejected. A broken triangle and an absent child each prevented controller acceptance. The replacement child restored coverage with a new generation. Peak CPU to GPU positional difference was 0.00038 mm. All six levels of detail from the local packaged avatar meshes drew. The controls exercised UV transforms, cutouts, alpha blending, a 66th point light and a 10,001-part submission.
* The [native probe](evidence/room-native.json) used LLVolume geometry and synthetic weights. Across four poses it drew 432 triangles in 22 parts and resolved the controller each time. Removing light or blended surfaces changed colour while preserving opaque depth. A repeated view returned identical colour and depth.
* The [capacity test](evidence/room-pressure.json) filled 1,024 texture slots and exhausted the geometry budget in a 19,914-object scene. The first rejected object retained unknown bounds and forced invalidation. The admitted 19,910 parts used two indirect calls. All extra geometry lay behind the eye. Both the large scene and a subsequent small scene reproduced the original colour and depth exactly.
* The [60-body workload](evidence/room-bench.json) used repeated packaged geometry, twelve precomputed elbow poses, a moving camera and 66 point lights at 1280 × 800. One indirect call submitted 545,400 triangles. After eight warm-ups the 48 animated frames measured 3.10 ms median and 3.53 ms p95 including pose selection, GL, synchronization and full readback. The GPU interval covered clearing, tiled lights and drawing at 0.153 ms median and 0.383 ms p95 on an RTX 5070 Ti. The initial wall time was 25.68 ms. These measurements exclude live pose solving, streaming, shadow rendering, the rest of the world and presentation.

**Qualification boundary.** The cold and warm starts each produced five matching startup pairs with empty geometry. Only an attended session can establish what survives real loading, animation and visibility changes. Inspect `replay/replay.json` for incomplete bounds, absent casters, uncertain materials, missing textures, controller counts, uploads and poses before using a sample as a shadow reference. Compare the joined lighting measurements independently. The offline shading uses material factors, available base images, point lights and a diagnostic fill and key. Baked avatar textures, cloth motion, standalone glTF scenes, terrain, projector shading, virtual pages, coloured transmission and full viewer appearance are outside this replay. The live renderer remains unchanged. Real room cost and the walking target of 25 fps, preferably 30–35, remain open.

The [first attended geometry series](evidence/room-coverage.json) admitted 4,297,577,520 bytes of vertex and index data across twelve poses. Distinct streams accounted for 572,538,156 bytes. Capacity, late textures and incomplete linksets limit reuse. [Sharing identical geometry](evidence/room-uploads.json) within each GPU submission reduced measured uploads across the twelve replays from 3,903,005,668 to 1,806,899,948 bytes. All twelve colour and depth hash pairs matched. This measures transfer volume on replay only.

### Measuring the visible avatar

The [first attended lighting trace](evidence/room-lighting.json) establishes a scheduling defect. All 16,442 current-face controls matched. In 3,019 of 10,917 stale-face comparisons, redrawing the same pose changed a recorded patch. The stale work was waiting behind the 24-tile own-avatar limit with at most 3.1631 ms charged against 4.5 ms. On displays 2891–2896 a projector repeatedly lost its contribution at the chest while the same-pose refresh remained lit. That file contains only joint averages. It cannot recover the visible extent of the flash, the back or the whole avatar. It cannot establish that this defect accounts for every flash.

The new unit of measurement is the area of the complete visible self avatar on each main display. [Draw ownership](../../indra/newview/render_extract/whole_avatar.h) follows body, eyes, clothing and attachments. A private depth pass replays opaque self draws and compares each pixel to the completed scene depth. The forward pass separately records maximum surviving self alpha against that opaque depth. The union counts overlap once. Equal depth ties, other translucent layers, impostors and stochastic resolution limit identification of the final visible surface. Alpha coverage is potential coverage.

The [Slang compute pass](proof/whole.slang) examines every pixel at native resolution. It retains coordinates, coverage and linear luminance before local lights, after local lights, after forward drawing and in two isolated lamp sums. It also retains a quantized, clipped mean outside the avatar. The [four-slot readback](../../indra/newview/render_extract/whole_gpu.h) accepts up to 4,194,304 viewport pixels. The private file stops at a complete display within 16 GiB. Missing displays and resizes break temporal comparisons.

* **Same pose.** Compare live shadows to a private atlas that refreshes eligible stale faces together for overlapping and departing self casters. Preserve neighbouring faces and transmission. Measure the signed difference on every opaque self pixel. Report skipped lamps, untouched controls, overlap and the fraction exceeding 0.01 linear luminance in each direction. This reporting threshold never selects pixels for recording. Alpha-only pixels have no deferred-light attribution.
* **Across displays.** Compare shared screen coordinates and count entered and departed pixels separately. Motion, occlusion and changing light can all cause temporal differences. The post-light estimate adds only the paired difference at that display. It cannot predict the final forward result. A changing outside mean can identify broad scene changes but cannot locate them.
* **Back.** Retain the full silhouette and additionally report the area one shoulder span wide along the projected pelvis-to-neck axis when the pelvis faces away from the camera. This projection can include hair or clothing. It does not label anatomy or restrict the light selection.

The [GL fixture](proof/whole_mask_test.cpp) exercised foreground occlusion, overlap, empty coverage, resize, state restoration, a private lamp pair and fenced readback. The [report tests](proof/whole_report_test.py) include a broad change entirely outside the original patches. These are diagnostic controls. Live appearance and uninstrumented walking performance require separate evidence.

### Whole-avatar walk

The [anonymous walk summary](evidence/whole-avatar.json) covers all 1,719 recorded main displays over 196.14 seconds. The silhouette was visible on 1,714 displays. It covered 217,246,889 pixel observations, including 19,829,582 with forward alpha and 16,859,472 shared by opaque and alpha. Of the 214,009,473 paired opaque observations, 7,239,287 brightened and 1,100,786 darkened by more than 0.01 linear luminance when stale dynamic shadows were refreshed. All 396,589 observations on the three no-refresh controls matched exactly. The comparison made 66,237 paired light submissions with no binding skips. Refresh counts include attempted work before light culling.

**The largest affected area was a sudden loss of light.** At display 1559, 178.166 s into the walk, the ordinary path completed 24 updates in 2.744 ms. Replaying the same pose with refreshed shadows changed 75,863 of 130,233 opaque pixels (58.3%). Across the rear torso projection 27,165 of 38,942 changed (69.8%). The private maps show the shoulders, back, arms, clothing and legs changing together. Four opaque pixels reach the bottom edge. Only visible surfaces count.

| Linear luminance averaged over each opaque region | Display 1558 | Display 1559 | Display 1560 |
|---|---:|---:|---:|
| Whole avatar after local lighting | 0.09719 | 0.01949 | 0.08845 |
| Whole avatar with the measured shadow correction added | 0.09811 | 0.09675 | 0.08880 |
| Projected back after local lighting | 0.10174 | 0.01806 | 0.09706 |
| Projected back with the measured shadow correction added | 0.10175 | 0.10521 | 0.09718 |

The measured back recovered in 101.1 ms. The outside mean fell by just 0.00060 on entry to the dip. The same-pose lamp comparison removes the collapse while keeping pose, light uniforms, neighbouring maps and transmission fixed for that display. The effect repeats. At least half the opaque silhouette changed in 13 displays, and at least half the projected back changed in 84. Across the run 1,224 displays reached the tile limit, 551 reached the time limit and 62 reached both. All changes above threshold coincided with a binding budget. This establishes stale dynamic shadows as a cause of the large flashes. It cannot identify a single responsible lamp or prove which caster in a shared face blocked it.

**Temporal test.** For three consecutive displays, count a reversal if the middle regional mean lies at least 0.01 outside the interval between its neighbours. Count both bright and dark swings. Allow new reversals after correction. The wider comparison uses every three-display window with matching viewport and paired coverage. The second comparison also checks visibility overlap, changes in opacity, frame continuity and a maximum 250 ms interval. Both retain fast movement. Windows can overlap. The camera, pose and visible surfaces can change.

| Opaque region | Windows | Before local lights | Measured after local lights | Estimated after refresh |
|---|---:|---:|---:|---:|
| Whole visible avatar | 1,703 | 0 | 74 | 0 |
| Projected back | 1,683 | 0 | 114 | 7 |
| Whole avatar with stable coverage | 1,390 | 0 | 45 | 0 |
| Projected back with stable coverage | 1,388 | 0 | 71 | 5 |

Zero above this cut does not mean zero variation. At 0.005 the wider whole-avatar count went from 131 to 7, including five new reversals. Among the seven remaining back reversals at 0.01, six persisted and one newly crossed the threshold. In the stable-coverage subset, the five residual camera positions span 1.895 m across three traversals. At displays 710 and 711 all 255 submitted projectors and 16 point lights remained present. No common change in lamp membership or face layout explains all five. Physical light boundaries and other local-light effects remain possible. The wider series also includes display 436 across a long interval and display 968 across changed coverage.

The [event report](proof/whole_events.py) separately counts spatial changes on shared coordinates. This catches broad changes even when other pixels cancel them in a mean. For example, at display 94 during loading, 113,679 shared pixels brightened after forward drawing. A comparably large change was already present before local lighting. Shadow refresh cannot explain it.

**Scope.** The diagnostic left the live scheduler and fixed world shaders intact. It measured 8.90 displays/s excluding geometry-copy intervals while duplicating draws, refreshing shadow tiles, running the compute pass and recording pixel data. This cannot qualify the 25 fps walking floor or 30–35 fps goal. The twelve new geometry samples all replayed independently. Seven of ten controller observations resolved. Missing geometry and textures still limit the room reconstruction. The pixel measurements came directly from the live main view. The independent room replay cannot substitute for them.

### Dynamic shadow walk

**Reject fixed-only fallback for the visible avatar.** The [current-pose scheduler](05-point-shadows.md#current-pose-scheduling) reached the room with the [qualified executable](evidence/schedule-startup.json). The [walk](evidence/schedule-walk.json) recorded 7,123 main displays. Of these, 7,121 had a scheduler update and two lacked one. No update reported a live dynamic face marked with an older frame. That test cannot inspect actual depth or the age of the fixed scene.

The first 100 seconds at 2560 × 1350 yielded 790 successive measured displays, including 603 with a visible avatar. Across the 76,866,452 visible pixel observations, 75,536,432 were opaque pairs and the rest were alpha alone. The comparison independently redrew eligible faces for the same pose, including the ones already selected. It completed 23,074 lamp comparisons with no reported skips. The reference shares the old body's missing shadow dispatch, a 24-caster limit per face, placement, fixed depth, bounds and eligibility checks. It isolates scheduling error. It cannot certify absolute shading or measure shadow error on alpha-only pixels.

| Region | Paired opaque observations | Dense redraw darker by more than 0.01 linear | Dense redraw brighter by more than 0.01 | Live mean reversals at 0.01 | With estimated dense correction |
|---|---:|---:|---:|---:|---:|
| Whole visible avatar | 75,536,432 | 1,700,110 (2.25%) | 0 | 2 / 597 | 2 / 597 |
| Projected rear torso | 21,615,386 | 693,358 (3.21%) | 0 | 1 / 589 | 1 / 589 |

Both series have zero reversals at this threshold in 547 stable-mask triplets. The remaining broad-series reversals persist in the estimate. The two walks have different paths, scene loads and time distributions. Use within-display pairs to test a change. The triplet rates alone cannot identify its effect.

The worst absolute area was display 588 at 71.430 seconds. Of 324 dynamic face requests, 14 ran, 231 were deferred for time, 78 for count and one was invalid. The independent pass compared 32 lamps, with 55 of 66 eligible faces lacking a current layer. It darkened 36,836 of 128,585 avatar pixels (28.65%) and 20,489 of 37,831 rear torso pixels (54.16%). The affected rear fraction was 0.06%, 20.53%, 54.16%, then 0.34% on displays 586–589. The trace cannot assign that difference to an individual lamp. The dominant failure on this display is missing occlusion.

The timing phase disabled duplicate draws, comparisons and pixel recording. The planned three-minute window included 2,103 moving intervals at 26.416 displays/s with 852 over 40 ms. Median and p95 were 38.51 and 52.22 ms. Dynamic group CPU work took 4.47 and 4.54 ms, with a GPU timestamp span of 1.94 and 5.59 ms. These intervals can overlap. The full 5,004 moving intervals averaged 23.618 displays/s, including a tail overlapping single-threaded geometry analysis. Camera translation is a motion proxy. Neither series qualifies a sustained 25 fps floor.

### Exhaustive avatar walk

The [second candidate](05-point-shadows.md#exhaustive-current-pose-reference) drew every requested dynamic group. [Measured results](evidence/complete-walk.json) span 668.59 seconds from the first main cull. The first 279 displays had no visible avatar. The first visible pixels appeared at 35.669 seconds. The measurement kept running during loading, walking, occlusion and stops. Each pair uses one camera, pose and crowd state. No route matching is needed.

| Same-pose comparison | Displays | Paired opaque pixel observations | Different stored lamp sums |
|---|---:|---:|---:|
| Whole visible avatar | 3,588 | 470,863,796 | 0 |
| Whole avatar during camera translation of at least 0.30 m/s | 2,560 | 334,739,633 | 0 |
| Projected rear torso | 3,338 | 124,569,241 | 0 |
| Projected rear torso during translation | 2,368 | 89,287,549 | 0 |

Across 3,956 updates the scheduler drew 445,299 lamp groups covering all 1,254,974 requested dynamic faces. Peak demand was 742 faces. All 7,649,932 admitted caster visits reached the face allowlists. The body route recorded 5,721,909 eligible opaque dispatches and 3,124,675 nonempty joint mesh submissions. No update reported stale flags, invalid groups, time or count drops, rollback or skipped lamp comparisons. Across 100,811 lamp comparisons the redraw found no missing dynamic layer on 534,016 candidate faces. The viewer and the private redraw agreed exactly at half precision. These counts include repeated draws and samples of the same objects.

**The strict all-display check remains open.** All 3,958 displays had geometry records. The first had no update or visible avatar. The last repeated frame 39,437 after a resize. The last two displays have the same camera, viewport, light layout and visible masks. The [terminal check](evidence/complete-motion.json) found different forward values at 138,096 of the 138,776 covered pixels. The second display had no new scheduling pass or lamp redraw. Its 136,501 opaque observations remain unpaired. The verifier retains this failure and never substitutes the previous result. The ordinary update comparisons cover 479,137,542 visible observations including 8,273,746 alpha-only observations. Shadow attribution is unavailable on alpha alone.

**Remaining changes.** The [motion analysis](proof/complete_motion.py) retains every stable-mask triplet from the walk. At 0.01 linear luminance the whole avatar had 7 reversals across 2,847 windows and the rear torso 18 across 2,752. Every reversal survived the independent redraw. With the camera held on both steps the counts were 0 / 306 and 0 / 302. Allowing at most 25 cm of translation and 10 degrees of rotation per step gave 0 / 787 and 1 / 744. The one rear event at 476.913 seconds coincided with a fall in the projected opaque torso area from 56,077 to 50,690 to 47,529 pixels. Surface motion, lighting and occlusion remain possible. These comparisons isolate missing dynamic layers. They do not prove that the two paths agree with the physical scene or that every venue shadow is correct.

### Triangle density

The [projection replay](evidence/schedule-triangles.json) covers the inferred camera-followed body and its 390 linked non-HUD objects in six loaded censuses from the **earlier** walk. Across 142 ideal face views at a hypothetical 512 × 512 interior, 99.89% of valid triangle projections had area below one texel squared. Even excluding zero recorded base alpha, 99.78% of 40,245,016 projections were that small. They supplied 81.25% of summed projected area in that subset. They can overlap, be occluded or be discarded by materials. This is a geometric measure, independent of actual visibility. Dropping small triangles solely by area would jeopardize coverage.

The [controlled GPU sweep](evidence/triangle-cost.json) held depth byte-identical across 294,912 samples in 72 tiles, with one indirect draw per pass. On this RTX 5070 Ti, median GPU time went from 0.03485 ms near one triangle per texel to 0.75424 ms at 32. This measures a tessellated opaque square, with fixed coverage and resident geometry. A shadow texel, a triangle and a virtual page are distinct. Dense geometry can cost substantial work even when the number of written texels stays constant.

The [captured geometry replay](evidence/triangle-replay.json) included all 1,580,412 recovered triangles at tick 17, including 8,796 system-body triangles. On 24 admitted faces at 256 × 256, conservative cluster culling preserved all 1,572,864 D32F values. Rendering the rejected clusters alone covered zero texels. The same test passed with only nonzero recorded base alpha. The two opaque interpretations differed at 622 texels on 16 faces, including 40 that lost coverage. This is a material-policy sensitivity check. Treating every part as opaque cannot resolve actual texture discard or coloured transmission.

### Venue shadow formation

The [layout audit](evidence/venue-layouts.json) counts all 2,378,677 submitted faces in the exhaustive walk. The dynamic scheduler can draw every requested avatar layer while the lamp supplied to the lighting pass still has missing or unequal faces. These are separate decisions. The [lookup builder](../../indra/newview/llprojectorshadows.cpp) accepts faces with a placement, completed depth and a pose compatible with the newest drawn face. The [cube filter](../../indra/newview/app_settings/shaders/class1/deferred/shadowStochasticUtil.glsl) returns unit visibility when the selected cell has zero width, both before and after the normal offset.

* **Incomplete lamps.** At least one lamp was partial on 3,050 of 3,958 displays. The required face mask follows the producer's field of view and aspect tests. Compared with that mask, wide projectors lacked 52,200 face submissions, including 12,515 missing front faces. Point lights lacked 748. The longest continuous partial projection lasted 533 displays. Lamps with no submitted faces are invisible to this count.
* **Unequal sampling.** At least one adjacent pair differed in width on 3,914 displays. There were 152,097 unequal pairs. A 64-wide tile has 32 interior texels after the two guards. A 1024-wide neighbour has 992, a 31-fold change in linear spacing at the boundary. The two failure modes can affect different lamps. Only 196 lamp submissions had both conditions.

The [GL study](evidence/venue-seam.json) used every size pair seen in this walk with the unchanged filter, a synthetic 1.65-radian projector, a white cookie, a wall at 4 m and a blocker at 2 m. Dropping the front face of a fully blocked field admitted the full incident shadow factor there. After the fixture cone falloff, peak leakage over the wall reached 0.431. Dropping the side face instead gave 0.066. Restoring both returned the entire tested field to zero.

For the sloping edge, compare receivers 0.02 mm apart at the same screen coordinate. Across nine blocker offsets, all 20 unequal ordered combinations had a larger median peak visibility jump than either corresponding matched control. Raw jumps ranged from 22.1% to 47.9% for unequal sizes and 0.02% to 0.47% for equal sizes. The cone attenuates the raw jump at this particular seam. The point-light case has no projector cone. Coarse equal sizes can still give inaccurate edges. These controls demonstrate mechanisms. The trace has no venue pixel map, visibility at each surface or light-specific receiver history, so it cannot locate the reported defects.

**Publication experiment.** Require the whole projection at one common resolution with current light, fixed-scene, dynamic-pose and material revisions. Publish a complete lower level if available, otherwise request missing work before lighting. The [offline replay](evidence/venue-publication.json) tests every subset of representative projection masks and injects stale revisions. Of 590,292 lamp submissions, 54,087 would require work under this rule. Matching each lamp's finest submitted width requires 52,948 missing faces plus 70,696 redraws at higher resolution. Peak demand is 43,315,200 texels per layer before packing losses, additional layers, unseen lamps and concurrent versions. The uniform 64-wide root alternative peaks at 5,201,920 texels. This models requests. Only a fresh draw can supply the missing depth and transmission. The live viewer's lamp publication policy remains unchanged.

### Point-light detail and resizing

**Visible steps recur over sustained sequences.** In the 09:26:21 recording, examine the lower arc beneath the wooden table over all 510 frames from 03:04 to 03:21 exclusive. A 210-column strip passes contrast and coverage checks in 211 frames across eight windows. The other 299 remain unclassified. Recentring on a comparable horizontal shadow chord in three passes gives the following results. Each value is the median RMS vertical departure from a cubic in screen pixels. A 5 × 5 mean suppresses fine parquet texture before thresholding at Y ≤ 24.

| Time in clip | Frames | Chord width | Arc residual | Excluding near repeats |
|---|---:|---:|---:|---:|
| 03:05.933–03:07.033 | 34 | 477.5 px | 3.96 px | 3.98 px |
| 03:09.167–03:10.133 | 30 | 491 px | 3.21 px | 3.21 px |
| 03:13.567–03:14.533 | 30 | 496 px | 1.94 px | 1.94 px |

The ordering survives Y cuts of 23 and 25 and a 7 × 7 mean. These measurements use a different detector from the earlier pair. Other independent sequences include an oblique dark arc across parquet in the 10:48:30 clip (83 frames starting at 02:13.600) and the wardrobe edge in the 15:25:59 clip. At 04:25.767 in the latter, the largest positive vertical step across adjacent columns changes from 7–13 pixels over 65 frames to 3–4 over 26. The finer steps persist over 32 frames on return. The adjoining floor contour changes at the same instant. Viewpoint, materials, texture, changing highlights, repeated frames and encoding limit this evidence. No video identifies the contributing light, its type, or a particular map update.

**Point lights only.** The [three-walk survey](evidence/point-density.json) covers 12,800 displays and 1,015,730 submitted point faces. On 6,309 displays at least one point light had all six faces at 64 × 64. Each has a 16-texel guard per side, leaving 32 × 32 inside. At 4 m axial distance a texel spans 25 cm on a face-parallel receiver. In the last walk one light stayed at this level for 426 consecutive displays spanning 70.83 seconds. Across 169,603 lamp submissions, 34,671 were uniformly at the minimum, 46,612 were complete with mixed sizes including the minimum, and 719 were partial. Counts describe availability, independent of how much light reached the screen.

**A resize can introduce false shadows.** The recorded viewer could expand old point depth with two nearest copies in `blitTile`, then mark the tile `lowres`. A 64 → 256 change expands the 32-wide interior to 224. One depth then represents a 7 × 7 block, but each lookup uses the destination ray spacing and the depth bias for that spacing. On a slope, a repeated depth can put the receiver behind its own surface. The walks have 1,561 consecutive face changes from 64 to 128 and 257 from 64 to 256. The trace lacks the actual producer grid and whether the copy survived until lighting. Complete scheduling redraws affected dynamic bases before publishing the pose. These transitions alone cannot count visible failures.

The [controlled replay](proof/point_quality.py) uses three recorded cameras, 36 in-range point-light observations and all recovered visible floor positions within reach at 1024 × 640. Each of **5,221,386** lamp and floor pixel pairs has an independent [double-precision ray](proof/point_rays.cpp) through the same two-sided solid geometry. The OpenGL 4.6 run uses the [Slang room rasterizer](proof/room.slang) and the viewer cube filter with its normal offset on a planar surface. Every face is present at the same width. Each GL depth expansion matched integer replication at every texel.

| Lookup | Disagreement with centre ray | Within the edge band | False dark on unobstructed plane |
|---|---:|---:|---:|
| Fresh 64 | 6.48% | 42.18% | 49,649 |
| 64 stretched to 128 | 10.86% | 43.55% | 401,558 |
| 64 stretched to 256 | 17.28% | 44.48% | 962,839 |
| Fresh 128 | 3.00% | 31.85% | 22,804 |
| Fresh 256 | 1.36% | 19.59% | 1,076 |
| Fresh 512 | 0.88% | 13.57% | 0 |
| Fresh 1024 | 0.50% | 7.87% | 0 |

Visibility below 0.5 counts as blocked. The edge band includes 321,565 pairs within three four-neighbour steps of either side of a true occlusion boundary. The last column replaces all scene depth with an analytic infinite floor for the same rays. All should be lit. Relocating the 64 tile unchanged, preserving its sampling grid and guard in each larger allocation, reproduced every original visibility value with both filters. It preserves the original quality until a real replacement exists.

The [experimental Slang lookup](proof/point_plane.slang) tests the receiver plane at each of four actual texel rays. With 1 mm normal bias it kept every unobstructed sample lit at all five sizes. At 64 it still disagreed on 42.64% of edge pairs. At 256 this fell to 17.07%, at 512 to 8.53% and at 1024 to 4.20%. The test changes filtering, bias and softness together. It evaluates hard shadow placement and supplies no general soft-shadow replacement. [Detailed measurements](evidence/point-quality.json) include both directions of error, a second absolute threshold and each camera separately.

Use the [native grid rule](05-point-shadows.md#filtering-and-visual-stability) and refine visible contours before choosing a fixed minimum. The experiment excludes unrecovered objects, avatar groups, cutouts, transmission, screen contact shadows and final material lighting. The fixed aspect and height-based floor mask are replay choices. No video is time-aligned to these packets. The [subsequent pre-M3 quality work](09-point-quality.md) changes point-face publication in the viewer and evaluates the new filters and caster approximations independently.

On the original host, run the following from the repository root. The private masks can be generated with `--private <output-folder>`. Omit `--verify` to run the GL controls without requiring identical device and compiler hashes.

```powershell
$proof = 'experiments/llrender/proof'
$obs = 'reports/llrender/observations'
$env:TEMP = $env:TMP = (Resolve-Path '.fixture-tmp/m01').Path
python -B "$proof/point_density.py" "$obs/20261218-183044-room" "$obs/20261218-185241-pose" "$obs/20261218-190745-complete"
python -B "$proof/point_quality.py" "$obs/20261218-183044-room" --verify
```

### Qualification and local use

The [native fixture](proof/extract_test.cpp) and [cross-language tests](proof/extract_test.py) exercise ten samples at 1, 2, 4 and 8 jobs. They cover unstable input ordering, ordered UI, alpha and joint edits, light changes, off-camera motion, hidden and deleted objects, slot reuse, stale tickets, gaps, rebase, missing bounds and malformed packets. Both recorded viewer starts independently reproduced five identical packet hashes, with 16 widget submissions in the first sample and 73 in each later sample. These startup packets contain no world objects.

The five-frame native trace fixture separates a rebase from a held view and distinguishes reordered lamps, changed radius, tile redraw and relocation. In the fixed synthetic scene, the observed pitch sequence followed by two held displays retains all 126 point-shadow pages, including one in-flight update. The later [room packet analysis](evidence/page-replay.json) covers the revised bounds producer. Coverage for animated mesh linksets and the packed avatar diagnostic still need in-world qualification.

The Windows build is RelWithDebInfo with Tracy CPU/GPU, local on-demand capture, staged runtime, plugins, shaders and assets. No installer was generated. From the repository root on the provisioned Windows host, use these commands.

```powershell
$proof = 'experiments/llrender/proof'
& "$proof/windows.cmd"
python -B "$proof/run.py" --check-inventory
python -B "$proof/observe.py" --runs 3
python -B "$proof/observe.py" --experiment
python -B "$proof/observe.py" --experiment --disabled --runs 1
python -B "$proof/observe.py" --runs 1 --burst 8
python -B "$proof/observe.py" --experiment --runs 1 --burst 8
```

The Windows helper needs MSVC and the Windows SDK. The image observer uses Pillow and the summaries use NumPy. The harness expects a verified local extraction at `.fixture-tmp/m01/fs/Firestorm-Releasex64.exe` and the staged experiment at `build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-bin.exe`. The two products have separate scratch profiles. Do not sign into automatic login-screen runs. The observer never signs in or submits credentials.

Only attended sessions use [qualify.py](proof/qualify.py). It opens a fresh M1 window and waits for a manual sign-in. The standard session below samples three groups of client images after world entry. Use `--resume <directory-name>` to attach to that same standard session. With `--trace` it attempts a 14-second trace on the viewer's own loopback listener. Leave the client visible. Replay a completed packet directory with `python -B experiments/llrender/proof/replay.py <directory> --require-world`.

```powershell
python -B experiments/llrender/proof/qualify.py --wait 0 --trace --burst 8 --expected-sha256 62bd91d4fd8413d31c6c0e38e7207c34557a1a7b7851156bdafb09e73be76817
```

The hash above identifies the tested local build. A rebuild needs its own verified digest. Append `--check-only` for preflight. With `--wait 0` the observer follows the launched process through manual sign-in. The bursts are due about 15, 45 and 80 seconds after world entry. For the latter two, hold the same view just after a tilt, reverse and hold again. Exit the viewer normally to flush the frame trace. Run `python -B experiments/llrender/proof/tilt.py <packets>/angles.bin --out <private.csv>` locally. Keep the two captures separate if their times do not overlap. The signed reference needs its own matched observation before classifying a discrepancy.

Keep raw observations private under ignored `reports/llrender/observations`. Client pixels may include chat and names. Scratch profiles and traces may also contain private data. The committed records contain only numeric summaries, hashes, product and hardware information. Never stage that directory.
