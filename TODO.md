<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->
# Vulkanstorm TODO

Started 2026-12-22, the day of the cutoff. Both renderer redesigns were dropped that day. The work now keeps the existing renderer and makes it modern: OpenGL 4.6 as the minimum, shaders in Slang only, Clang as the compiler, and the code in modern C++20. macOS support is dropped from this codebase.

This file is the plan. Work branches are cut from the tip of `vkstorm-devel`.

## Main path, in order

- [ ] **OpenGL 4.6 as the minimum, macOS removed.** Delete the paths that let the viewer run below 4.6: the Intel downgrade to 3.3, the GL3 and pre-3.0 feature masks, the version ladder in `llgl.cpp`, the compatibility-context option, the `glVertexAttribPointer` fallback and the GL3 shader retries. Delete the dead terrain code (`renderFull4TU`, `renderFull2TU`) and all macOS code and build branches. The exact deletion list is approved before any code changes.
- [ ] **Slang only.** Convert the hybrid Slang/GLSL shaders to pure Slang and retire the handwritten GLSL.
- [ ] **Migrate to Clang.** Build with Clang on every platform, in place of MSVC on Windows and GCC on Linux.
- [ ] **C++20.** Rewrite old-style code in modern C++20, module by module. The build already compiles as C++20; this step changes the code, not the language setting.

## Investigations

Clean-up comes first. The first two items below can run alongside the main path. The last three are performance work and follow the main path.

- [ ] **Find targets in the code** for streamlining, optimisation and correctness fixes.
- [ ] **Mesh store:** investigate whether the existing code can actually support a project like a mesh store. A mesh store keeps each mesh once, in its own coordinates, with placement, look, pose and draw order held as separate records.
- [ ] **Hunt bottlenecks:** find out where the GPU and the CPU waste time.
- [ ] **Multi-threading:** most of the work runs on a single thread, and that throttles the viewer. Find what can move to other cores and what must stay on the main thread.
- [ ] **SIMD:** find where vector instructions could help.

## Open decisions

These come from the legacy OpenGL survey of 2026-12-22. The cutoff already answers two of them: 4.6 is the minimum, and there is no GLSL fallback when a driver rejects a shader.

- [ ] Late occlusion results: count them as visible and never wait, or render conditionally.
- [ ] Texture binding: multi-bind (core 4.6), or bindless textures (an extension).
- [ ] Slang output: GLSL 4.60 per variant, or SPIR-V loaded into OpenGL.
- [ ] Shader variants: built at build time, or chosen at run time with defines.
- [ ] How the Slang conversion is staffed and costed.

## Decided

- Order of the work: clean-up first (owner, 2026-12-22).
