<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->
# Vulkanstorm TODO

Started 2026-12-22, the day of the cutoff. Both mesh store attempts (Codex's #710 and ours, #711) failed and were dropped that day; the llrender redesign continues. The work makes the code modern: OpenGL 4.6 as the minimum, shaders in Slang only, Clang as the compiler, and the code in modern C++20. macOS support is dropped from this codebase.

This file is the plan. Work branches are cut from the tip of `vkstorm-devel`.

## Before reopening downloads

- [ ] **Verify that avatars and attachments appear reliably in crowded regions.** Keep `VKSTORM_DOWNLOADS_HIDDEN=true` and the downloads in draft until the owner confirms the result in world.
  - Test Standard and Development on Windows and Linux. Repeat the same route with cold and warm caches. Check arrival, movement, camera turns, a settled view, teleport away and return. Include avatars that arrive after the viewer does.
  - Record the build, crowd size, time to full detail and any missing, flickering or misattached parts. Compare matched captures. On devel, use `AvatarArrivalTrace` to investigate failures in UUID and region-local ID matching, including attachments that arrive before their wearer. Keep raw traces private.
  - Repeat the failing cases with tracing off. Verify recovery without a manual refresh and check a build scene for regressions. Record the owner's verdict before changing download visibility.

## Priority: repository streamlining

These come before the main path.

- [x] **One Linux build.** Build once, on GitHub's `ubuntu-latest` runner, with Clang and an Ubuntu 24.04 sysroot (a folder with 24.04's system libraries and headers that the compiler builds against). The viewer gets the newest compiler and still runs on Ubuntu 24.04 and newer. The third-party Linux packages are built against the same 24.04 floor. This moves Linux to Clang ahead of the main path's Clang step. Done: the one build with the 24.04 sysroot and `linux-lts` removed on 2026-12-25 (#718), Clang 23 in place of GCC 14 on 2026-12-30 (#731, #732). Canary keeps GCC 14.
- [ ] **Drop OpenJPEG.** neo-j2k is built in statically, so OpenJPEG is no longer needed. Remove `llimagej2coj`, the `openjpeg` package, the `USE_NEOJ2K=OFF` path and the OpenJPEG CI builds. The OpenJPEG licence notice stays, because neo-j2k contains code ported from OpenJPEG. Allow the neo-j2k source build on FreeBSD, which today stops at the platform check.
- [ ] **Review the CI workflows** across the whole repository for redundancies, and list them for a decision.
- [ ] **Report linking progress consistently on Windows and Linux.** Identify the target and linker (`lld-link` or `ld.lld`) at link start. Every 60 seconds during a quiet ThinLTO link, show elapsed time and how much CPU time and I/O the linker used in that interval.
  - Label unavailable counters explicitly. Show phases when the linker reports them and finish with duration and outcome. Never infer a percentage or a stall from silence. Test quiet, failed and concurrent links on both platforms.
- [ ] **Retire obsolete CI dependency manifests.** Start with `scripts/ci_build_requirements.txt`. Trace each list through workflows, composite actions, local setup scripts and documentation. Compare its pins with what clean Windows and Linux builds actually install. Move any remaining consumers to the maintained list before removing a duplicate. Verify both setups and check GitHub's refreshed dependency graph for stale entries.
- [ ] **Reconcile the remaining `release-clean` work.** Compare its plan and commits with both active lines. Record what landed, what was superseded and what still needs a decision. Start with `vlc_speakerfill`, its Windows output module, MinGW build step, tests and packaging. Check which audio paths still use them and verify equivalent playback and channel routing before proposing removal.

## Main path, in order

- [ ] **Clean up and rewrite the viewer’s OpenGL code from the ground up for OpenGL 4.6 Core** (owner, 2026-12-30).
  - Require an OpenGL 4.6 or newer Core Profile context on Windows and Linux. If the driver cannot provide it, stop with a clear error. No compatibility contexts, version downgrades or legacy rendering paths.
  - **Use optional extensions when the driver supports them.** Check the active context and required entry points. Use `GL_ARB_bindless_texture` when available and Core multi-bind otherwise. Keep the choice in the shared texture binding code and matching shader interface. Test both cases and compare image quality, memory use and frame times.
  - Inventory every OpenGL call across the viewer, including calls outside `llrender`. Group calls by what they do. Get approval for the exact deletion list before changing code.
  - **Profile before rewriting.** On Windows and Linux, record a baseline in a crowded region and a build scene. Repeat the same camera path and settings with cold and warm caches. Include arrival, movement, a settled view, teleport away and a return visit. Use Tracy to time CPU and GPU work per pass. Record median, 95th and 99th percentile frame times, the worst frame and time to full detail.
  - **Lower memory requirements without sacrificing image quality.** Measure peak and steady system RAM and GPU memory separately. Track textures and mip levels, meshes, render targets, upload buffers and temporary copies. Distinguish allocated bytes from measured residency and label estimates. Look for duplicate copies, oversized buffers and resources retained after their last use. Check what remains after leaving a region and whether repeated visits increase it.
  - **Eliminate wasted work.** Look for identical sequences in different files and for operations repeated within a frame. Check what changes between calls, including the active context and render pass. Remove redundant binds, state changes, uploads and calculations. Where several callers genuinely need the same sequence, put it in one shared helper.
  - **Look through wrappers.** Trace each operation from its callers to the actual GL calls. Check for legacy setup and teardown around a modern Core call, such as saving, binding and restoring state that the operation no longer needs. Remove obsolete helpers, dead branches and unused state tracking.
  - Rewrite every call site using modern OpenGL 4.6 Core. Give each operation one implementation. Move its callers over and delete the superseded code in the same change.
  - Remove the Intel downgrade to 3.3, the GL3 and pre-3.0 feature masks, the version ladder in `llgl.cpp`, the compatibility-context option, the `glVertexAttribPointer` fallback and the GL3 shader retries. Remove the dead terrain code (`renderFull4TU`, `renderFull2TU`) and all macOS code and build branches.
  - Repeat the profile after each change. Report memory saved in MiB and the effect on frame times and loading. Compare matched captures at unchanged texture resolution, mesh detail, draw distance, lighting and shadow quality. Check moving avatars and attachments for missing parts, flicker and delayed detail. Verify that unsupported contexts fail clearly.
- [ ] **Rewrite every viewer shader in Slang** (owner, 2026-12-30).
  - **Convert one shader at a time.** Identify its callers, variants and shared dependencies. Include shader strings embedded in C++. Capture the reference and profile the original, rewrite the shader in Slang, then check its outputs and performance in isolation before starting the next shader. Repeat the checks on each complete program that uses it.
  - **No hybrid GLSL/Slang shaders or programs.** Author every stage, shared function and variant in Slang. Switch a linked program only when all its stages pass together. Never pair a Slang-generated stage with a handwritten GLSL stage, splice GLSL snippets into Slang, or inject handwritten GLSL into the generated output.
  - For OpenGL 4.6 Core, generate GLSL 4.60 from Slang. For the future Vulkan renderer, generate SPIR-V from the same Slang sources. Treat generated files as compiler output and make fixes in Slang.
  - No handwritten GLSL fallback. If translation, compilation or linking fails, report the shader, stage, variant and compiler or driver diagnostic. Remove the old implementation as soon as its last caller moves over.
  - Verify that every stage of every program and variant can be regenerated entirely from Slang. Validate on Windows and Linux. Check resource bindings, buffer layouts and stage interfaces.
  - **Require exactly the same output as the current GLSL.** Capture reference outputs before conversion. On each platform, replay identical inputs on the same GPU and driver with the same settings, camera, animation time, random seeds and frame history. Compare all written render targets and buffers, including depth, as well as the final image. Any difference blocks acceptance. Keep the references as test data only.
  - **Profile the shaders before and after conversion.** Measure GPU time per program, variant and pass under the same workload. Record compilation and link times, first-use stalls and memory use. Investigate regressions even when the outputs match exactly.
- [x] **Migrate to Clang.** Build with Clang on every platform, in place of MSVC on Windows and GCC on Linux. Done on 2026-12-30 (#731, #732): Clang 23.1.7 with ThinLTO on both.
- [ ] **Dead code clean-up with Clang** (the owner's, 2026-12-30). What to watch for:
  - **Map what each build actually compiles.** Capture the Windows ClangCL and Linux Clang invocations in separate `compile_commands.json` files for each platform and configuration. Preserve the source lists, defines, include paths, target and sysroot. Cover Release and RelWithDebInfo, assertions, Tracy on and off, optional features and tests.
  - **Our build hides part of it.** `indra/cmake/00-Common.cmake` switches off `-Wunused-variable`, `-Wunused-but-set-variable` and, for Clang, `-Wunused-local-typedef`. `-Wunused-member-function`, `-Wunused-template` and `-Wunreachable-code` are not part of `-Wall` and have to be asked for. Warnings stop the build, so list them first in a build where they do not.
  - **Clang looks at one file at a time.** It does not report a function that other files could call, even when none does. `-Wmissing-prototypes` lists the ones that could be private to their file; once they are, Clang reports them. The linker's list is no proof on its own: a function missing from it may only have been inlined.
  - **Compare by symbol and source location.** Mark each candidate as used, compiled but unused, excluded or untested in each build. For example, `llassert` is empty in Release and Windows excludes Linux-only code. Neither case proves a symbol is dead. Keep untested cases open. Propose deletion only after checking every configuration that includes the code and the indirect uses and side effects below.
  - **Called by name.** Menus and interface files (more than a thousand places), region messages and LEAP find functions by name. Clang counts these as used even when nothing asks for the name any more, so look for the name in the XUI files and settings too.
  - **Registered, never mentioned.** 162 static objects only register an interface element, such as `Register<LLButton> r("button")`. If the file sits in one of our libraries and nothing else refers to it, the linker leaves the whole file out: no error, the element is just missing in the viewer. `llui.cpp` and `lllistview.cpp` have notes about this. Removing the last real reference to such a file has the same effect.
  - **The value is unused, the call is not.** In `bool ok = send();` only `ok` can go. Locks and other guards do their work by existing.
  - **A lost call looks like dead code.** Before deleting a function, look up in git when its last caller went, and whether that was meant.
  - **Check after each batch:** both platforms build, the tests pass, and the viewer still opens its menus and windows, because a missing name only shows when the viewer runs.
- [ ] **C++20.** Rewrite old-style code in modern C++20, module by module. The build already compiles as C++20; this step changes the code, not the language setting.
  - **Review each module with [clang-tidy](https://clang.llvm.org/extra/clang-tidy/).** Use the platform compilation databases above. Start in report-only mode with selected `performance-*` and `modernize-*` checks plus `bugprone-branch-clone`. Look for unnecessary copies, repeated vector growth and identical branches. Record the tool version, enabled checks and affected configurations so the findings can be reproduced.
  - Review fixes in small batches. Check ownership, lifetimes, aliasing and side effects before changing copies to references or combining branches. Test on both platforms and measure any claimed saving. Leave Boost replacements to the projects below.

## Third-party libraries

- [ ] **Update all third-party libraries to the latest stable upstream releases.** Start with Tracy. Update related libraries together and verify each group on Windows and Linux with Clang and ThinLTO. Keep Ubuntu 24.04 as the Linux minimum. Record any library that must stay on an older version and why.
  - Check the actual archives and bundled sources against the versions in `autobuild.xml` and CMake. For example, the SDL2 entry says 2.24.1 but the Linux archive is 2.28.0.
  - Fix Autobuild as needed so each platform fetches the intended archive, verifies its checksum and installs the right files. Check that the staged viewer loads the updated libraries.

- [ ] **Remove Boost.** Decided by the owner on 2026-12-13, as two projects of their own. They start after the C++ clean-up, which includes the owner's dead code clean-up with Clang (2026-12-30), and its debugging. On 2026-12-30, 311 files include Boost.
  - **First, replace three libraries.** `boost::regex` (51 files, chat links and keyword alerts among them) becomes PCRE2, with match limits for chat text. `boost::json` (glTF, translation, voice and others) becomes yyjson. `boost::url` (one class, `LLUriParser`, for links in text) becomes libcurl's URL API, which already ships. PCRE2 and yyjson go into the audit in `doc/licensing.md`.
  - **Then remove the rest.** It starts with a feasibility check and a survey.
    - `boost::bind`, about 4,700 uses, becomes lambdas. Clang's own tool can rewrite the simple ones (`clang-tidy`, check `modernize-avoid-bind`); to be tried in the survey.
    - `boost::signals2`, 82 files (event pumps, interface callbacks), becomes a signal type of our own. It needs a design study first.
    - Boost.Asio, under websocketpp and in `llprocess.cpp`: standalone Asio is the likely replacement.
    - The COLLADA import package is built against Boost and has to be rebuilt without it.
    - Boost.Wave, the LSL preprocessor of the script editor: open, the owner decides what replaces it.
  - **Already done, but only on `release-clean`:** Boost.Fiber replaced by C++20 coroutines (#615 to #617).

## Networking

- [ ] **Investigate the feasibility of using HTTP/2 for data transport.** Identify which services support HTTP/2, what changes the viewer would need and how throughput and latency would compare with the current transport.

## Investigations

### Code clean-up alongside the main path

- [ ] **Find repeated code across the repository with [PMD CPD](https://docs.pmd-code.org/latest/pmd_userdocs_cpd.html).** Start with the project's C++ sources and headers. Exclude generated files, third-party sources and build trees. Record the tool version, exclusions and minimum token count. Group matches by operation and list the file and line ranges for each copy.
  - Compare callers, platform constraints, state changes and error handling. Flag copies that have drifted apart. Delete redundant work, extract a shared helper when the same behaviour is genuinely needed in several places, and document why other matches should stay separate.
- [ ] **Find repeated work outside OpenGL.** Use Tracy call counts and timings to find work repeated within a frame, update or request. Start with message processing, mesh loading and UI updates. Check whether inputs or state changed between calls and whether each call has required side effects.
  - Rank candidates by total time, allocations and bytes copied. Replay the same workload before and after each change. Report calls avoided, time and memory saved, and verify that results and event ordering stay correct.

### Mesh feasibility studies alongside the main path

- [ ] **Mesh store:** investigate whether the existing code can actually support a project like a mesh store. A mesh store keeps each mesh once, in its own coordinates, with placement, look, pose and draw order held as separate records.
- [ ] **Clean-room redesign of mesh rendering.** Investigate a redesign based on Aurora Viewer's renderer, focusing on speed, visual accuracy, performance under stress and correctness.

### Performance work after the main path

- [ ] **Hunt bottlenecks:** find out where the GPU and the CPU waste time.
- [ ] **Review the code for multithreading and multicore use.** Most of the work runs on a single thread, and that throttles the viewer. Identify which tasks can run in parallel across CPU cores and which must stay on the main thread.
- [ ] **Review the code for SIMD opportunities.** Identify where vector instructions could improve performance.

## For later study: image details

Seen by the owner in 82829 (2026-12-26). Not blocking.

- [ ] **Leaves in front of a pendant lamp** show a bright edge where there should be none.
- [ ] **Brightness changes with camera distance** on a lamp, hair and a table. It should stay the same.

## Safety faults

From the code audit of 2026-12-28 (`doc/code-audit-2026-12-28.md`), checked in the code. Not blocking: each is unlikely to happen. They are fixed when the work reaches that code (owner, 2026-12-28).

- [ ] **Animation** (C1.4): the length of a constraint chain is not checked against the room there is for it. The only one of the five that another resident might be able to trigger on purpose. Animations that work today must still play.
- [ ] **Network packet, length of a field** (C1.1): not checked against the size of the packet. In practice only the region's own server can send one.
- [ ] **Network packet, unpacking zeros** (C1.2): can write one byte too far. Harmless today, because the byte lands in the viewer's own next buffer.
- [ ] **PNG** (C1.5, first part): a picture more than 65,535 pixels wide or high gets too little memory.
- [ ] **JPEG** (C2.1): all decoding threads share one return point for errors, so a broken picture can disturb another that is being decoded.

## Open decisions

These questions remain from the legacy OpenGL survey of 2026-12-22.

- [ ] Late occlusion results: count them as visible and never wait, or render conditionally.
- [ ] Shader variants: built at build time, or chosen at run time with defines.
- [ ] How the Slang conversion is staffed and costed.

## Decided

- Order of the work: clean-up first (owner, 2026-12-22).
