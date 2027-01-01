<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->
# Vulkanstorm TODO

**Decision of 1 January 2027.** Modernise Vulkanstorm in place. Keep the viewer usable throughout. Preserve the
features that work, fix demonstrated defects and defer substantial new features until the foundations are sound.

[1. Establish the baseline](#1-establish-the-baseline) · [2. Stabilise](#2-stabilise) · [3. Simplify](#3-simplify) ·
[4. Modernise](#4-modernise) · [5. Advance](#5-advance)

**First task.** Trace why a partially loaded avatar can replace its cloud. Use existing evidence while field testing
is paused. Start the [subsystem pass](#subsystem-order) with `llcommon` after stabilisation. Follow
[AGENTS.md](AGENTS.md) for scope, approval, branches and qualification.

**Downloads stay hidden.** Keep `VKSTORM_DOWNLOADS_HIDDEN=true` and viewer packages in draft until Anne confirms
reliable avatar delivery in crowded regions and authorises reopening.

## 1. Establish the baseline

- [x] Record the starting builds. Standard
  [82952](https://github.com/anne-skydancer/vulkanstorm/commit/6a252cf4efbeab8c97bc6f0b90cec81da86c53c3) and
  Development [82965](https://github.com/anne-skydancer/vulkanstorm/commit/9d8a0cc61d5e0ba3ebb27bb5f64d48095b95fb02)
  include the pool, attachment, impostor and GPU changes. Field qualification remains open. Keep build 82842 as the
  historical baseline.
- [x] Retain one Ubuntu 24.04 sysroot and package on `ubuntu-latest` after retiring `linux-lts` (#718), including
  the libstdc++ and libgcc ABI used by prebuilt libraries. Release and devel use ClangCL on Windows, Clang on Linux,
  LLVM 23.1.7 and ThinLTO (#731, #732). Canary tracks upstream separately.
- [ ] **Inventory intentional differences from Firestorm.** Compare both active lines and `release-clean` with
  Firestorm `Firestorm_Release_7.2.5.81788`. For each difference record purpose, owning subsystem, original commits,
  dependencies, tests, qualification and disposition. Mark work inherited, preserved, needing requalification or
  modernisation, superseded, retired or awaiting a decision. Verify the destination before marking work integrated.
- [ ] **Map dependencies before changing them.** Trace owners, lifetimes, threads, data flow, queues, callbacks, GL
  contexts and shader variants. Identify bottlenecks and missing measurements. Start with the problem under
  investigation and extend the map as each subsystem comes up.
- [ ] **Define repeatable workloads.** Include an empty region, Warehouse 21, a dense build, moving avatars, fast
  camera turns, transparent layers, large inventories, music and media, teleport away and back, and a long session.
  Exercise cold and warm caches. Keep saved comparison inputs private where necessary.
- [ ] **Profile throughout.** Agree a time and memory budget for each workload. Compare frame times, CPU and GPU
  calls, queue age, throughput and peak memory before and after each meaningful change. Measure the time until
  visible assets are ready and backlogs drain. Include bursts, recovery and failures. Report which workloads were
  actually tested.

### Preserve throughout

| Area | Behaviour to protect |
|---|---|
| SLua from day one | [Script creation, editing and compilation](doc/testplans/slua_editor.md), inventory metadata, simulator capabilities, external tools and VS Code. Keep LSL preprocessing, recovery, templates and restrictions working. |
| Markdown chat | Preserve the setting, emphasis, emotes, literal underscores and [emoticons](doc/markdown_emoticons.md) across nearby chat and IM. |
| Night sky | Preserve the stellar catalogue, Milky Way, observing location, time options and sky choices. Retain the tests and benchmark. Include the sky in shader comparisons. |
| Everyday use | Preserve identity, icons, profiles, preferences and UI corrections, including contact panels, map, outfits and Marketplace. Record smaller differences as they are found. |
| Rendering and media | Preserve approved lighting, shadows, materials, texture detail, neo-j2k decoding, sound and channel routing. Verify existing behaviour before replacing any dependency. |

**Ready to proceed** when the current problem has a reproducible reference, a defined scope and a way to measure
success. Reuse earlier captures where they still apply.

## 2. Stabilise

### Crowded regions and the download hold

- [ ] **Keep incomplete avatars clouded.** Delivery is only partially working. The 2027-01-01 screenshots at
  04:54:44, 04:54:54, 04:55:04 and 04:55:28 show incomplete avatars already visible. At the first visible frame
  compare the latest accepted appearance, expected visible attachment roots, wearer identity, ready meshes and
  actual draws. Counts alone cannot prove completeness.
- [ ] Trace UUID and region-local ID associations with `AvatarArrivalTrace` on devel. Include children arriving
  before wearers, late arrivals, crossings and outfit changes with unchanged counts. Brief clouding during an outfit
  change is acceptable for now. Check that the avatar recovers.
- [ ] **Investigate recovery.** Compare normal delivery, an explicit “Refresh avatar” pie-menu action and continued
  requests while incomplete. Determine whether the simulator can target a single wearer. The existing interest reset
  acts on a region. Measure effects on other residents and avoid resetting unrelated regions.
- [ ] Coalesce duplicates, back off and bound traffic fairly. Stop on completion or departure. Include a permanently
  missing attachment and verify that other wearers progress. Keep the automatic 120-second interest reset disabled.
  Preserve the 5% longer grace period for the user's outfit and the removal of the three-round refusal.
- [ ] **Qualify on Windows and Linux, Standard and Development.** Match route, crowd, cache state, settings and
  camera. Check arrival, movement, turns, settled view, departure and return. Record build, time to full detail,
  stalls, traffic, missing parts, flicker and misattachments. Repeat failures with tracing off. Verify automatic
  recovery without manual refresh, check a build scene and record Anne's verdict.

### Other open measurements

- [ ] **Vertex and index buffer retirement.** Warehouse 21 with bot 2 is paused. Wait for Anne to resume. Keep the
  28 completed 82962 control visits, 14 per Tracy memory mode, and 112 measured captures. Exclude the interrupted
  visit. Resume at 29 in a fresh batch and complete visits 29–32. Repeat 32 matched visits with only the
  [82963 pool change](https://github.com/anne-skydancer/vulkanstorm/commit/899c362ed8fc7e6f775cbbcb331aca4e500c27c9),
  memory reporting on and off. Check the soft per-frame limits of 1 ms and 16 MiB. Compare with 82961 under similar
  crowd load. Separate pool time from frame time, count sweeps over 50 ms and check queued bytes, oldest buffer age
  and peak memory.
- [ ] **Impostor lighting and materials.** Use the 2027-01-01 recordings at 05:55:33, 05:56:01 and 05:56:53. In the
  last clip, the seated avatar's boots change visibility around 1–2.5 seconds. Compare full geometry and impostors
  in both directions with identical lighting and camera. Correlate appearance with actual mode, refreshes, mesh
  readiness and CPU/GPU timings.
- [ ] **Texture fetch failures.** Test the transport hypothesis. Separate connection failures and timeouts from HTTP
  responses such as 403. Correlate the same asset's attempts, responses and eventual delivery across network paths
  before assigning a cause.
- [ ] **Remaining stalls.** Revisit `cleanDeadObjects()`, projector layout, message processing, mesh loading and UI
  work. Measure calls per frame, repeated inputs, accumulated work and the cost of the worst bursts. Determine
  whether the work can be removed, deferred or bounded.
- [ ] **GPU recommendations.** Follow Firestorm with Ultra as the only additional tier for qualifying GPUs. Compare
  fresh profiles and Recommended Settings on the RTX 5070 Ti and lower tiers, including failed benchmarks. Preserve
  manual choices on ordinary startup.
- [x] Close the `LLGLTFMaterialList::applyOverrideMessage` region assertion report. Anne identified the wrong viewer
  and the assertion has not recurred.

**Finish** with the affected builds, matched results, remaining risks and an explicit qualification verdict for each
fix. Keep the download decision separate.

## 3. Simplify

### Subsystem order

Use the
[bottom-up order from release-clean](https://github.com/anne-skydancer/vulkanstorm/blob/0728ba78d2835e4ab89245d80c3226974ec7fe88/doc/clean/plan.md#order-bottom-up)
on the active lines. Treat its
[findings](https://github.com/anne-skydancer/vulkanstorm/tree/0728ba78d2835e4ab89245d80c3226974ec7fe88/doc/clean) as
leads. Check each against today's code. A completed PR on that branch leaves the corresponding box open here until
verified.

**One subsystem at a time.** Start each cleanup branch from the integrated `vkstorm-devel` tip. Work down the list.
For each subsystem, survey and profile it, fix defects, remove proven waste, modernise the retained internals under
[4.1](#41-c20-and-interfaces), then test and integrate. Tick each item only after integration and record the commit
and evidence beside it. Keep shared API changes and the Boost migration for their own passes.

#### 1. Foundations

- [ ] `llcommon`
- [ ] `llmath`

#### 2. Data and I/O

- [ ] `llfilesystem`
- [ ] `llimage` with `llimagej2cneo` and `llimagej2coj`
- [ ] `llxml`
- [ ] `llinventory`
- [ ] `llprimitive`

#### 3. Network

- [ ] `llcorehttp`
- [ ] `llmessage`

#### 4. Platform

- [ ] `llwindow`

Reserve `llrender` for the [OpenGL work](#44-slang-and-opengl-46-core).

#### 5. Characters and audio

- [ ] `llcharacter`
- [ ] `llappearance`
- [ ] `llaudio`

#### 6. UI toolkit

- [ ] `llui`

#### 7. Viewer areas in `newview`

- [ ] Render pipeline and draw pools.
- [ ] Objects, prims, mesh and physics.
- [ ] Avatars and animation.
- [ ] Textures and images.
- [ ] Lighting, shadows, sky and water.
- [ ] Inventory and assets.
- [ ] Chat, IM, voice and groups.
- [ ] Agent, world, regions, networking and login.
- [ ] Startup, settings and menus.
- [ ] Floaters and panels.
- [ ] Audio, media and web.
- [ ] RLV and RLVa.
- [ ] Firestorm and contributor features.

#### 8. Supporting components

- [ ] `llplugin`
- [ ] `media_plugins`
- [ ] Crash loggers
- [ ] `viewer_components`
- [ ] `llwebrtc`
- [ ] `llmeshoptimizer`
- [ ] `llphysicsextensionsos`
- [ ] Test framework

### Checks for each subsystem

Apply these checks within the current scope. Record results with that subsystem and reuse unchanged build data.

- **Establish reachability.** Capture separate `compile_commands.json` files for Windows ClangCL and Linux Clang.
  Preserve sources, defines, includes, target and sysroot for Release, RelWithDebInfo, assertions, Tracy on/off,
  optional features and tests. Classify each candidate by symbol and location as used, compiled but unused, excluded
  or untested per configuration. A Windows build excludes Linux code and Release can erase `llassert`. Keep untested
  cases open.
- **Review Clang findings before removal.** Check suppressions in `indra/cmake/00-Common.cmake`. Report
  `-Wunused-variable`, `-Wunused-but-set-variable`, `-Wunused-local-typedef`, `-Wunused-member-function`,
  `-Wunused-template` and `-Wunreachable-code` separately without weakening normal builds. Check beyond `-Wall`. Use
  `-Wmissing-prototypes` to find candidates for internal linkage. Inlining can hide a live symbol from linker
  output.
- **Follow indirect uses.** Check XUI, settings, menus, region messages, LEAP, callbacks and static registration
  such as `Register<LLButton>`. Removing a library object's last reference can also discard its UI registrations.
  See `llui.cpp` and `lllistview.cpp`. Trace the last caller in Git. Preserve side effects, locks and guards even
  when a return value is unused. Build and test both platforms and exercise menus and windows after each batch.
- **Find duplicated code.** Run [PMD CPD](https://docs.pmd-code.org/latest/pmd_userdocs_cpd.html) on owned C++
  sources and headers. Exclude generated, third-party and build trees. Record version, threshold, exclusions and
  matching ranges. Compare callers, platform constraints, state and error paths. Extract a helper only where the
  same operation remains necessary.
- **Find repeated work.** Rank hot calls by total time, allocations and bytes copied. Check whether inputs or state
  changed. Replay the workload and report calls avoided, time, memory, output and ordering. Profile cold and steady
  behaviour separately.
- **Remove obsolete machinery.** Retire residual macOS code, build and packaging paths and unused proprietary SDK
  hooks in their owning subsystems. Verify Windows and Linux remain complete. Preserve required notices.

### Work to schedule with its owner

| Area | Work and evidence |
|---|---|
| Images | Keep static neo-j2k. Verify progressive decoding and remove `llimagej2coj`, the `openjpeg` package and CI builds, and `USE_NEOJ2K=OFF`. Retain the OpenJPEG notice for ported code. Address the FreeBSD source-build platform check. |
| Network | Study HTTP/2 per service. Compare support, throughput and latency with current transport. |
| Audio and media | Compare `release-clean` with both lines. Preserve SoLoud revision 7 automatic layouts. Trace parcel music, in-world media, `vlc_speakerfill`, Windows output, MinGW, packaging and tests. Verify playback and channel routing before proposing removal. |
| Rendering | Recheck the bright leaf edge in front of a pendant lamp and distance-dependent brightness on hair, a lamp and a table. Observed in 82829, nonblocking. |
| Dependencies | Update related packages together to stable upstream releases. Check actual archives and bundled sources against `autobuild.xml`, CMake and licences. Verify the Tracy 0.15.1 packages and the SDL2 discrepancy (2.24.1 metadata versus 2.28.0 Linux archive). Fix Autobuild retrieval, checksums and staging as needed. Test both platforms under Clang and ThinLTO. Document justified holds. |

### Existing audit follow-ups

Handle the [2026-12-28 findings](doc/code-audit-2026-12-28.md) when the owning subsystem is reached. Preserve valid
input behaviour and test the correction.

- [ ] `llimage` — PNG dimensions above 65,535 and allocation size (C1.5, first part). Isolate JPEG error recovery
  between decoder threads (C2.1).
- [ ] `llmessage` — field lengths against remaining packet size (C1.1) and the one-byte overrun during zero decoding
  (C1.2).
- [ ] Animation — constraint chain length against available space (C1.4). Keep existing valid animations playable.

### Repository maintenance

Keep maintenance scoped independently of viewer changes.

- [ ] Review CI workflows for redundant jobs and bring the list to Anne for a decision. Preserve concurrent,
  independent Windows and Linux checks and manual builds.
- [ ] Report ThinLTO linking consistently. Name the target and `lld-link` or `ld.lld` at start. During silence show
  elapsed time and interval CPU and I/O every 60 seconds. Mark unavailable counters, report real phases only and
  finish with duration and outcome. Test quiet, failing and concurrent links on both platforms.
- [ ] Reconcile CI manifests starting with `scripts/ci_build_requirements.txt`. Trace workflow, composite action,
  local setup and documentation consumers. Compare clean installs, move consumers before deleting duplicates and
  verify both setups and the refreshed dependency graph.

## 4. Modernise

### 4.1 C++20 and interfaces

- [ ] **During each subsystem pass**, modernise the code worth keeping. Use
  [clang-tidy](https://clang.llvm.org/extra/clang-tidy/) in report-only mode first. Record tool versions, enabled
  `performance-*`, `modernize-*` and `bugprone-branch-clone` checks and build configurations. Review copies, vector
  growth, repeated branches, aliasing and side effects. Prove claimed savings.
- [ ] Make ownership, lifetime, mutation, error handling and destruction explicit. Prefer RAII, value semantics and
  standard containers where appropriate. Reduce hidden shared state. Check tests, affected callers and relevant
  sanitizers before closing the subsystem.
- [ ] **After the bottom-up pass**, rank API findings by the bugs they cause. Address demonstrated contract problems
  in separate changes, including every caller. Recheck thread affinity, cancellation and shutdown. Finish cleanup
  and debugging before removing Boost.

### 4.2 Remove Boost

Use standard C++20, then existing dependencies, then a maintained specialist library. Avoid in-house replacements.
Escalate unresolved gaps to Anne. Recount direct and transitive uses on both platforms. The 2026-12-30 survey found
311 files with Boost includes.

- [ ] **First project.** Replace `boost::regex` with PCRE2 and match limits for chat links and keyword alerts.
  Replace `boost::json` with yyjson for glTF, translation, voice and other consumers. Move `LLUriParser` from
  `boost::url` to libcurl's URL API. Add new dependencies to [licensing](doc/licensing.md).
- [ ] **Second project.** Survey feasibility and replace the remaining facilities, tracking Fiber and Context
  through the execution work below.
  - Convert `boost::bind` to lambdas. Trial `modernize-avoid-bind` on simple cases and verify captures and
    lifetimes.
  - For `boost::signals2` use ordinary callbacks where sufficient. Evaluate maintained libraries for multiple
    listeners, ordering, disconnection, blocking, result combination and stopping on handled events.
  - Evaluate standalone Asio for websocketpp and `llprocess.cpp`. Check the SLua editor bridge. Rebuild COLLADA
    without Boost.
  - Leave the Boost.Wave replacement for Anne's decision. Preserve LSL preprocessing and Lua bypass.

### 4.3 Coroutines, then parallel work

- [ ] Document launch and resume order, suspension points, thread affinity, cancellation, timeouts, error
  propagation and shutdown. Review
  [the earlier coroutine work](https://github.com/anne-skydancer/vulkanstorm/blob/0728ba78d2835e4ab89245d80c3226974ec7fe88/doc/clean/plan.md#coroutines-decided-2026-11-26)
  (#615–617) and its ordering tests. The custom executor on `release-clean` changes two scheduling cases. Its
  adoption requires a separate decision.
- [ ] Evaluate maintained execution libraries and the existing viewer queues. Replace Boost.Fiber and Boost.Context
  only after validating required behaviour. Verify no remaining Boost includes, linked libraries, packages or
  transitive dependencies on either platform.
- [ ] Profile existing workers and main-thread waits. Select independent CPU work by measured benefit. Bound
  producers, queues and consumers together. Define who owns each input and where results are applied. Reject stale
  results after outfit changes, teleports and shutdown. Check fairness, memory, scene completion and frame times
  under load.
- [ ] Evaluate SIMD on measured hotspots. Verify output and profile under the supported CPU and floating-point
  settings.

### 4.4 Slang and OpenGL 4.6 Core

- [ ] **Survey early.** Inventory GL calls inside and outside `llrender`, contexts, passes, shader stages, variants,
  shared functions and C++-generated snippets. Check Slang feasibility on UI, skinned avatars, indexed textures,
  deferred PBR, shadows and shared shader code. Decide variant generation at build time or runtime, staffing and
  cost, and whether late occlusion results should be treated as visible without waiting or use conditional
  rendering.
- [ ] **Establish the floor.** Start the separate GL work in `llrender`. Agree the exact deletion list first.
  Require OpenGL 4.6 Core or newer on both platforms. Fail clearly on unsupported contexts. Remove compatibility
  contexts, Intel's 3.3 downgrade, old feature masks, the version ladder in `llgl.cpp`, GL3 retries, the
  `glVertexAttribPointer` fallback and dead terrain paths `renderFull4TU` and `renderFull2TU`.
- [ ] **Convert one shader at a time.** Capture and profile the original. Author every stage, function and variant
  in Slang. Generate GLSL 4.60 for OpenGL and later SPIR-V for Vulkan from the same sources. Treat generated files
  as compiler output. Test each shader in isolation and every complete program that uses it. Switch a program only
  when all stages pass together.
- [ ] **No hybrid programs or handwritten GLSL fallback.** No injected snippets or mixed stages. Remove old code at
  its last caller. Verify complete regeneration, interfaces, bindings and buffer layouts on Windows and Linux.
  Report the exact shader, variant, stage and compiler or driver diagnostic on failure.
- [ ] **Require exact output.** Replay identical inputs, settings, camera, animation time, random seeds and frame
  history on the same GPU and driver per platform. Compare every written target and buffer, depth and final image.
  Any difference blocks acceptance. Retain references as test data only. Compare compile and link times, first-use
  stalls, GPU time per program, variant and pass, and memory.
- [ ] **Modernise every GL operation.** Follow wrappers to the calls they issue. Remove redundant setup, binds,
  state restoration, uploads and calculations. Migrate callers and delete the superseded path together. Make
  resource ownership, transfers and synchronisation explicit. Use `GL_ARB_bindless_texture` when supported by the
  active context and entry points, otherwise use Core multi-bind. Keep the choice in shared binding code and the
  matching shader interface. Test both.
- [ ] **Reduce memory without sacrificing quality.** Compare peak and steady RAM and GPU memory, allocations versus
  residency, mip levels, meshes, targets, uploads, temporary copies and retention after repeated visits. Label
  estimates. Report MiB saved, frame and loading costs after each change. Match texture resolution, mesh detail,
  draw distance, lighting and shadows. Recheck moving avatars, attachments, sky and build scenes.

**Finish** with a qualified, maintainable C++20 viewer on Windows and Linux, free of Boost, with bounded workloads,
Slang sources and a modern OpenGL renderer. Record outstanding exceptions explicitly.

## 5. Advance

- [ ] **Mesh stores.** Investigate feasibility during the renderer survey. Keep one mesh in local coordinates with
  separate placement, appearance, pose and draw order. Review the failed attempts #710 and #711, dropped 2026-12-22.
  Use Aurora as a clean-room design reference only. Assess speed, fidelity, correctness and stress behaviour.
  Qualify one implementation through `llrender`.
- [ ] **Renderer improvements.** Preserve approved work on VSM, lighting, the night sky and volumetric clouds.
  Qualify further changes individually against the modernised viewer.
- [ ] **Rust.** Once C++ and OpenGL are clean, performant and qualified, start a fresh product line from the release
  tip. Preserve contracts, test cases and performance baselines. The former `vkstorm-rust` and `vkstorm-core-rust`
  lines were archived at `archive/vkstorm-rust/2026-11-18` and `ffi-v0.5.4`.
- [ ] **Vulkan.** After the Rust port, start `vkstorm-vulkan` from the release tip in line with the
  [agreed sequence](doc/vulkan/direction-2026-10-29.md). Generate SPIR-V from the same Slang sources and measure
  image parity, latency, throughput, memory and recovery against the qualified OpenGL viewer.
