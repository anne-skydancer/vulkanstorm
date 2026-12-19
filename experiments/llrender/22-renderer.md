<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 22 · The replacement renderer and the first moving scene

[Design index](README.md) · [Live viewer experiment](21-grid-receiver.md) · [Remaining viewer work](23-cutover.md)

The [native replay](proof/scene_replay.cpp) renders a moving scene from indexed geometry through final color and picking. It uses the proposed GL 4.6 device, Slang compiled to GLSL 460 and the same dependency compiler as the larger view scheduler. The [proxy viewer](20-proxy-lamps.md) supplied the 15.60 FPS profile. After the [grid visit](21-grid-receiver.md) the [resident viewer](24-residency.md) became the visual baseline. The [M4 world tests](25-world.md) retain this chapter’s direct replay as a control. The replacement runs offscreen.

## From a simulation tick to an output

1. **Freeze the tick.** The viewer owns mutable drawables, joints, assets and network completions. A single producer publishes an immutable [scene](core/scene_lists.h). Keys contain slot and generation. Drop removed identities, reject stale replacements and keep the prior publication intact on failure. Subtract frame anchors before adding small local displacements. Invalidate reuse on origin changes, world transitions and skipped ticks. One pose source can feed multiple parts. The visible geometry, reduced lamp caster and fixed candidates have distinct lifetimes.
2. **Choose the work per consumer.** Build candidate lists once per distinct camera policy and mask. Preserve order and distinguish lamp eligibility from nearby membership. View-dependent visibility, actual transparent order, material readiness and projector selection follow this stage. Fold compatible requests into a [view family](core/view_family.h) with one presenter at most. Separate different disclosure policies. The [compiler](core/frame_plan.h) works back from requested outputs and rejects incomplete or ambiguous dependencies. A pick-only request needs no lighting, post or HUD. Login, map and bake each have their own producer.
3. **Establish light space once.** Use camera-independent projection, author geometry and material revisions, and the union of receiver demand before issuing work. Keep the two-slot reference, dense cubes, virtual pages and optional transmission independently selectable. Only the extension route uses the dedicated moving proxy stream. Firestorm comparisons use unshadowed points and scalar projector shadows. The directional producer has its own caster policy.
4. **Order the view.** For a world view, produce masked opaque surfaces and depth, illuminate, apply sky and fog, compose far-side transparency, water, then near-side transparency. The water side belongs to the individual camera. A mirror can have the opposite order from the main view. Probes sample the previous complete generation. Declare mirror dependencies explicitly. Export linear probe results before display mapping. Separate the processed world, HUD and final display. Tiles and panoramas cannot acquire the display through a world request.
5. **Lower to physical work.** Resolve immutable draw lists and pass semantics into backend commands. The [resource planner](core/resource_plan.h) tracks reads, writes, versions, subresources and cross-frame dependencies. The [GL device](gl46/device.h) owns the context-bound operations, admission budget, upload ring, reset detection, timeline and retirement. The [indexed queue](gl46/raster.h) admits compatible buffers, texture reads, depth and color outputs before issuing draws. State is explicit. Its ordinary attachments clear on load. The [Vulkan adapter](vk/synchronization.h) translates physical dependencies separately. The scene itself has run on NVIDIA GL only. No compute stage is needed for this replay.
6. **Deliver only the requested product.** The host resolves the graph export table including tap, texture, format width and extent. A [batch](core/presentation.h) accepts indices and crops, charges the full copied surfaces and binds each pack to its exact source, dimensions, device and submission. It polls the owning queue. Recheck world, surface, policy and recipient generation before consuming and immediately before delivery. Retire a cancelled pack on the original device. After old-device teardown, explicitly abandon the old epoch. Never send its handles to a replacement context.

The general view plan represents groups of work, including CPU publication and export side effects. The GL replay uses a concrete graph for the first scene. General lowering of every group and a window presenter are still required. The [cutover ledger](23-cutover.md) specifies how to move this boundary through the viewer without two owners of the same context.

## Admission on recorded inputs

The [M1SP adapter](adapters/scene_extract.h) and [fixture](proof/scene_lists_test.cpp) replayed seven independent sessions. Of 95 samples, ten came from two startup-only sessions. The others produced 2,909 view records sharing 171 lists before culling, 734,020 admitted draw candidates, 1,308 pose sources, 16,868 eligible lamp observations and 15,778 eligible nearby observations. These are counts across samples. Another 241,332 face observations remained unresolved. An eighth, older session failed canonical byte validation, also rejected by the independent decoder. It is excluded. Treat missing data as a migration requirement.

The fixture also holds caster revisions and allocation fixed to isolate changes to eligible nearby wide projectors. For this control, use an exact transform, FOV and radius comparison. Ignore attached projectors. Evict on disappearance. No threshold hides a small movement. This question differs from measuring the viewer's own interpolated shadow draws.

| Session in chronological order | Samples | Wide face observations | Cold | Changed projection | Reusable in frozen room |
|---|---:|---:|---:|---:|---:|
| 1 | 17 | 10,744 | 1,144 | 125 | 9,475 |
| 2 | 17 | 7,483 | 948 | 275 | 6,260 |
| 3 | 17 | 1,068 | 98 | 0 | 970 |
| 4 | 17 | 4,818 | 1,157 | 75 | 3,586 |
| 5 | 17 | 11,239 | 1,039 | 250 | 9,950 |
| Startup pair | 10 | 0 | 0 | 0 | 0 |
| **Total** | **95** | **35,352** | **4,386** | **725** | **30,241** |

For samples 9–17 of session 5 the native scheduler produced 1,039 cold, 200 changed and 8,092 clean observations. The separate [motion analysis](evidence/lamp-motion.json) identifies five moving five-face projectors in each of the eight intervals. These older censuses establish a mechanism that can require 25 face updates. They cannot establish which lights moved in the later Tracy run. M1SP lacks authoritative mesh, opacity texture and final draw revisions. The frozen-room result grants no reuse authority to the live viewer.

## Fixed depth and dynamic coverage

The [lamp control](core/lamp_plan.h) takes full group masks and per-face projection, allocation, opaque and tint revisions. It unions compatible moving masks across views. Reuse requires consistent identity, policy, device and complete current stamps. A camera move alone does not dirty the fixed revision. An emitter translation can change every face. An animation of the cookie or color alone can leave depth valid. Every physical reassignment must evict the previous owner or change its allocation generation. Cache lifetimes belong to a single display owner. Finish every submission, including failures.

The [native schedule tests](proof/view_family_test.cpp) exercise 48 combinations, mixed water sides, restricted exports, stale tickets, cancelled recipients, cross-device replacement, publication failure and retry. A synthetic set of 195 five-face lamps draws 975 faces cold, zero with only moving-caster coverage changes and 25 after moving five lamps. One local edit dirties one face. Only dirty faces become raster targets. Publish the resulting table with the retained faces and omit an incomplete group's shadow until full repair succeeds. The consuming light loop still evaluates its direct illumination.

The GL retention test gives three independent 512² D32F images the same starting depth. Removing a shadow-only blocker changes **1,001 texels** on one face and zero on either neighbor. The next step writes the depth back and deliberately rejects the completion. The scheduler withholds the group despite the physical write and requires all three faces on retry. Both mapping modes passed. This exercises physical isolation and publication with a directional fixture. The test does not measure packed atlas updates or cube seams.

The intended extension retains the [512² interiors, eight samples and four filtered reads](20-proxy-lamps.md) and the [receiver correction](21-grid-receiver.md). Keep full visible geometry. Pose reduced lamp casters once per display. Give every relevant lamp current coverage, including the wearer's own shadow. Preserve solid visibility during colored-layer overflow as specified in [chapter 5](05-point-shadows.md). There is no Firestorm reference for those two extensions.

## Integrated GL replay

The [scene generator and comparisons](proof/scene_replay.py) and [Slang passes](shaders/scene_replay.slang) exercise an animated masked two-joint subject, moving attachment, textured wall, point illumination, directional depth, a blocker outside the camera, glass on both sides of water, fixed exposure, selection and a clipped label. The fixture uses a 320 × 192 display, a 512 × 512 shadow target and conventional OpenGL depth with D32F, LESS and clear 1. This keeps the original reconstruction convention in the comparison. The reversed-depth experiment is separate.

The compiler prunes four reference passes when only the ten scene passes are requested. For the [recorded run](evidence/scene-replay.json), 21 frames × two upload modes × 20 taps gave **840 diagnostic outputs**. Coherent and explicit-flush uploads agreed, including alternating poisoned GL state. The original frame also matched after animation, detach, occluder, clipping, mask, light, water, alpha reversal and selection controls. Each frame waited for its diagnostic pack. Draw timestamps exclude setup, transfers and reference work. These are correctness observations.

| Subject, per upload mode | Result |
|---|---|
| Firestorm 7.2.5 object skin, highlight and cutout | No part ID changes across 1,290,240 display samples. Maximum absolute UV error 2.33 × 10⁻¹⁰ and depth error 1.20 × 10⁻⁷. |
| Firestorm PBR cutout on the matched caster vertices | Zero changed depth samples out of 5,505,024. |
| Firestorm point fragment on the same G-buffer | Zero coverage changes or out-of-budget pixels. Maximum absolute component error 9.06 × 10⁻⁵. |
| Firestorm UI vertex and fragment pair | Zero changed clipped HUD pixels. |
| Independent analytic reconstruction | 1,286,500 stable directional lookup samples. Maximum final color error 3.22 × 10⁻⁶. Exact blend order, occlusion and hit checks are separate. |

The controls use pinned shader subjects with recorded adapters. Final color, water and transparent composition have independent analytical checks. A matched full-frame Firestorm result is still outstanding. Preserve the existing world-transform and alpha fixes while expanding comparison coverage. The [separate deferred fixture](evidence/deferred.json) covers the projector slots and multi-light cases absent here.

## Performance decisions for the next viewer comparison

Use the [disjoint profile](evidence/proxy-profile.json) as the starting point. On the 87 GPU intervals of at least 100 ms, other shadow draws averaged 37.83 ms, deferred lighting excluding proxy raster averaged 31.69 ms, deferred geometry averaged 19.61 ms and fixed local draws averaged 13.08 ms. First break out directional and other shadow work by view, inspect light-volume coverage and repeated draws, and separate geometry stalls from proxy submission. Keep a direct control. A single fixed-page optimization cannot account for this distribution.

* **Pose once.** The [four-worker test](proof/pose_workers.py) matched serial positions bit for bit over 288 paired trials with six poses and 237,607 vertex positions per cycle. The [measured median](evidence/pose_workers.json) for one fitted wearer was 0.246 ms serial, 0.096 ms for pinned input or 0.170 ms with a copy. Timing includes worker dispatch and completion. Keep immutable input leases as the design target. This omits traversal, fitting, palette creation, weight decoding, upload and contention. Measuring the 9.20 ms parent alone cannot tell us how much to move to workers.
* **Keep direct publication for now.** The [GL test](proof/proxy_batch.py) compared one upload of face constants and a six-lamp group against the native pass. Both matched all 28,772,162 resolved pixels each across three workloads. The [first run](evidence/proxy_batch.json) uses the header at `b062a562d81`. The 46-lamp, 97-face workload took 0.842 ms CPU and 2.305 ms GPU for direct submission. Grouping saved a paired median of 0.106 ms CPU and 0.020 ms GPU for 33.9 MiB more output storage. A repeat after adding the viewer timing scopes passed the same image controls. The benchmark disables Tracy, reuses resident geometry on a synthetic 60-person grid and substitutes a dummy light consumer. It omits receiver shading.
* **Separate the next costs in world.** The [grid viewer](21-grid-receiver.md) now measures seven children of the two proxy CPU scopes. The reader rejects overlapping children, keeps unclassified time separate and still reproduces all 1,168 matched displays from the earlier trace. Assess whole-wearer continuity, stationary room depth, lamp reach and presentation intervals together. The minimum moving target remains 25 FPS, with 30–35 preferred.

## Reproduction

Run from the repository root with the tools and local Firestorm objects in [chapter 7](07-proof.md). The first command runs MSVC CPU controls, GL lifecycle tests, the moving scene and the partial-depth test. It writes a three-frame preview under `.fixture-tmp/m01`. The commands below need no viewer login.

```powershell
$p = 'experiments/llrender/proof'
$env:TEMP = $env:TMP = (New-Item -ItemType Directory -Force .fixture-tmp/m01).FullName
python -B "$p/scene_replay.py" --preview
python -B "$p/proxy_profile.py" --test
python -B "$p/cutover.py" --test
python -B "$p/cutover.py" --check
```

For the independent GCC check and a private replay, set `$room` to a session directory containing numerically named files under `packets`. Run each session in a new process. The two timing tests need the complete six-pose room used in [chapter 20](20-proxy-lamps.md).

```powershell
g++ -std=c++20 -Wall -Wextra -Werror -O2 "$p/scene_lists_test.cpp" -o "$env:TEMP/scene_lists_test.exe"
$packets = Get-ChildItem "$room/packets" -Filter '*.m1' | Sort-Object {[int]$_.BaseName} | ForEach-Object {$_.FullName}
& "$env:TEMP/scene_lists_test.exe" @packets
python -B "$p/pose_workers.py" "$room"
python -B "$p/proxy_batch.py" "$room"
```
