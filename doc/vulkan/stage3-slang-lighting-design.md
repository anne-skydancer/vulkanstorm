<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->

# Stage 3 Design Spec: Slang Shader Pipeline, Modular Lighting & Virtual Shadow Maps

> **Prerequisite**: Stage 2d — OpenGL 4.6 Core Profile (PR #673)
> **Related**: [gl46-transition-design.md](gl46-transition-design.md), [direction-2026-10-29.md](direction-2026-10-29.md)

---

## 1. Goals & Design Principles

1. **Physical Consistency**: Light behaves like light and shadows behave like shadows — across Sun, Moon, Projectors, and Point Lights — with no artificial light-count cliffs, no hard distance pop-in, no bright silhouette halos, no wall leaks, and no own-avatar shadow lag.
2. **Slang as the Single Shader Language**: Author all shaders in **Slang** (`.slang`) with real modules, interfaces, and compile-time type checking, outputting **standard GLSL 460** (`#version 460 core`) for OpenGL 4.6 Core at runtime — **zero GL SPIR-V at runtime** (avoiding AMD OpenGL SPIR-V driver issues).
3. **1:1 Vulkan 1.3 Readiness**: CI validates every `.slang` entry point against **both** OpenGL 4.6 GLSL and Vulkan 1.3 SPIR-V (`-target spirv`), so the exact same `.slang` shader tree moves directly into `vkstorm-vulkan` with zero rewrite.
4. **No `llvolume` Changes**: Leaves `llvolume` untouched to avoid merge conflicts with `release-clean`.
5. **Performance Floor**: Maintains the frame-rate floor (~60 fps standing still in a ~60-avatar crowded room, never below 25 fps while moving, at default tier).

---

## 2. Slang -> GLSL 460 Toolchain & CI Pipeline

- **Authoring root**: `indra/newview/app_settings/shaders_slang/`
- **Generated GLSL 460 output**: `indra/newview/app_settings/shaders/slang_gen/`
- **Compiler script**: `scripts/shaders/compile_slang.py`
  - Emits deterministic `#version 460 core` GLSL (`slangc -target glsl -profile glsl_460 -line-directive-mode none`).
  - Validates every entry point against Vulkan 1.3 SPIR-V (`slangc -target spirv -profile spirv_1_5`) and `spirv-val` + `glslangValidator -G` when available.
  - `--check` mode enforces zero drift between `.slang` sources and committed `slang_gen/*.glsl`.
- **Phased Full-Tree Migration**:
  - **3.0**: Slang toolchain, global binding contract (`bindings.slang` <-> `llslangbindings.h`), modular light interfaces (`sun`, `moon`, `point_light`, `projector`), `light_cluster.slang` compute pass, and CI gate.
  - **3.1**: Clustered Deferred Lighting pass (`deferred_lighting.slang`) wired into `LLPipeline`, replacing per-light draw-call loops.
  - **3.2**: Virtual Shadow Maps (`vsm_mark_pages.slang`, `shadow_vsm.slang`, `128x128` physical page pool + static/dynamic cache + MDI page rendering).
  - **3.3+**: Migrate remaining shaders (Geometry/PBR/Materials -> Sky/Atmosphere/Clouds/Water -> Post/OIT/UI) module by module, retiring legacy GLSL cleanly.

---

## 3. Global Buffer & Binding Contract (GL 4.6 Core <-> Vulkan 1.3)

Mirrored 1:1 between `shaders_slang/core/bindings.slang` and `indra/newview/llslangbindings.h` (`alignas(16)`, `static_assert(sizeof(...))`, no `glm::mat3`/`glm::vec3` in GPU structs):

| Binding | Type | Buffer / Resource | Notes |
|---|---|---|---|
| `1` | SSBO | `LightListSSBO` | Active Point Lights & Projectors (`GpuLight[]`, up to 1024) |
| `2` | SSBO | `ClusterGridSSBO` | Per-cluster `{ offset, count }` (`16 x 9 x 24 = 3,456` clusters) |
| `3` | SSBO | `ClusterIndexSSBO` | Compact light-index list written by `light_cluster.slang` |
| `4` | SSBO | `VsmLightMetaSSBO` | Per-shadow-view matrix, clip planes, virtual page base, bias params |
| `5` | SSBO | `VsmPageTableSSBO` | Virtual -> Physical `128x128` page mapping (`valid`, `dirty`, physical page XY) |
| `6` | SSBO | `VsmPageRequestSSBO` | Atomic request bitmask written by `vsm_mark_pages.slang` |
| `7` | SSBO | `SkinPaletteSSBO` | Stage 2a triple-buffered persistent-mapped skin palette |
| `13` | UBO | `PerViewUBO` | View, proj, invProj, viewToWorld, cameraPos, viewport, clusterGrid, sun/moon params (binding 0 belongs to the reflection probes' UBO in GL) |
| `Tex 0..4` | Sampler2D | G-Buffer | Depth, Albedo/PBR, Normal/Roughness, Emissive/Spec, GBufferFlags |
| `Tex 5` | Sampler2D | `VsmDepthPool` | Physical `D32F` page pool (`4096x4096` = 1,024 `128x128` pages, `GL_NEAREST`) |
| `Tex 6` | Sampler2D | `VsmTransPool` | Physical `RGBA16` Beer-Lambert transmittance pool (`GL_NEAREST`, `.a` min depth) |
| `Tex 7..9` | Sampler2D | Atmosphere / Clouds / Projectors | AT2-2 transmittance LUT, cloud shadow map, projector texture atlas |

---

## 4. Modular Light Architecture (`shaders_slang/`)

```text
shaders_slang/
├── manifest.json
├── core/
│   ├── bindings.slang          // Global binding indices & POD UBO/SSBO structs
│   ├── gbuffer.slang           // Unified G-buffer decode -> SurfaceData
│   ├── brdf.slang              // Unified PBR (GGX + IBL) & Classic Blinn-Phong response
│   └── shadow_vsm.slang        // ONE Virtual Shadow Map + Beer-Lambert transmittance lookup
├── lights/
│   ├── light_common.slang      // SurfaceData, LightSample, ILight interface
│   ├── sun.slang               // Sun module (physical disc, atmosphere T, cloud shadow, VSM clipmap)
│   ├── moon.slang              // Moon module (first-class peer to Sun, VSM clipmap)
│   ├── point_light.slang       // Point light module (attenuation + 6-face VSM cubemap)
│   └── projector.slang         // Projector module (frustum projection, ambiance, VSM frustum)
└── passes/
    ├── light_cluster.slang     // Compute: bins Point Lights & Projectors into 16x9x24 frustum clusters
    ├── vsm_mark_pages.slang    // Compute: marks visible 128x128 VSM pages from G-buffer depth
    ├── vsm_shadow_pass.slang   // Unified opaque + alpha-mask + continuous transmittance pass
    └── deferred_lighting.slang // General lighting pass: Sun + Moon + Clustered Point & Projector lights
```
