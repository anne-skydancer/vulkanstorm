<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 6 · Migration, qualification and retirement

[Design index](README.md) · [Next, proof and measurements](07-proof.md)

## Experimental scope

On `codex/llrender-redesign`, explore any part of the rendering process, including its inputs, callers, scheduling, tools, graphics APIs and data formats. Release packaging, installer policy, compatibility with existing renderer internals and incremental adoption do not constrain experiments. The development base describes a possible integration surface. Firestorm 7.2.5.81788 remains the behavior reference.

The first approach captures immutable inputs and replays them offscreen. More radical alternatives can use a separate executable or replace the entire viewer path here. In an eventual shared viewer, draw a whole frame through one presentation owner. Avoid switching executors mid-frame or allowing two native state caches to govern the same context. A context-profile change requires a clean transition or process restart.

### Reviewable units

These are measurable questions and a possible adoption sequence. Explore independent units in any order. Keep a reproducible control for each experiment. Any future proposal to move results onto a product line is a separate decision under that line's rules.

| Unit | Implementation boundary | Exit evidence and fallback |
|---|---|---|
| M0 · Reference and debugging | Record the scenario matrix on 7.2.5.81788. Audit current callers, masks, framebuffer semantics and worker shutdown. Classify pre-existing discrepancies against the reference. | Repeatable reference pairs, provenance, difference ledger, reproduced defects and named fixes. A missing reference blocks the affected parity claim. Handle confirmed bugs on each affected line under the project's hotfix rules before modernizing that behavior. |
| M1 · Extraction | Add `newview/render_extract` and versioned scene records beside the old path. Record camera, transforms, material classifications, light eligibility, old/new bounds, view requests, poses, policies and ordered UI. | Stable packet hashes independent of job count and replay, deletion and delayed update tests. No new GL calls. Turn off recording to restore the previous path. |
| M2 · Device and shaders | Add an offscreen core device, surface negotiation, lifetime timeline, target descriptions, shader manifest, uploader and program fallback. Stage one complete Slang graphics and compute set. | Driver admission, wrong-layout rejection, cold/warm cache, state-poison, loss and resize tests, byte-checked readback. The standalone proof reduces risk here. Keep main presentation unchanged. |
| M3 · First complete scene | Replay a small rigged and masked subject with a moving attachment crossing water, textured opaque wall, point illumination without point shadows, sun shadow, glass and a clipped HUD label. Use a simple CPU list, unoptimized lighting and one explicit exposure. | Compare color, coverage, pose, selection and UI tap with Firestorm under matched inputs. Confirm shadow-only occluders and transparent order. Keep the CPU path as future control. No production switchover. |
| M4 · World coverage | Extend geometry, streaming, glTF and legacy materials, terrain, trees, sky, water, particles, avatar bakes and impostors. Introduce directional and projector parity, probe filtering, mirrors and compositing. | Each observed program family has a passing fixture, an evidenced equivalence group or a documented unreachable condition. Preserve direct loop and direct submission as comparisons. |
| M5 · Complete viewer | Move offscreen bakes, interaction and policy, preview, snapshots, post, HUD, UI, fonts, media, resize, login, teleport and shutdown. Test full alternate process startup with the core context. | All required output and interaction cases pass, including cancellation and privacy checks. Only then enable an opt-in whole-frame route on development. Restart into the old viewer on failure. |
| M6 · Optimize where measured | Introduce persistent streaming, batching, compute skin reuse, hierarchical culling, clustered lists and pass fusion as individually bypassable changes. | Differential tests against the simple replacement and Firestorm, overflow stress and timing deltas per change. Keep the faster correct path by workload. Revert any invalid or unprofitable optimization. |
| M7 · Point visibility control | Add per-light visibility with disabled and dense six-face modes. Keep projector behavior unchanged. Introduce geometric caster policy, exact coverage and diagnostic views on development. | Disabled parity, analytical and dense fixtures, isolated positive image delta and static/moving performance. Disable the extension independently of the renderer. |
| M8 · Virtual residency | Add demand, dirty journal, bounded pool, current roots, eviction, page raster and seam-aware sampling. Profile CPU scheduling against GPU-driven work. | Dense versus paged parity for resident pages, no stale samples, pressure behavior, temporal stability, all-dirty and crowded-room floors. Keep disabled or dense controls available for diagnosis. |
| M9 · Cutover and retirement | Resolve all consumer rows, approved extensions and platform support. Remove old native calls, obsolete shader assets, compatibility entry points and redundant caches only after acceptance. | No unowned callers, no unqualified default effects, complete staged runtime and owner-assisted Release in-world acceptance. Retain the last accepted build and PR-level rollback plan. |

A default renderer decision and a default point-shadow decision are separate. A failed M8 performance gate must not force a renderer rollback if M6 is independently correct. Conversely, convincing point shadows cannot waive an earlier failure in avatar, alpha, UI or shutdown behavior.

## Acceptance matrix

The controls below define the acceptance targets. [Chapter 8](08-observations.md) records the subsets exercised and the remaining conditions.

| ID | Controlled input or action | Inspect and fail on |
|---|---|---|
| Q01 | Deterministic startup with empty and warm shader cache, bad binary, incompatible profile, missing required shader | Wrong admission, incomplete startup, mixed program generations, invalid relink fallback. |
| Q02 | Static wall chart with neutral and saturated colors, normals, legacy specular, PBR factors, fullbright, emissive and glow | Double transfer, hidden clamping, wrong gloss, AO or indirect response. Compare pre-light, pre-tone and final taps when available. |
| Q03 | Indexed meshes, coplanar faces, mirrored and nonuniform scales, negative base vertex fixture, LOD transitions, partial uploads, large coordinates and region crossing | Triangle loss, z-fighting changes, wrong face IDs, cull sign or stale bounds. |
| Q04 | Avatar edit and preview, body and eyes, rigged mask and blend, clothing layers, own attachment, impostor switch, animation and detach | Divergent poses in depth/color/shadow, coverage changes, missing attachments or delayed ghost. |
| Q05 | Glass, hair, foliage, particles and additive glow across the waterline in both camera directions | Alpha order inversion, missing near or far layer, wrong depth write, underwater haze twice or invalid water exclusion. |
| Q06 | Terrain paint, height and detail, animated trees and grass, horizon, noon, dusk, moonlight and environment interpolation | Seams, unstable normals, texture phase changes, wrong fog domain, sun or moon eligibility. |
| Q07 | Ordinary points, spots, textured projectors, overlapping lights, camera inside volume, radius boundary, no opaque pixels behind transparent material, deliberately exhausted lists | Missing contribution, double counting, ranking drift, unshadowed-mode change. Compare brute-force lists and lit output. |
| Q08 | Directional cascades and projector edges, alpha hair, off-camera blocker, thin walls and moving wearer | Changed shadow footprint, unintended exclusions, self-shadow leak, stale map after motion. |
| Q09 | Ordinary, hero and mirror probes during incremental updates, sky, reflective metal, teleports and camera cuts | Recursion, self-reflection, exposure contamination, mixed cube generations, main history changed by probe. |
| Q10 | Dynamic texture, avatar bake, emoji, media with padded rows, mip eviction, local edit and stale decode | Wrong colors, alignment, atlas reuse, blur, mip pop, late content replacing a newer version. |
| Q11 | Mixed DPI, nested clipping, font fallback, colored icons, HUD names, menus, focus, minimap, picking and selection highlights | Wrong bounds, baseline, clipping, hit priority, face and UV, pointer-to-pixel mismatch or stale selection. |
| Q12 | Bloom, legacy gamma, exposure fade, DoF focus, FXAA/SMAA levels, sharpening, high contrast and motion | Wrong nonlinear ordering, clipping, exposure pumping, edge instability or invalid history reuse. |
| Q13 | Preview and physics preview, object thumbnails, restricted view, world-only, HUD and UI snapshots, tiled and 360 capture with cancellation | Information leak, wrong output stage, orientation, clipping, seams, crop, alpha or delayed delivery. |
| Q14 | Resize, minimize, feature reload, transfer pressure, delayed callbacks, context recreation and repeated exit during uploads | Deadlock, unbounded waits, object lifetime violation, stale recipient, fence or memory growth. |
| Q15 | Six colored face landmarks, edge and corner rays, arbitrary solid meshes, close caster, holes, animated masks, moving light and occluder, eviction, cold start and all-dirty. Orbit a fixed receiver from grazing to steep, hold and return. Repeat at a subtexel boundary under full and limited residency. | Dense mismatch at full residency, page seams, acne, leaking, ghosted old depth, physically stale read or shadow applied to the wrong term. Check raw visibility continuity, support, mip and page generation before judging combined color. |
| Q16 | Approximately 60 avatars, still and repeatable moving route, default tier, public benchmark conditions fixed | Frame floor miss, pacing spike, unstable residency, reduced visible quality or unreported memory increase. |

## Performance targets and eventual viewer qualification

These are comparison points and conditions for a future adoption decision. Experimental runs can vary them to understand tradeoffs. Record which baseline, route, workload and options each result uses.

The project target is about **60 fps standing still** in a crowded room of about 60 avatars and **never below 25 fps while moving** at the default tier. The corresponding frame intervals are about **16.67 ms** and **40.00 ms**. Track presentation intervals including stalls. Report worst moving interval and every violation in addition to distribution summaries. A percentile cannot certify a floor.

Treat CPU preparation and GPU execution as overlapping workloads. Measure end-to-end frame intervals, serial dependencies, queue wait and input latency. Avoid adding CPU and GPU samples or summing nested zones. For a measured frame interval t and observed change Δ in milliseconds, report `1000/t`, `1000/(t+Δ)` and their difference, alongside actual paired frame-rate measurements. A pass timer alone cannot supply Δ. Do not assign arbitrary savings to each pass.

1. For feature builds use the established Autobuild configuration, `RelWithDebInfo`, matching Release features and dependencies, `-DUSE_TRACY:BOOL=ON -DUSE_TRACY_GPU:BOOL=ON` on demand. Stage libraries, shaders, plugin runtimes and application assets. Do not generate an installer for feature profiling. Use the repo's `.fixture-tmp` for compiled tests and scratch APPDATA and LOCALAPPDATA with no credentials for smoke launches.
2. Run the same GPU, driver, resolution, scaling, quality, environment, animation route, participant set where controllable, cap and synchronization settings. Keep cold and warm runs separate. Record throttling, background load and missing assets. Compare the candidate and last qualified implementation for performance. Use the pinned Firestorm run for behavior. Keep the owner’s real crowded room as the end-to-end gate.
3. Alternate A/B and B/A order. Start with five paired traversals per mode, at least one minute each after a fixed warm-up, and retain every frame. This is a proposed sampling design. Expand when results disagree, motion includes stalls or workload matching fails. Report medians, p95, p99, max, raw durations, counts over budget, available GPU memory and high-water allocations. Keep synchronized presentation and uncapped diagnostic runs distinct.
4. Use Tracy capture and CSV export for CPU zones and delayed GL GPU zones per pass. Include extraction, workers, queue waits, cache misses, uploaded bytes, skin, depth, G-buffer, probes, lights, shadow demand and redraw, alpha, post, UI, readback and swap. Also report commands, state transitions, culled instances, fallback pixels, page hit and stale rejection rates, demanded versus rendered pages and fence waits. Repeat without active profiling to quantify overhead.
5. Every light/shadow PR reports its own elapsed milliseconds and fps cost against the floor, image differences and outstanding limits. If already below the floor, record the deficit. Do not claim headroom by reducing quality or excluding difficult intervals. Before calling rendering, login or shutdown safe, require the owner-assisted Release build in world, with LTO enabled and Tracy disabled. Keep development hooks out of release and run `scripts/tests/check_release_hooks.py` on actual release changes.

## Handoff state

The reference distribution is pinned. [Chapter 8](08-observations.md) separates private observations from controlled results. The standalone GL workload uses a native frame compiler, and Vulkan runs its draw preparation kernel. The opt-in extraction adapter observes the existing renderer. No live rendering path has been replaced.
