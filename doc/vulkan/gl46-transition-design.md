<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Copyright (C) 2026, Anne Skydancer (Vulkanstorm) -->

# OpenGL 4.6 Core (AZDO) Transitional Renderer Design

> Status: Design & Audit (2026-12-14)
> Base audited: `vkstorm-release` (`b42e7b2c718`)
> Related: [direction-2026-10-29.md](direction-2026-10-29.md), [architecture.md](architecture.md), [shader-contracts.md](shader-contracts.md)

## 1. Purpose & Platform Scope

Vulkanstorm's long-term plan is to keep the C++ codebase clean and lean, modernize the OpenGL renderer so it is fast and maintainable on **Windows and Linux** (`windows-latest`, `linux-latest`, `linux-lts`), and then port cleanly to Rust and Vulkan (`vkstorm-vulkan`).

**Owner decision (2026-12-14): macOS support is dropped and OpenGL 4.6 is the hard baseline.** Vulkanstorm targets Windows and Linux exclusively, with OpenGL 4.6 as the minimum required GL version (no GL 3.x / 4.1 / 4.3–4.5 feature-tier fallbacks). Dropping macOS removes Apple's OpenGL 4.1 ceiling, MoltenVK/Metal portability constraints, Apple developer/notarization overhead, and `LL_DARWIN`-specific GL workarounds, allowing every GL 4.6 feature (DSA, persistent-mapped buffers, separate vertex formats, Sampler Objects, SSBOs, compute shaders, MDI, and core `gl_DrawID`) to be used unconditionally on the path to native **Vulkan 1.3**.

Notably, the GL 4.6 entry points (`glMultiDrawElementsIndirect`, `glBufferStorage`, `glNamedBuffer*`, `glBindSampler`, `glBindTextureUnit`, `glVertexAttribFormat`, `glBindVertexBuffer`, `glCreateVertexArrays`, `glTextureStorage*`) are **already loaded** in `indra/llrender/llgl.cpp:599-991,1890-2214`, with zero call sites today.

---

## 2. Current-State Audit Summary (`vkstorm-release`)

### 2.1 OpenGL Pipeline Bottlenecks
1. **Single global dummy VAO (`indra/llrender/llrender.cpp:882-886`)**: Every VBO switch in `LLVertexBuffer::setBuffer()` (`llvertexbuffer.cpp:1752-1899`) re-issues up to 14 `glVertexAttribPointer` calls; every shader bind (`llglslshader.cpp:1075-1080`) calls `LLVertexBuffer::unbind()` and loops `glEnable/DisableVertexAttribArray`.
2. **Per-draw uniform churn**:
   - `LLRender::syncMatrices()` (`llrender.cpp:1016-1164`) runs on every `drawRange`/`drawArrays`, unconditionally computes `glm::inverse(mat)` on every modelview change even when unused, and stores non-`thread_local` `static` caches inside `thread_local gGL`.
   - `LLRenderPass::uploadMatrixPalette()` (`lldrawpool.cpp:683-761`) uploads up to ~5.3 KB via `glUniformMatrix3x4fv` per rigged mesh per pass (deferred, shadows, alpha, glow, reflections).
   - `LLFetchedGLTFMaterial::bind()` (`llfetchedgltfmaterial.cpp:64-153`) binds 4 textures + uploads 8 individual uniforms on every PBR draw call with no material deduplication.
3. **Empty-pass & eager shader-prep churn**:
   - `LLDrawPoolMaterials` (`lldrawpoolmaterials.cpp:47-103`, `pipeline.cpp:4481-4499`) runs 24 passes/frame and calls `gPipeline.bindDeferredShader()` (binding G-buffer textures, shadow maps, and uploading 6× `mat4` shadow matrices at `pipeline.cpp:10251-10262`) even when a pass has 0 draw calls.
   - `LLDrawPoolAlpha::renderPostDeferred()` (`lldrawpoolalpha.cpp:105-219`) runs twice per frame (pre/post-water) and eagerly binds/configures all 32 `gDeferredMaterialProgram` variants plus rigged/stochastic variants even when none are drawn.
4. **Per-light deferred draw calls (`pipeline.cpp:10667-10922`)**: Allocates `std::list` containers every frame and issues 1 draw call + 5 uniforms + `syncMatrices()` per local light (up to 256).
5. **Hash maps in the inner draw loop**: `LLGLSLShader::mValue` (`llglslshader.h:308-309`, `unordered_map<GLint, LLVector4>`, plus inverted assert at `llglslshader.cpp:1359`) and `LLGLState::sStateMap` (`llgl.cpp:2461`, 3–4 hash ops per RAII scope).
6. **Texture & sampler state churn**: `LLTexUnit::bindFast()` (`llrender.cpp:194-218`) skips checking `mCurrTexture == texname`; render targets mutate `glTexParameteri` on every bind (`llrendertarget.cpp:498-502`).
7. **Immediate-mode UI & VBO pooling**: `gGL.flush()` (`llrender.cpp:1621-1776`) hashes verts with XXH64 + calls `steady_clock::now()` on every cache hit; `LLDefaultVBOPool` allocates `GL_DYNAMIC_DRAW` for static geometry and keeps permanent CPU shadow copies (`mMappedData`).
8. **Redundant copies & sync stalls**: Both `doAtmospherics` and `doWaterHaze` (`pipeline.cpp:11001-11088`) run full-screen `gCopyDepthProgram` passes; `LLRenderTarget::flush()` bounces through FBO 0; `checkOcclusion()` (`llvieweroctree.cpp:1134-1149`) forces blocking `glGetQueryObjectuiv` stalls after 4 frames; `PASS_ALPHA` shadow casters switch GLTF/classic shaders inside the draw loop without sorting.

### 2.2 Mesh Simplification, LOD & Rendering Findings
1. **Broken PBR batching (`llvovolume.cpp:6689-6722, 5805-5807, 5883`)**: `CompareBatchBreaker` sorts by legacy `getMaterialID()` and `getTexture()` (both null for PBR), never by `getGLTFRenderMaterial()`, while `registerFace()` recomputes uncached `gltf_mat->getHash()` and breaks batches on mismatch.
2. **Meshoptimizer underuse (`llvolume.cpp:5768-5932`)**: Runtime `cacheOptimize()` runs `meshopt_optimizeVertexCache<U16>` and stops — no `meshopt_optimizeOverdraw` and no `meshopt_optimizeVertexFetch`. MikkTSpace (`5688-5917`) explodes meshes to unindexed `mNumIndices` copies (~3–6× memory). Upload-side `LLVolumeFace::optimize()` (`5310-5412`) still welds with `std::map<U64, vector>`, and 260 lines of dead Forsyth code remain at `5414-5675`.
3. **Simplification & LOD quirks**: `LLMeshOptimizer::simplify` (`llmodelpreview.cpp`) is upload-only with `options = 0` (no `LockBorder` / `simplifyWithAttributes`). `LLVOVolume::calcLOD()` (`llvovolume.cpp:1766`) keeps a historical 2× radius inflation on rigged avatar attachments, holding avatars at high LOD twice as far away as intended.
4. **Low-level bugs**: Missing comma in `vb_type_name[]` (`llvertexbuffer.cpp:760-761`), stale `sLastMask` in `setBuffer()` (`1776-1787`), 1-byte overlap per 64 KB chunk in `flush_vbo()` (`1469-1478`), potential 12-byte SIMD tail overrun in `LLFace::getGeometryVolume()` (`llface.cpp:2267-2277`).
5. **Full spatial-group VBO teardown & CPU vertex baking (`llvovolume.cpp:6093-7070`, `llface.cpp:2140-2238`)**: Any single dirty face marks the whole `LLSpatialGroup` `GEOM_DIRTY`, destroying all `LLDrawInfo`s, allocating new VBOs, and baking transforms on the CPU. Zero instancing, zero `glDrawElementsBaseVertex`, zero MDI.
6. **Vertex format bloat (76–96 B/vert vs. ~28–36 B/vert packed)**: `float4` normals (dead `.w`), `float4` tangents, `float4` float-encoded weights, per-face constant color/emissive splatted across every vertex (1 glowing face forces `MAP_EMISSIVE` onto all 8 VBO types in the group, `llvovolume.cpp:6542-6552`), and deferred `alpha_mask` unconditionally adds +32 B/vert (`MAP_TANGENT | MAP_TEXCOORD1 | MAP_TEXCOORD2`, `6561`).

---

## 3. GL 4.6 Core → Vulkan 1.3 Mapping

| GL 4.6 Core Primitive | Vulkan 1.3 Equivalent | Replaces |
|---|---|---|
| DSA (`glCreate*`, `glNamedBuffer*`, `glBindTextureUnit`) | Explicit handles (`VkBuffer`, `VkImage`, descriptors) | Global bind-to-edit state machine & `glActiveTexture` churn |
| Persistent-mapped `glNamedBufferStorage` | `HOST_VISIBLE \| HOST_COHERENT` ring buffers | `gGL.flush()` XXH64 cache, `GL_DYNAMIC_DRAW`, permanent `mMappedData` |
| Separate vertex format (`glVertexAttribFormat` / `glBindVertexBuffer`) + packed `INT_2_10_10_10_REV` | `VkPipelineVertexInputState` + `vkCmdBindVertexBuffers` | Single dummy VAO, 14× `glVertexAttribPointer`, 96 B/vert bloat |
| Immutable `glCreateSamplers` / `glBindSamplers` | `VkSampler` | Per-bind `glTexParameteri` mutations on render targets |
| SSBOs + explicit `layout(binding = N)` (`PerView`, `Material`, `SkinPalette`, `PerDraw`) | Descriptor sets + storage buffers | `syncMatrices()`, `uploadMatrixPalette()`, `LLFetchedGLTFMaterial::bind()`, `mapUniformTextureChannel` |
| `glMultiDrawElementsIndirect` + core `gl_DrawID` | `vkCmdDrawIndexedIndirect` + `gl_DrawID` | Per-`LLDrawInfo` draw loops & CPU vertex baking in `rebuildGeom()` |
| Compute passes (`glDispatchCompute`) | Vulkan compute pipelines | Blocking `glGetQueryObjectuiv` stalls & 256 per-light draw calls |

---

## 4. Hidden Traps & Hazards (Read Before Coding)

An OpenGL 4.6 Core transition in a 20-year-old Second Life viewer is **not** a drop-in swap. Every item below is a real hazard in this codebase and must be engineered around explicitly:

### 4.1 Non-Shared GL Objects & Worker Contexts
- Second Life runs worker GL contexts (texture upload/decode). In OpenGL, **VAOs and FBOs are container objects and are NOT shared across contexts**, while VBOs, textures, samplers, and shaders are shared.
- **Trap**: Putting a VAO cache in a global/static map will silently fail or crash if any worker context ever touches `LLVertexBuffer` or `shutdown()` paths.
- **Rule**: Keep VAO caches strictly per-context (`thread_local` / owned by `LLRender`), and verify every caller/thread before adding caches or frees.

### 4.2 Compatibility-Profile Assumptions Baked Into SL
- Flipping straight to a **GL 4.6 Core** context will immediately break legacy calls scattered through UI, debug, and texture code:
  - `GL_ALPHA`, `GL_LUMINANCE`, `GL_LUMINANCE_ALPHA`, `GL_INTENSITY` internal texture formats (used by font glyphs, UI masks, terrain/alpha textures) are **removed in Core** and must be migrated to `GL_R8` / `GL_RG8` + `GL_TEXTURE_SWIZZLE_RGBA`.
  - `glLineWidth(w > 1.0f)` throws `GL_INVALID_VALUE` in Core.
  - `GL_QUADS` / `GL_POLYGON`, VAO 0 bindings, `glPolygonMode` on single faces, and legacy GLSL shaders lacking explicit `layout(location)` or using `texture2D`/`gl_FragColor` fail in Core.
- **Rule**: Adopt all GL 4.6 AZDO features (DSA, persistent buffers, per-mask VAOs, Sampler Objects, SSBOs, MDI, compute) **first on a 4.6 Compatibility context** (supported on all Windows/Linux NVIDIA, AMD, and Intel/Mesa drivers), and flip the context flag to **Core** only after a dedicated compatibility-call audit passes with zero GL errors.

### 4.3 Texture Binding vs. Bindless Textures Under Streaming & Eviction
- MDI (`glMultiDrawElementsIndirect`) can batch thousands of meshes into one draw call, **only if** the fragment shader can access each draw's textures without rebinding texture units between draws.
- **Trap**: `GL_ARB_bindless_texture` is **not core in GL 4.6** (it is a vendor extension), and SL aggressively streams, discards, resizes, and evicts `LLViewerTexture`s every frame. A single stale or non-resident bindless handle causes an immediate GPU device-lost hang. Furthermore, bindless texture handles do not map 1:1 to standard Vulkan without `VK_EXT_descriptor_indexing` + strict lifetime tracking.
- **Rule**: Design GPU-resident material tables around a **generation-tracked texture handle table** (or fixed-size bind-per-batch texture arrays / descriptor-indexed slots with explicit eviction barriers) rather than raw unmanaged bindless handles. Start MDI on depth-only opaque shadow passes and single-material/PBR batches before tackling arbitrary multi-texture classic faces.

### 4.4 Not All SL Meshes Are Static Immutable Assets
- SL has many CPU-mutated or procedurally rebuilt geometries: flexi prims (`LLVolumeImplFlexible`), avatar morphs/baked meshes, terrain patches (`LLSurfacePatch`), water, particles, ribbons, HUDs, and in-world edited prims (scale, shear, path-cut, `llSetTextureAnim`).
- **Trap**: Assuming every `LLVolume` can live in a single immutable GPU buffer breaks editing, flexis, and animated UVs.
- **Rule**: Split geometry cleanly into two paths:
  1. **Immutable mesh assets** (downloaded `.llm` mesh LODs) → static GPU vertex/index pools + `PerDraw` SSBO transforms + MDI (`baseVertex`).
  2. **Dynamic/procedural geometry** (flexis, terrain, particles, UI, edited prims) → persistent-mapped triple-buffered ring buffer.

### 4.5 Hidden CPU Readers of `LLVertexBuffer::mMappedData` & U16 Index Limits
- **Trap 1**: Dropping `mMappedData` CPU mirrors naively will break any code that still reads back vertex/index striders on the CPU (selection outlines, picking/raycasts, HUDs, debug overlays, impostor/snapshot paths, `LLFace::getGeometryVolume` clone on selected PBR faces at `llface.cpp:1385-1403`). Every `getVertexStrider` / `getIndexStrider` caller must be audited before releasing CPU mirrors on static VBOs.
- **Trap 2**: SL's `LLVolumeFace` uses `U16` indices (`<= 65,535` vertices). Packing multiple mesh assets into a shared mega-buffer for MDI **requires** `baseVertex` in `DrawElementsIndirectCommand` (or U32 indices) so U16 indices do not overflow.

### 4.6 Global State Desync (`LLRender`, `LLGLState`, `gPipeline.mRT` Hot-Swapping)
- **Trap 1**: `LLTexUnit` and `LLGLState` cache GL state on the CPU, while raw `gl*` calls (and new DSA calls like `glBindTextureUnit` or `glBindSampler`) bypass those caches. Mixing DSA and `LLTexUnit` without updating `LLTexUnit`'s cached binding causes silent wrong-texture bugs.
- **Trap 2**: `LLReflectionMapManager` hot-swaps `gPipeline.mRT = &gPipeline.mAuxillaryRT` (`llreflectionmapmanager.cpp:799`) and mutates global camera/frustum/FBO state during probe updates. Any `PerView` UBO or render-pass graph must explicitly parameterize the active view rather than reading globals.

### 4.7 Persistent-Mapped Buffer Synchronization (Silent GPU/CPU Races)
- **Trap**: Writing to a `GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT` ring buffer without per-frame-in-flight fences (`glFenceSync` / `glClientWaitSync`) causes torn vertices, flickering UI, and corrupted skin palettes because the CPU overwrites data the GPU is still reading 1–2 frames behind.
- **Rule**: Always triple-buffer ring allocations (3 frames in flight), guard each frame's slice with a `GLsync` fence, and handle ring overflow gracefully (grow or fallback) without stalling the main thread.

### 4.8 GLM Alignment & `std140` / `std430` Padding
- `indra/cmake/00-Common.cmake:43` defines `GLM_FORCE_DEFAULT_ALIGNED_GENTYPES=1`, which pads `glm::mat3` to 12 floats (48 bytes) instead of 9 floats (36 bytes) — already caught once during AT2-2 (`at_view_to_world`).
- **Rule**: Never put `glm::mat3` or `glm::vec3` directly in UBO/SSBO structs. Use explicit POD structs with `float[4]` / `float[16]`, `alignas(16)`, and `static_assert(sizeof(...) == ...)` verified against the GLSL `std140`/`std430` layout.

### 4.9 Alpha Sorting & SL's Translucent-Heavy Scenes
- MDI works cleanly for opaque, alpha-masked, and Stochastic OIT (`RenderAlphaSortMethod 1`) passes, but legacy sorted alpha (`RenderAlphaSortMethod 0`) requires per-face/per-object back-to-front draw order. Legacy alpha must remain on an ordered draw path (or sorted indirect command list).

### 4.10 Cross-Vendor Driver Behavior (NVIDIA vs. AMD/Mesa) & GL 4.6 SPIR-V
- **Barriers**: NVIDIA's GL driver is forgiving about missing `glMemoryBarrier()` calls between compute/SSBO writes and indirect/fragment reads; AMD and Mesa will immediately corrupt frames (and Vulkan validation will reject them). Always place exact `glMemoryBarrier` bits (`GL_COMMAND_BARRIER_BIT`, `GL_SHADER_STORAGE_BARRIER_BIT`, `GL_TEXTURE_FETCH_BARRIER_BIT`, `GL_BUFFER_UPDATE_BARRIER_BIT`).
- **GL 4.6 SPIR-V (`glShaderBinary`)**: While core in GL 4.6, GL SPIR-V has known driver quirks across Mesa/AMD/NVIDIA (especially `glSpecializeShader` and reflection). Keep **GLSL 460** with explicit `layout(location = N)` / `layout(binding = N)` as the source format during the GL 4.6 transition, and defer SPIR-V emission until the shader contract is completely standardized for Vulkan.

---

## 5. Phased Execution Roadmap

Each stage ships as a dedicated `codex/` feature branch + PR against `vkstorm-release`, measured against the frame-rate floor (~60 fps standing still in a ~60-avatar crowded room, never below 25 fps while moving) and verified in-world with a Release build.

### Stage 0 — High-ROI Cleanup & Bug Fixes (Low Risk, No GL Version Bump)
- Fix PBR `CompareBatchBreaker` (`llvovolume.cpp:6689-6722`) and cache `LLGLTFMaterial::getHash()`.
- Skip empty passes in `LLDrawPoolMaterials` (and stop calling `bindDeferredShader()` for G-buffer geometry writers); lazily prepare alpha shaders in `LLDrawPoolAlpha`.
- Add `meshopt_optimizeOverdraw` + `meshopt_optimizeVertexFetch` to `LLVolumeFace::cacheOptimize()`, replace `LLVolumeFace::optimize()` with `meshopt_generateVertexRemapMulti`, and remove dead Forsyth code (`llvolume.cpp:5414-5675`).
  - *Reverted 2026-12-17 (PR #681):* `llvolume.cpp` is back to Firestorm 7.2.5 plus the five mesh security fixes. The overdraw and vertex-fetch passes are dropped for creator mesh fidelity (reordering triangles inside a face is visible in blended faces), and the Forsyth code stays as upstream has it.
- Replace `LLGLState::sStateMap` with a `U32` bitmask; replace `LLGLSLShader::mValue` hash map with a flat vector; fix `LLTexUnit::bindFast()` redundant-bind check; fix `syncMatrices()` eager `glm::inverse()` and `static` cache.
- Fix the 4 low-level bugs: `vb_type_name[]` missing comma, stale `sLastMask`, `flush_vbo()` 1-byte overlap, and `LLFace::getGeometryVolume()` SIMD tail overrun.
- Sort `PASS_ALPHA` shadow casters by GLTF vs. classic before drawing.

### Stage 1 — GL 4.6 AZDO State & Buffer Foundation (On 4.6 Compatibility Context)
- Per-context cached VAOs per `mTypeMask` using `glVertexAttribFormat` / `glVertexAttribBinding` / `glBindVertexBuffer`.
- Immutable Sampler Objects (`glCreateSamplers` / `glBindSampler`) + `glBindTextureUnit` (synchronized with `LLTexUnit`).
- `PerView` UBO (view/proj/inv-proj/camera/sun/shadow matrices, explicit POD layout), eliminating `syncMatrices()` for view-level uniforms.
- Triple-buffered, fence-synchronized persistent-mapped ring buffer (`glNamedBufferStorage`) replacing `gGL.flush()` XXH64 cache and dynamic VBO streaming.
- Audit `mMappedData` readers and release CPU shadow copies on static VBOs.

### Stage 2 — SSBOs, Packed Meshes & Multi-Draw Indirect
- Per-frame `SkinPalette` SSBO replacing `glUniformMatrix3x4fv` (major 60-avatar room win).
- Packed vertex format (`GL_INT_2_10_10_10_REV` normals/tangents, `u8vec4`+`unorm8vec4` weights, stop splatting per-face constant color/emissive onto every vertex, fix `MAP_EMISSIVE` spill and unnecessary alpha-mask attributes).
- Immutable per-asset GPU mesh buffers (`baseVertex` + U16/U32) + `PerDraw` & `Material` SSBOs + `glMultiDrawElementsIndirect` (`gl_DrawID`) for static world & shadow passes.
- Audit and eliminate remaining Compatibility-profile texture formats (`GL_ALPHA`/`GL_LUMINANCE`) and calls (`glLineWidth > 1`), then switch context creation to **GL 4.6 Core**.

### Stage 3 — GPU-Driven Passes & Explicit Render-Pass Graph
- Clustered local lights compute pass (replacing per-light draw calls and `std::list` allocations).
- Hi-Z depth pyramid + compute occlusion culling (replacing blocking `GL_QUERY_RESULT` stalls).
- Explicit render-pass/FBO graph eliminating FBO-0 `flush()` bounces, duplicate `gCopyDepthProgram` draws, and `gPipeline.mRT` hot-swapping during reflection probe updates.
- At the end of Stage 3, the C++ renderer already matches Vulkan's exact data layout, synchronization, and pass model, making the subsequent Rust + Vulkan transcription direct and idiomatic.
