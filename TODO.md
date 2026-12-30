<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->
# Vulkanstorm TODO

Started 2026-12-22, the day of the cutoff. Both mesh store attempts (Codex's #710 and ours, #711) failed and were dropped that day; the llrender redesign continues. The work makes the code modern: OpenGL 4.6 as the minimum, shaders in Slang only, Clang as the compiler, and the code in modern C++20. macOS support is dropped from this codebase.

This file is the plan. Work branches are cut from the tip of `vkstorm-devel`.

## Priority: repository streamlining

These come before the main path.

- [x] **One Linux build.** Build once, on GitHub's `ubuntu-latest` runner, with Clang and an Ubuntu 24.04 sysroot (a folder with 24.04's system libraries and headers that the compiler builds against). The viewer gets the newest compiler and still runs on Ubuntu 24.04 and newer. The third-party Linux packages are built against the same 24.04 floor. This moves Linux to Clang ahead of the main path's Clang step. Done: the one build with the 24.04 sysroot and `linux-lts` removed on 2026-12-25 (#718), Clang 23 in place of GCC 14 on 2026-12-30 (#731, #732). Canary keeps GCC 14.
- [ ] **Drop OpenJPEG.** neo-j2k is built in statically, so OpenJPEG is no longer needed. Remove `llimagej2coj`, the `openjpeg` package, the `USE_NEOJ2K=OFF` path and the OpenJPEG CI builds. The OpenJPEG licence notice stays, because neo-j2k contains code ported from OpenJPEG. Allow the neo-j2k source build on FreeBSD, which today stops at the platform check.
- [ ] **Review the CI workflows** across the whole repository for redundancies, and list them for a decision.

## Main path, in order

- [ ] **OpenGL 4.6 as the minimum, macOS removed.** Delete the paths that let the viewer run below 4.6: the Intel downgrade to 3.3, the GL3 and pre-3.0 feature masks, the version ladder in `llgl.cpp`, the compatibility-context option, the `glVertexAttribPointer` fallback and the GL3 shader retries. Delete the dead terrain code (`renderFull4TU`, `renderFull2TU`) and all macOS code and build branches. The exact deletion list is approved before any code changes.
- [ ] **Slang only.** Convert the hybrid Slang/GLSL shaders to pure Slang and retire the handwritten GLSL.
- [x] **Migrate to Clang.** Build with Clang on every platform, in place of MSVC on Windows and GCC on Linux. Done on 2026-12-30 (#731, #732): Clang 23.1.7 with ThinLTO on both.
- [ ] **Dead code clean-up with Clang** (the owner's, 2026-12-30). What to watch for:
  - **Our build hides part of it.** `indra/cmake/00-Common.cmake` switches off `-Wunused-variable`, `-Wunused-but-set-variable` and, for Clang, `-Wunused-local-typedef`. `-Wunused-member-function`, `-Wunused-template` and `-Wunreachable-code` are not part of `-Wall` and have to be asked for. Warnings stop the build, so list them first in a build where they do not.
  - **Clang looks at one file at a time.** It does not report a function that other files could call, even when none does. `-Wmissing-prototypes` lists the ones that could be private to their file; once they are, Clang reports them. The linker's list is no proof on its own: a function missing from it may only have been inlined.
  - **Unused in one build is not unused.** Code can be needed only on Windows or only on Linux, only by an assert (`llassert` is empty in Release), only with Tracy or another build option, or only by a test. Remove what every one of them calls unused.
  - **Called by name.** Menus and interface files (more than a thousand places), region messages and LEAP find functions by name. Clang counts these as used even when nothing asks for the name any more, so look for the name in the XUI files and settings too.
  - **Registered, never mentioned.** 162 static objects only register an interface element, such as `Register<LLButton> r("button")`. If the file sits in one of our libraries and nothing else refers to it, the linker leaves the whole file out: no error, the element is just missing in the viewer. `llui.cpp` and `lllistview.cpp` have notes about this. Removing the last real reference to such a file has the same effect.
  - **The value is unused, the call is not.** In `bool ok = send();` only `ok` can go. Locks and other guards do their work by existing.
  - **A lost call looks like dead code.** Before deleting a function, look up in git when its last caller went, and whether that was meant.
  - **Check after each batch:** both platforms build, the tests pass, and the viewer still opens its menus and windows, because a missing name only shows when the viewer runs.
- [ ] **C++20.** Rewrite old-style code in modern C++20, module by module. The build already compiles as C++20; this step changes the code, not the language setting.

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

Clean-up comes first. The first two items below can run alongside the main path. The last three are performance work and follow the main path.

- [ ] **Find targets in the code** for streamlining, optimisation and correctness fixes.
- [ ] **Mesh store:** investigate whether the existing code can actually support a project like a mesh store. A mesh store keeps each mesh once, in its own coordinates, with placement, look, pose and draw order held as separate records.
- [ ] **Clean-room redesign of mesh rendering.** Investigate a redesign based on Aurora Viewer's renderer, focusing on speed, visual accuracy, performance under stress and correctness.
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

These come from the legacy OpenGL survey of 2026-12-22. The cutoff already answers two of them: 4.6 is the minimum, and there is no GLSL fallback when a driver rejects a shader.

- [ ] Late occlusion results: count them as visible and never wait, or render conditionally.
- [ ] Texture binding: multi-bind (core 4.6), or bindless textures (an extension).
- [ ] Slang output: GLSL 4.60 per variant, or SPIR-V loaded into OpenGL.
- [ ] Shader variants: built at build time, or chosen at run time with defines.
- [ ] How the Slang conversion is staffed and costed.

## Decided

- Order of the work: clean-up first (owner, 2026-12-22).
