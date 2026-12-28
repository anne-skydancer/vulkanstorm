<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Vulkanstorm Viewer Code Audit

- **Date:** 2026-12-28
- **Branch:** `vkstorm-release`
- **Audited Commit:** `4dc78ab9b92` (`People in busy regions: wait 300 seconds before asking for them again, not 120`)
- **Scope:** Read-only static audit of `indra/llrender/`, `indra/newview/`, GLSL shaders under `indra/newview/app_settings/shaders/`, `indra/llappearance/`, `indra/llcharacter/`, `indra/llimage/`, `indra/llimagej2cneo/`, `indra/llimagej2coj/`, `indra/llmath/`, `indra/llprimitive/`, `indra/llcommon/`, `indra/llcorehttp/`, `indra/llmessage/`, `indra/llfilesystem/`, `indra/llui/`, `indra/llaudio/`, `indra/llwebrtc/`, and `indra/llplugin/`.
- **Methodology & Ground Rules:** Every finding below is verified directly against the current source and its live callers. Settled architectural decisions on `vkstorm-release` up to 2026-12-27 (including `LLTextureStore`, `neo-j2k`, stochastic shadows/transparency, and the separate avatar shadow proxy pass) are taken as ground and not relitigated; this document records concrete bottlenecks, memory/VRAM waste, and correctness defects in today's implementation.

---

## Executive Summary

### Highest-Impact Bottlenecks

| ID | Subsystem | Finding | Quantified Impact |
| --- | --- | --- | --- |
| B1.1 | Local Shadows / GL | `llproxy::Pass` issues 33 synchronous `glGet*` / `glIsEnabled*` queries, string `glGetUniformLocation` lookups, and `glNamedBufferData` buffer reallocations per shadowed lamp inside `renderDeferredLighting` | 400–800 synchronous GL driver queries and 24–144 UBO reallocations per frame in 12–24 lamp crowded scenes |
| B2.1 | Particles / Alpha | 100% of particles (including zero-glow particles) are drawn twice on the GPU every frame (`PASS_ALPHA` + `renderEmissives`) | 2× particle draw calls and 2× particle fragment fill-rate in every scene |
| B2.2 | Avatars / Rigging | Unchanged `LLJoint::setRotation` / `setScale` dirty all ~210+ joints per avatar every frame; `LLPoseBlender` churns `std::map` + `std::list` heap nodes every frame | ~12,600+ redundant matrix rebuilds/frame and 150k–300k heap allocs/sec at 60 fps (60 avatars) |
| B2.3 | Avatars / IK | `LLKeyframeStandMotion` never clears `mTrackAnkles`; `updateFootstepSounds` runs 2 terrain raycasts before checking if any footstep animation is active | Up to 240 wasted terrain raycasts + 120 3-bone IK matrix inversions/frame on 60 standing avatars |
| B3.1 | Pipeline / Spatial | `ALPHA_DIRTY` view-angle resort (>37° camera turn) destroys and rebuilds all 16 VBO buckets (including 100% of static opaque geometry) in any group with even one alpha face | Full CPU re-transform and GPU VBO reallocation of static buildings/linksets during camera orbit |
| B4.1–B4.2 | UI / Fonts | `LLFontGL::render` breaks 30-glyph batching on `last_char != wch`; `LLFontVertexBuffer` invalidates 100% of text VBOs on every scroll or floater-drag frame | 1-glyph (6-vertex) flushes ~97% of the time; full UI text relayout + VBO rebuild every scroll/drag frame |
| B1.3–B1.4 | GL Textures | NVIDIA `LLImageGLThread` blocks on `glClientWaitSync` after every texture; `sub_image_lines` issues 1 `glTexSubImage2D` per scanline for non-32-aligned/sub-rect uploads | Serializes background uploads to ~1–2 textures/frame; up to 1,080 GL calls/frame on sub-rect/media/glyph updates |
| B5.1–B5.3 | Threading / HTTP | Windows `ThreadPool` (`sleepy_robin`) spin-polls `Sleep(1)` at 1,000 Hz/thread; `HttpService` sleeps 2–15.6 ms after every `curl_multi_perform`; `LLQueuedThread::shutdown` stalls 5–15s | 8,000–16,000 idle context switches/sec; throttled HTTP throughput; 5–15s viewer exit freeze |

### Largest Memory & VRAM Wastes

| ID | Type | Subsystem | Finding | Quantified Waste |
| --- | --- | --- | --- | --- |
| M2.1 | System RAM | `llrender` | `LLDefaultVBOPool` permanently pins a 1:1 CPU shadow buffer (`mMappedData` / `mMappedIndexData`) for every GPU VBO/IBO, even when uploaded directly via `glNamedBufferSubData` | ~250–500 MB RAM |
| M3.1 | System RAM | Inventory / UI | `LLFolderViewItem` + `LLViewerInventoryItem` eager view/VBO/sentinel allocation and `std::string mRuntime` on 100% of items | >300 MB RAM & >1.6M empty STL sentinel allocs (200k items) |
| M1.1 | GPU VRAM | Shadows / Probes | `mAuxillaryRT` and `mHeroProbeRT` each allocate four `2576×2576` sun shadow depth targets; `gCubeSnapshot` only ever renders cascades 0–1 | 202.6 MiB total (101.3 MiB never rendered or sampled) |
| M2.2 | System RAM | Textures / PBR | `destroySavedRawImage()` compares uptime timestamp against relative duration; PBR editor, model preview, and sculpts pin raw images with `F32_MAX` | Up to 64 MB per 4-map 2048² PBR material + tens of MB for sculpts, retained for entire session |
| M3.3 | System RAM | Avatars / Animesh | Dead binormal arrays, per-avatar duplicated static string maps, embedded `LLJoint` caches, and full system-avatar structures on every `LLControlAvatar` | >65 MB RAM across 60 avatars + animesh |
| M1.2 | GPU VRAM | Appearance | Closing Appearance Editor never calls `LLTexLayerSet::destroyComposite()` on up to eleven `1024×1024` dynamic FBOs | 44 MB VRAM + per-frame dynamic texture polling |
| M1.5 | GPU VRAM | Pipeline / Post | `mSMAABlendBuffer` never freed on FSAA switch or `releaseScreenBuffers()`; unused depth attachments on probe blur FBOs | 8–33 MB (SMAA) + 5–20 MiB (probe blur depth) |
| M3.4 | System RAM | Parcels | `LLViewerParcelMgr` allocates 8192×8192 m (`2048×2048`) overlay arrays unconditionally before resetting to 256×256 m (`64×64`) | 13.48 MB RAM wasted (99.9% unused on SL regions) |

### Highest-Severity Correctness Defects

| ID | Severity | Subsystem | Defect |
| --- | --- | --- | --- |
| C1.1–C1.2 | Critical | `llmessage` | Unchecked `MVT_VARIABLE` payload length (remote up-to-65 KB heap OOB read / OOM crash); `zeroCodeExpand` pre-circuit 1-byte overflow & packet header overwrite |
| C1.4 | Critical | `llcharacter` | Remote `.anim` constraint `mChainLength` stack & heap buffer overflows (overflows `old_rots[4]` and `positions[4]` even at `mChainLength == 4`) |
| C1.5 | Critical | `llimage` / `llrender` | `LLPngWrapper::readPng` `U16` width truncation heap overflow; `LLImageTGA` RLE output heap overflows (up to 508 B past end); `LLFontFreetype` unclamped atlas write overflow |
| C1.6 | Critical | `lltexturecache` | `LLTextureCache::writeComplete` omits `abortRequest`, freeing `mFormattedImage` while `TextureCache` thread still `memcpy`s raw `mWriteData` (Use-After-Free) |
| C2.1–C2.2 | Critical | `llimage` / `llcommon` | Process-wide non-`thread_local` `LLImageJPEG::sSetjmpBuffer` across 8 decode threads (cross-thread `longjmp` stack corruption); non-atomic `LLSD::Impl::mUseCount` COW race across WebSocket/WorkQueue threads |
| C3.1–C3.2 | High (Visual) | Spatial / Avatars | `LLSpatialGroup::expandExtents` computes negative half-extents (`min - max`), prematurely culling Animesh; `LLViewerJointAttachment::addObject` kills live attachments when `AttachItemID` is null |
| C5.1–C5.5 | High (Visual) | Reflections / Shaders | `reflectionProbeF.glsl` OOB writes/reads past `probeIndex[REF_SAMPLE_COUNT]`; `LLReflectionMapManager` starves all 255 cubemap slots at levels 1 & 2; unguarded `NaN` sources permanently poison `exposureMap` (solid black viewport) |
| C1.7–C1.11 | High | Mirrors / Pipeline / Linux | `LLHeroProbeManager::update` mid-loop `vector::erase` UB; `LLReflectionMap::mGroup` UAF; `LLPipeline::renderDebug` blip UAF; `updateMovedList` vector reallocation invalidation; `LLPluginSharedMemory::map` checks `mmap == NULL` instead of `MAP_FAILED` (`SIGSEGV`) |

---

## Section 1 — CPU, GPU & I/O Bottlenecks

### 1.1 Low-Level OpenGL, Shadow Proxy & Shader Submission

#### B1.1 — 33 Synchronous `glGet*` Queries, String Uniform Lookups, and UBO Reallocations Per Shadowed Lamp
- **Files & Lines:** `indra/newview/llproxygl.h:18-45` (`llproxy::GLState`), `indra/newview/llproxypass.h:72-95, 148-176, 207-217, 281-327` (`ScopedState`, `Device::draw`, `Pass::bind`, `Pass::reset`, `Pass::publish`), called from `indra/newview/llprojectorshadows.cpp:1141, 1152, 1219` inside `LLPipeline::renderDeferredLighting` (`indra/newview/pipeline.cpp:11087-11145`).
- **Execution Path & Frequency:** Every frame, per shadowed spotlight/projector and shadowed point light during `renderDeferredLighting`.
- **Mechanism & Impact:**
  - `Pass::reset(program)` calls `glGetUniformLocation(program, "proxyFar")` by string on every shadowed lamp, even when zero avatars are in range.
  - Whenever any avatar overlaps a lamp's reach (`publish()`), constructing `ScopedState` + `GLState` + `Pass::bind()` issues **33 synchronous GL state queries** (`glGetIntegerv`, `glGetIntegeri_v`, `glGetInteger64i_v`, `glGetBooleanv`, `glGetDoublev`, `glIsEnabled`, `glIsEnabledi`), calls `glGetUniformLocation` for `"proxyBounds[0]"` and `"proxyFar"`, and calls `glNamedBufferData(buffers[2], sizeof(settings), settings, GL_STREAM_DRAW)` on **every face draw** (up to 6 buffer reallocations per point light).
  - With 12–24 shadowed lamps in a crowded room, this executes **400–800 synchronous driver state round-trips** and **24–144 UBO reallocations** per frame mid-lighting pass.

#### B1.2 — 10 Shader `glUseProgram` Binds Per Local Shadow Tile Render
- **Files & Lines:** `indra/newview/lllocalshadows.cpp:100-119` (`LLLocalShadowGL::setTileOrigin`).
- **Execution Path & Frequency:** Once per local shadow tile rendered.
- **Mechanism & Impact:** Unconditionally iterates 5 alpha-shadow programs × `{base, mRiggedVariant}` (10 programs), calling `variant->bind()` (`glUseProgram`) and `uniform2f(SHADOW_TILE_ORIGIN, x, y)` even when the tile contains only opaque casters and binds none of those shaders.

#### B1.3 — NVIDIA Background `LLImageGLThread` Serialized by Blocking `glClientWaitSync` Per Texture
- **Files & Lines:** `indra/llrender/llimagegl.cpp:1848-1865` (`LLImageGL::syncUploadedTexture`), `indra/llrender/llimagegl.cpp:2888-2899` (`LLImageGLThread::run`).
- **Execution Path & Frequency:** Every background texture upload on NVIDIA GPUs (`gGLManager.mIsNVIDIA`).
- **Mechanism & Impact:** Immediately after uploading one texture on the shared worker GL context, the worker calls `glFenceSync` + `glFlush()` + `glClientWaitSync(sync, 0, GL_TIMEOUT_IGNORED)`. While the main thread submits heavy frame rendering, `glClientWaitSync` stalls the upload thread for an entire GPU queue drain **per texture** (~1–2 textures per frame interval) instead of pipelining uploads and syncing before main-thread bind.

#### B1.4 — Per-Scanline `glTexSubImage2D` Storm in `sub_image_lines`
- **Files & Lines:** `indra/llrender/llimagegl.cpp:1139-1190` (`sub_image_lines`), called from `LLImageGL::setSubImage` (`1298`) and `LLImageGL::setManualImage` (`1574`).
- **Execution Path & Frequency:** Every main-thread uncompressed texture creation or sub-rect update on non-Intel GPUs (`!gGLManager.mIsIntel`), including every newly rasterized font glyph (`indra/llrender/llfontfreetype.cpp:698`), media/CEF frames, and dynamic UI textures.
- **Mechanism & Impact:** Only batches scanlines when `width == data_width && height % 32 == 0`. Any partial-width sub-rect (every font glyph) or non-multiple-of-32 height (e.g. `1080 % 32 == 24` on 1080p media) falls into `else` and executes **one `glTexSubImage2D(..., height = 1)` driver call per scanline** (up to 1,080 GL calls per frame).

#### B1.5 — 64 KB VBO Upload Chunking, 0-Frame Pool Reuse, and Unfenced Immutable MDI Ring Wraparound
- **Files & Lines:** `indra/llrender/llvertexbuffer.cpp:465-565` (`LLDefaultVBOPool::allocate`, `free`), `1197-1254` (`multiDrawElementsIndirect`), `1692-1719` (`flush_vbo`).
- **Execution Path & Frequency:** Every VBO/IBO upload and GL 4.6 Multi-Draw Indirect batch submission.
- **Mechanism & Impact:**
  1. `flush_vbo` splits `glNamedBufferSubData` into 65,536-byte chunks (32 GL calls for a 2 MB VBO), preventing the driver from renaming/orphaning the backing buffer on full-buffer updates.
  2. `LLDefaultVBOPool` hands freed VBOs back out in the same frame they were freed with zero frame-age delay and without `glInvalidateBufferData` / orphaning, forcing driver ghost-copying or stalls while earlier draws still reference that `GLuint`.
  3. `multiDrawElementsIndirect` allocates a 2 MiB immutable `glNamedBufferStorage(..., GL_DYNAMIC_STORAGE_BIT)` ring (`sIndirectBuffer`) and resets `sIndirectOffset = 0` on wraparound without fence synchronization, overwriting offset `0` via `glNamedBufferSubData` while prior frames' or earlier passes' indirect draws still read from it.

#### B1.6 — Wasted Full-Fragment SSR Raymarch on Every Non-PBR Alpha Pixel & `uniform` `POISSON3D_SAMPLES[128]`
- **Files & Lines:** `indra/newview/app_settings/shaders/class2/deferred/alphaF.glsl:272`, `indra/newview/app_settings/shaders/class3/deferred/reflectionProbeF.glsl:842-878` (`sampleReflectionProbesLegacy`), `indra/newview/app_settings/shaders/class3/deferred/screenSpaceReflUtil.glsl:186-315`.
- **Execution Path & Frequency:** Every forward-lit non-PBR transparent fragment (`gDeferredAlphaProgram`) and every SSR-linked shader when SSR is enabled.
- **Mechanism & Impact:**
  1. `alphaF.glsl:272` calls `sampleReflectionProbesLegacy(..., glossiness = 0.0, envIntensity = 0.0, transparent = true)` solely for ambient irradiance, but `sampleReflectionProbesLegacy` lacks a `glossiness` guard and passes hardcoded `glossiness = 1` into `tapScreenSpaceReflection`, raymarching `sceneDepth` per transparent pixel only to multiply `ssr.a *= 0.0` and discard it.
  2. `POISSON3D_SAMPLES[128]` is declared `uniform vec3` instead of `const vec3`, consuming 512 uniform floats (2 KiB default-block uniform storage) in every SSR-linked program and preventing dead-stripping under `TRANSPARENT_SURFACE`.

#### B1.7 — Per-Flush `XXH64` Vertex Hashing & Cache Churn in `LLRender::bufferfromCache`
- **Files & Lines:** `indra/llrender/llrender.cpp:1668, 1733-1806` (`LLRender::flush`, `LLRender::bufferfromCache`).
- **Execution Path & Frequency:** Hundreds to thousands of times per frame on 2D UI quads, lines, and uncached text.
- **Mechanism & Impact:** Hashes raw CPU vertex/UV/color bytes with `XXH64` + `std::unordered_map` lookup + `steady_clock::now()` on every immediate flush. Animated UI elements (scrollbars, hover fades, cursors, nametags) miss `sVBCache` every frame, paying hash + map insertion + VBO allocation every frame until the 1-second sweep evicts them.

---

### 1.2 Crowded-Scene Avatars (60+ Avatars), Skeleton/Animation & Particles

#### B2.1 — 100% of Particles Drawn Twice on the GPU Every Frame (Including Zero-Glow Particles)
- **Files & Lines:** `indra/newview/llvopartgroup.h:47-55`, `indra/newview/llvopartgroup.cpp:649-656, 843-853` (`LLVOPartGroup::getGeometry`, `LLParticlePartition::getGeometry`), `indra/newview/lldrawpoolalpha.cpp:1318-1342` (`LLDrawPoolAlpha::renderAlpha`).
- **Execution Path & Frequency:** Every frame for every visible particle group.
- **Mechanism & Impact:** `LLVOPartGroup::VERTEX_DATA_MASK` always includes `MAP_EMISSIVE`. With `if (pglow.mV[3] || part.mGlow.mV[3])` commented out, `cur_glow.get() != start_glow` is unconditionally `true`, and `renderAlpha` pushes every `LLDrawInfo` whose VBO has `TYPE_EMISSIVE` into `emissives` without checking `params.mHasGlow`. Every smoke, fog, dust, and non-glowing particle is rendered a second full time through `gDeferredEmissiveProgram`.

#### B2.2 — Unchanged `LLJoint::setRotation` / `setScale` Dirty All ~210+ Bones Every Frame + `LLPoseBlender` Heap Churn
- **Files & Lines:** `indra/llcharacter/lljoint.cpp:800-810, 868-888` (`setRotation`, `setScale`), `indra/llcharacter/llpose.cpp:399-403, 477-531` (`blendJointStates`, `addMotion`, `blendAndApply`).
- **Execution Path & Frequency:** Every frame per visible non-impostor avatar.
- **Mechanism & Impact:**
  1. Unlike `setPosition`, `setRotation` (equality check commented out) and `setScale` unconditionally call `touch()`. Because `blendJointStates` calls `setPosition`, `setScale`, and `setRotation` on every active joint every frame, all ~210+ skeleton bones, collision volumes, and attachments on 60 standing avatars (~12,600+ joints/frame) are dirtied and have their world matrices recomputed every frame even when static.
  2. `LLPoseBlender::addMotion` performs 2 `std::map` RB-tree lookups per joint state (~12,000/frame) plus a linear `std::find` over `std::list mActiveBlenders` and `push_front` (heap alloc), which `blendAndApply` immediately destroys via `mActiveBlenders.clear()` (**150k–300k heap allocs/sec** at 60 fps).

#### B2.3 — Up to 240 Wasted Terrain Raycasts & 120 IK Solves Per Frame on Standing Avatars
- **Files & Lines:** `indra/llcharacter/llkeyframestandmotion.cpp:72, 185-290` (`LLKeyframeStandMotion::onUpdate`), `indra/newview/llvoavatar.cpp:5227-5313` (`LLVOAvatar::updateFootstepSounds`).
- **Execution Path & Frequency:** Every frame per visible non-impostor avatar.
- **Mechanism & Impact:**
  1. `LLKeyframeStandMotion` initializes `mTrackAnkles = true` and sets it `true` in all three `if / else if` branches, missing `else { mTrackAnkles = false; }`. Every default-standing avatar runs 2 `getGround` (`resolveHeightAgent`) raycasts and 2 `LLJointSolverRP3::solve()` IK solves (including `LLMatrix4::invert()`) every frame indefinitely.
  2. `LLVOAvatar::updateFootstepSounds` computes foot world positions (forcing early parent-chain matrix updates) and runs 2 `resolveHeightAgent` calls **before** checking `isAnyAnimationSignaled(AGENT_FOOTSTEP_ANIMS, ...)` (`line 5268`) or `PlayModeUISndFootsteps` (`line 5293`), discarding 120 height queries/frame across 60 non-walking avatars.

#### B2.4 — `LLPhysicsMotion` Zero-LOD Bug, Post-Substep Distance Check & Animesh Execution
- **Files & Lines:** `indra/newview/llphysicsmotion.cpp:453-457, 489-517, 545-549, 677-715` (`LLPhysicsMotionController`, `LLPhysicsMotion::onUpdate`).
- **Execution Path & Frequency:** Every frame on all 6 physics controllers × every `LLVOAvatar` and `LLControlAvatar` (360+ controllers/frame).
- **Mechanism & Impact:**
  1. When `LLVOAvatar::sPhysicsLODFactor == 0`, `onUpdate` returns **`true`**, causing `LLPhysicsMotionController::onUpdate` (`line 513`) to call `mCharacter->updateVisualParams()` across all ~220 visual params on **every avatar every frame** when physics is disabled.
  2. At non-zero LOD, all 6 spring-damper substeps, 2 RTTI `dynamic_cast`s (`LLDriverParam*`, `LLVOAvatarSelf*`), `sqrtf(getPixelArea())`, and `setParamValue` execute **before** checking `if (pixel_area > area_for_this_setting || is_self)` (`line 703`). `LLPhysicsMotionController` is also started on Animesh (`LLControlAvatar`), which never renders system `LLPolyMesh`es.

#### B2.5 — 45% Dead Binormal Math in `LLPolyMorphTarget::apply` & Hidden-Head Blink Morphs
- **Files & Lines:** `indra/llappearance/llpolymorph.cpp:578-639, 682-709` (`LLPolyMorphTarget::apply`, `applyMask`), `indra/llcharacter/llheadrotmotion.cpp:504-531` (`LLEyeMotion::onUpdate`).
- **Mechanism & Impact:** `LLPolyMesh::getBinormals()` has zero callers anywhere in the repository, yet `apply` executes two 3D cross products (`setCross3`) and `normalize3fast()` on binormals for every morphed vertex (~45% of its SIMD math). `LLEyeMotion::onUpdate` also morphs `"Blink_Left"`/`"Blink_Right"` and walks all ~220 `mVisualParamIndexMap` entries on system heads completely hidden by BOM/alpha masks under mesh heads.

#### B2.6 — Per-Frame `mAnimationData` Map Alloc/Free Churn, RB-Tree Keyframe Curves & Crowded-Room `idleUpdate` Overhead
- **Files & Lines:** `indra/llcharacter/llkeyframemotion.cpp:150-385, 770-782`, `indra/llcharacter/llhandmotion.cpp:133, 211-212`, `indra/llcharacter/llcharacter.cpp:270-289`, `indra/newview/llvoavatar.cpp:3353-3368, 11514, 12181-12236`, `indra/llappearance/llavatarappearance.cpp:472-562`, `indra/llappearance/lltexlayerparams.cpp:163`.
- **Mechanism & Impact:**
  1. `LLKeyframeMotion::applyKeyframes` inserts `"Hand Pose"` and `"Hand Pose Priority"` into `std::map<std::string, void*> mAnimationData` and `LLHandMotion::onUpdate` erases both nodes every frame (7,200 heap allocs + frees/sec across 60 avatars, with by-value `std::string` keys). Immutable animation curves use `std::map<F32, Key>` (~50,000+ scattered RB-tree comparisons/frame across 60 dancing avatars; dead `if (right == mKeys.end())` loop-interpolation branches at lines 173, 255, 342).
  2. `LLVOAvatar::idleUpdate` queries `LLVoiceClient::getVoiceEnabled` and runs `idleCalcNameTagPosition` every frame even for off-screen/impostored/Animesh avatars or `RENDER_NAME_NEVER`.
  3. `applyParsedAppearanceMessage` calls `cullAvatarsByPixelArea()` (`O(N log N)` sort + 2× `O(N)` scans) per incoming `AvatarAppearance` packet (`O(N^2)` on room entry).
  4. `computeBodySize()` copies an 18-entry `std::map<std::string, LLVector3>` on every animation state change solely for `LL_DEBUGS("AvatarBodySize")`.
  5. `LLTexLayerParamAlpha::sInstances` is a global `std::list` (~5,000+ nodes for 60 avatars) torn down via `sInstances.remove(this)` (`O(N^2)` — ~25M list node visits on teleport/shutdown).

#### B2.7 — Camera-Distance Particle Group Thrashing & 0-Slack Particle VBO Reallocations
- **Files & Lines:** `indra/newview/llviewerpartsim.cpp:74-79, 421-435, 649-680, 829`, `indra/newview/llvopartgroup.cpp:290, 385, 700-716, 806`, `indra/newview/llviewerpartsource.cpp:136-139, 166-175`.
- **Mechanism & Impact:** `calc_desired_size` scales `LLViewerPartGroup` bounds by camera distance, so camera movement evicts and re-inserts thousands of particles via linear scans in `put()` and spawns/kills `LLVOPartGroup` octree objects while moving (impacting the 20 fps moving floor). `LLParticlePartition::rebuildGeom` calls `clearDrawMap()` twice per rebuild, allocates 1 full `LLFace` (~300+ B) per 4-vertex particle, and reallocates VBOs with exact `vertex_count` (0 growth slack). `LLViewerPartSourceScript::update` performs unthrottled per-frame `gObjectList.findObject` hash lookups for out-of-range owners/targets.

---

### 1.3 Scene Pipeline, Spatial Culling & Geometry Rebuilds

#### B3.1 — `ALPHA_DIRTY` View-Angle Re-Sort Rebuilds All 16 VBO Buckets (Including Static Opaque Geometry)
- **Files & Lines:** `indra/newview/llspatialpartition.cpp:686-716` (`LLSpatialPartition::calcDistance`), `indra/newview/llvovolume.cpp:6188-6740` (`LLVolumeGeometryManager::rebuildGeom`).
- **Execution Path & Frequency:** Whenever camera view angle shifts >37° (`0.64f`) around any visible spatial group containing `PASS_ALPHA`.
- **Mechanism & Impact:** `rebuildGeom` does not distinguish `ALPHA_DIRTY` from `GEOM_DIRTY`: it clears all of `group->mDrawMap`, nulls `mVertexBuffer` on every face in the group, reallocates all 16 `{Simple, Fullbright, Alpha, Bump, Norm, Spec, NormSpec, PBR} × {static, rigged}` VBOs, and CPU-transforms 100% of the static opaque geometry in that spatial group just to re-sort `mAlphaFaces`.

#### B3.2 — Non-Const `group->mDrawMap[type]` During Rendering Poisons `PASS_ALPHA` Presence & 16× Empty Hash-Map Churn
- **Files & Lines:** `indra/newview/lldrawpool.cpp:357, 372`, `indra/newview/lldrawpoolbump.cpp:400`, `indra/newview/lldrawpoolalpha.cpp:699, 1081`, `indra/newview/llspatialpartition.cpp:686`, `indra/newview/llvovolume.cpp:6711-6726, 7025, 7608-7613`.
- **Mechanism & Impact:** Draw loops index `group->mDrawMap[type]` (`operator[]`) instead of `find(type)`, inserting empty vectors for absent pass types. Because `calcDistance` checks `mDrawMap.find(PASS_ALPHA) != mDrawMap.end()` rather than `!it->second.empty()`, any touched opaque group is permanently treated as an alpha group subject to per-frame `calcAlphaDepth` and `ALPHA_DIRTY` full VBO rebuilds. `rebuildGeom` also invokes `genDrawInfo` 16 times unconditionally, inserting 16 persistent inner hash tables into `group->mBufferMap` even when `face_count == 0`.

#### B3.3 — Main-Thread Deep Geometry Copy in `notifyMeshLoaded` & Throwaway Cubes in `LLVolume`
- **Files & Lines:** `indra/newview/llmeshrepository.cpp:2678, 5283-5288` (`notifyMeshLoaded`), `indra/llmath/llvolume.cpp:2135-2141, 2772, 5055-5162` (`LLVolume::LLVolume`, `copyVolumeFaces`, `LLVolumeFace::operator=`).
- **Execution Path & Frequency:** Every streamed mesh LOD delivered to the main thread.
- **Mechanism & Impact:** `notifyMeshLoaded` deep-copies every `LLVolumeFace`'s aligned vertex/normal/UV/tangent/weight/index buffers on the main thread from a worker-built `LLVolume` that is destroyed immediately afterward, instead of moving/swapping `mVolumeFaces`. `LLVolume::LLVolume` also generates a throwaway 6-face procedural cube twice per mesh LOD.

#### B3.4 — Raycast Per-Node Heap Churn, Inner-Loop Bridge Matrix Inversions & Missing Grass BBox Early-Out
- **Files & Lines:** `indra/newview/llspatialpartition.cpp:3835-3945` (`LLOctreeIntersect::check`, `visit`), `indra/newview/llvograss.cpp:798-935` (`LLVOGrass::lineSegmentIntersect`).
- **Execution Path & Frequency:** Every mouse hover/pick raycast, camera collision, and every frame in mouselook with DoF enabled (`pipeline.cpp:9907`).
- **Mechanism & Impact:** `LLOctreeIntersect` heap-allocates and destroys 2 `ndDrawableOctreeListener` objects per visited octree node and inverts `bridge->getDrawable()->getRenderMatrix()` inside the per-child loop instead of once per bridge. `LLVOGrass::lineSegmentIntersect` omits `lineSegmentBoundingBox`, running 128 triangle intersections and 64 terrain height lookups per grass clump in any ray-hit node.

#### B3.5 — Frame-Loop Container Churn, Duplicate Work & `O(N)` / `O(N^2)` Scans in Pipeline & Reflections
- **Locations & Impacts:**
  - **Double alpha `updateDistance` & per-group `transformCamera`:** `LLPipeline::postSort` (`indra/newview/pipeline.cpp:4049-4061`) repeats `bridge->transformCamera(camera)` and `group->updateDistance(...)` on all visible alpha groups already updated by `markNotCulled` (`pipeline.cpp:2847`).
  - **Per-frame heap allocations:** `LLPipeline::calcNearbyLights` (`pipeline.cpp:6407-6575`, full-world `mLights` scan into temporary `std::set<Light>` trees), `renderDeferredLighting` (`pipeline.cpp:10955-11027`, 5 temporary `std::list`s + unreserved `clustered_point_lights`), `pushRenderTypeMask` (`pipeline.cpp:14229-14234`, heap-allocating 82-byte `std::string`s 10–30+ times/frame), `postSort` (`pipeline.cpp:4091, 4120`, per-frame `std::map<LLVOAvatar*, F32>`), `forAllVisibleDrawables` (`pipeline.cpp:2506-2532`, per-frame `std::set<LLVOVolume*>`), `LLOcclusionCullingGroup::sPendingQueries` (`llvieweroctree.cpp:793`, global `std::set<U32>`), `gen_terrain_tangents` (`llvosurfacepatch.cpp:1001-1042`, 5 allocs/frees per terrain rebuild, plus accumulating into unzeroed `tangentsp`), and dead `std::set<LLViewerFetchedTexture*>` in `rebuildGeom` (`llvovolume.cpp:6228, 6391-6463`, passed to no-op `pool->dirtyTextures`).
  - **`O(N)` face reference scan & double occlusion pass:** `LLFacePool::addFaceReference` (`lldrawpool.cpp:556-575`) linearly scans `mReferences` despite `LLFace::mReferenceIndex` tracking exact slots in `O(1)`; `LLViewerOctreePartition::processOcclusion` (`llvieweroctree.cpp:1419, 1455`) traverses `check_occlusion` twice in one call.
  - **`O(N^2)` probe debug freeze:** `renderReflectionProbe` (`llreflectionmapmanager.cpp:1398, 1518-1535`) takes three `std::map`s **by value**, deep-copying 3 full RB-trees per probe (6–12 million heap allocs/frame when `RENDER_DEBUG_PROBES` is on).

---

### 1.4 UI, Font Rendering & Large Inventories

#### B4.1 — `LLFontGL::render` Flushes Glyph Batches Every 1 Character (`last_char != wch`)
- **Files & Lines:** `indra/llrender/llfontgl.cpp:332-355` (`LLFontGL::render`).
- **Execution Path & Frequency:** Every dynamic UI/HUD/hovertip/console text render and every `LLFontVertexBuffer::genBuffers()` build.
- **Mechanism & Impact:** `if (next_bitmap_entry != bitmap_entry || last_char != wch)` breaks the 30-glyph (`GLYPH_BATCH_SIZE`) batch on every non-identical consecutive character (~97% of text), issuing `gGL.begin/vertexBatchPreTransformed/end` and `gGL.getTexUnit(0)->bind(font_image)` for 1 glyph (6 vertices) at a time.

#### B4.2 — `LLFontVertexBuffer` Invalidates 100% of Text VBOs Every Frame While Scrolling or Dragging Floaters
- **Files & Lines:** `indra/llrender/llfontvertexbuffer.cpp:133-210` (`LLFontVertexBuffer::render`, `genBuffers`, `renderBuffers`).
- **Execution Path & Frequency:** Every visible `LLFolderViewItem`, `LLScrollListText`, `LLButton`, `LLLineEditor`, and `LLTextBox` on every `draw()`.
- **Mechanism & Impact:** `genBuffers()` bakes `LLFontGL::sCurOrigin` into absolute screen-space vertex positions and checks `mLastOrigin != LLFontGL::sCurOrigin` (`line 149`). Any scroll or floater drag shifts `sCurOrigin` every frame, causing 100% VBO cache misses and full glyph relayout/reallocation every frame instead of storing local-origin vertices and applying `sCurOrigin` via matrix translation.

#### B4.3 — `LLConsole::update()` Deep-Copies Every Active Chat Paragraph Every Frame
- **Files & Lines:** `indra/llui/llconsole.cpp:414-482, 986-1007` (`LLConsole::draw`, `LLConsole::update`).
- **Execution Path & Frequency:** Every frame (even when the console is hidden).
- **Mechanism & Impact:** Allocates a fresh `paragraph_t temp_para` and `std::map<LLUUID, U32> session_map` every frame, deep-copying every non-expired `Paragraph` (`LLWString`s, `mUrlLabels` map, nested `std::list<Line>` / `LineColorSegment`), swapping, and freeing all old nodes even when nothing changed. `LLConsole::draw()` also bypasses `LLFontVertexBuffer`, laying out every visible line from scratch each frame.

#### B4.4 — `LLInventoryFilter::check()` Unconditional Creator-Name Allocation + 5× Hash Lookups Per Item
- **Files & Lines:** `indra/newview/llinventoryfilter.cpp:104-193, 609-619` (`LLInventoryFilter::check`), `indra/newview/llinventorybridge.cpp:309-312`.
- **Execution Path & Frequency:** Every frame during inventory filtering across 100,000–300,000 items.
- **Mechanism & Impact:**
  - Line 115 unconditionally calls `std::string desc = listener->getSearchableCreatorName();` (inventory lookup + avatar name cache lookup + UTF-8 uppercase + heap `std::string`) even when `mFilterSubString` is empty, immediately before `switch (mSearchType)` overwrites `desc = listener->getSearchableName()` (or calls `getSearchableCreatorName()` a second time in `SEARCHTYPE_CREATOR`).
  - Lines 154–189 perform up to 5 separate `gInventory.getObject(uuid)` / `getItem(uuid)` hash lookups for the same item even when Favorites/Thumbnails filters are inactive.
  - Line 614 (`check(const LLInventoryItem*)`) heap-allocates and destroys a full `new LLViewerInventoryItem(item)` solely to call `getPermissionMask()`.

#### B4.5 — Redundant `LLView::calcScreenRect` Parent Walks & Unculled Filtered `LLScrollListCtrl::drawItems`
- **Files & Lines:** `indra/llui/llview.cpp:1303-1348, 1595-1601`, `indra/llui/llscrolllistctrl.cpp:1765-1792`.
- **Mechanism & Impact:** `LLView::drawChildren()` calls `calcScreenRect()` (`2× localPointToScreen` chasing `mParentView` to the root) on every visible child every frame (`O(N × depth)`). When `LLScrollListCtrl::mIsFiltered` is true (e.g. filtered Radar/People list), `drawItems()` scans `0 .. mItemList.size() - 1` every frame without breaking after the visible page fills.

---

### 1.5 Threading, HTTP, World/Object List, Audio, Voice & Asset I/O

#### B5.1 — Windows `LL::ThreadPool` (`sleepy_robin`) 1,000 Hz/Thread Idle Spin-Polling & 1–15.6 ms Wakeup Latency
- **Files & Lines:** `indra/llcommon/threadpool.cpp:36-57, 137-140` (`sleepy_robin::suspend_until`, `notify`, `LL::ThreadPoolBase::run`).
- **Execution Path & Frequency:** Continuous on all Windows `LL::ThreadPool` worker threads (`General`, `ImageDecode`, etc., 8–16+ threads). (Compiled `#if LL_WINDOWS` only; Linux uses the default `boost::fibers` scheduler.)
- **Mechanism & Impact:** `suspend_until()` ignores its deadline and executes `Sleep(1)` while `notify()` is an empty no-op `{}`. Idle workers wake ~1,000 times/sec each (8,000–16,000 context switches/sec system-wide) and newly queued tasks incur 1–15.6 ms wakeup latency depending on the Windows timer quantum.

#### B5.2 — 5–15 Second Viewer Shutdown Freeze & Per-Frame Idle Wakeups in `LLQueuedThread`
- **Files & Lines:** `indra/llcommon/llqueuedthread.cpp:78-137, 159-186, 567-593` (`shutdown`, `updateQueue`, `run`).
- **Mechanism & Impact:** `shutdown()` only closes `mRequestQueue` before the `50 × 100 ms` (`5.0s`) wait loop if `mRequestQueue.size() == 0`. Because `updateQueue()` posts a `threadedUpdate()` lambda every frame (also waking idle `TextureCache`, `TextureFetch`, and `LLLFSThread` workers every frame), `size() > 0` frequently holds at shutdown; the worker drains that lambda in `<0.1 ms` and blocks in `pop()` for the full **5 seconds per thread** (up to **15s** total) until line 136 finally calls `mRequestQueue.close()`.

#### B5.3 — 2–15.6 ms Sleep Cap Throttling All HTTP Throughput in `HttpService::threadRun`
- **Files & Lines:** `indra/llcorehttp/_httpservice.cpp:271-295`, `indra/llcorehttp/_httplibcurl.cpp:475-535`, `indra/llcorehttp/_httpinternal.h:162`.
- **Mechanism & Impact:** Because `EventQueueGet` keeps `active_requests > 0` permanently while logged in, `HttpService` never enters `REQUEST_SLEEP` and instead calls `ms_sleep(2)` (`2–15.6 ms` on Windows) after every `curl_multi_perform()` instead of `curl_multi_poll` + `curl_multi_wakeup`, capping high-bandwidth asset download throughput and polling at 500 Hz when idle.

#### B5.4 — Duplicate Per-Frame UDP Retransmit/Timeout Scans & Per-Packet Heap Churn
- **Files & Lines:** `indra/newview/llappviewer.cpp:6851-6860` (`idleNetwork`), `indra/llmessage/message.cpp:790-804` (`processAcks`), `indra/llmessage/lltemplatemessagereader.cpp:624-750` (`decodeData`).
- **Mechanism & Impact:** `idleNetwork()` calls `processAcks()` (which runs `gXferManager->retransmitUnackedPackets()` and `gAssetStorage->checkForTimeouts()`) and immediately invokes both functions a second time every frame. `decodeData` heap-allocates and frees a fresh `LLMsgData`, `std::map`, `LLMsgVarData[]`, and per-field `new U8[size]` buffers for every inbound UDP packet.

#### B5.5 — `O(N^2)` Map-Object Removal on Region Disconnect, `cleanDeadObjects` Rescan from 0 & `sRegionCacheCleanup` Collisions
- **Files & Lines:** `indra/newview/llviewerobjectlist.h:324-331` (`removeFromMap`), `indra/newview/llviewerobjectlist.cpp:1596-1599, 1686-1696, 1734-1823`, `indra/newview/llworld.cpp:747-750`, `indra/newview/llviewerregion.cpp:866-870`.
- **Mechanism & Impact:**
  1. `removeFromMap` runs `std::find` + `vector::erase` on unsorted `mMapObjects` for every object on region disconnect (`O(N^2)`, ~`10^8` comparisons for 15k prims).
  2. `cleanDeadObjects()` time-slices to 10 ms but restarts from `mObjects.begin()` on every frame, re-scanning tens of thousands of live objects before reaching remaining dead entries.
  3. `LLViewerRegion::sRegionCacheCleanup` is keyed only by region-local `U32 local_id`; multi-region teleports collide on `local_id`, synchronously freeing colliding `LLVOCacheEntry` records on the main thread.

#### B5.6 — 5-Second Main-Thread Audio Device Enumeration Stalls, Synchronous `.dsf` Reads & 90/Sec Idle WebRTC Coroutines
- **Files & Lines:** `indra/llaudio/llaudioengine_soloud.cpp:207-269, 447-456, 826`, `indra/llaudio/llaudioengine.cpp:1007-1026, 1929-2010`, `indra/newview/llvoicewebrtc.cpp:2696-2720, 3145-3148`.
- **Mechanism & Impact:**
  1. `LLAudioEngine_SoLoud::idle()` calls `getDevices()` (`ma_context_get_devices` under `gAudioDeviceMutex`) synchronously on the main thread every 5.0 seconds (5–50+ ms WASAPI stalls, or up to 1,000 ms if WebRTC holds the mutex).
  2. `LLAudioData::LLAudioData` / `load()` perform synchronous main-thread `fileExists` and WAV disk reads (and lines 1986–2005 duplicate the `!fileExists` + `preloadSound` block twice back-to-back).
  3. `LLVoiceWebRTCConnection::processIceUpdates()` unconditionally launches a new `LLCoros` fiber every 100 ms per active connection (up to 90 fiber stack allocs/sec across 9 spatial voice connections) before `processIceUpdatesCoro` checks `if (!mIceCandidates.empty() || mIceCompleted)`.

#### B5.7 — Asset Cache & Streaming I/O Amplification, Syscall Storms & Main-Thread Stalls
- **Files & Lines:**
  - `indra/newview/lltexturecache.cpp:515-541, 655-704, 836-847`, `indra/newview/lltexturefetch.cpp:1303-1335, 1908-1968`, `indra/newview/lltexturestore.h:367-379`
  - `indra/llfilesystem/llfilesystem.cpp:47-67, 118-286`, `indra/newview/llmeshrepository.cpp:1049-1055, 1757-1780, 2321-2350, 3933-4165, 5032-5176`
  - `indra/newview/llviewertexture.cpp:508-515`, `indra/newview/llvocache.cpp:1569-2046`
- **Mechanism & Impact:**
  1. **Progressive cached texture reads & `put()` zero-fill:** While whole-entry read + CRC32 in `LLTextureCache::readTexture` is intentional for `LLTextureStore` integrity, `LLTextureFetchWorker` still requests 4 progressive slices on an already-cached full texture, causing 4× full-entry disk reads + 4× CRC32 + repeated `appendData` prefix copies (~8 MB read / ~12 MB heap copies for one cached 2 MB texture). In `LLTextureStoreOn::put` (`lltexturestore.h:369`), `mBuffer.assign(steps * STEP, 0)` zero-fills the entire multi-MB buffer before `memcpy` overwrites `[0, picture_bytes + length)` instead of zeroing only the `< 4096`-byte tail padding. Progressive HTTP `WAIT_HTTP_REQ` similarly reallocates and copies the growing prefix on every range chunk.
  2. **`LLFileSystem` syscall storm & `LLMeshRepoThread` stalls:** `LLFileSystem` holds no open `FILE*`; `write_preamble` executes 3 separate `fopen`/`fseek`/`fwrite(4)`/`fclose` cycles, and `LLMeshHeaderHandler::processData` executes 5 `fopen`/`fclose` cycles plus a synchronous multi-MB `new U8[remaining]` zero-fill on the single `LLMeshRepoThread` (which also runs synchronous disk reads in `fetchMeshLOD`/`fetchMeshSkinInfo`). Each mesh LOD traverses a 6-stage copy chain (`BufferArray` -> `new U8[]` -> `unzip_llsd` `realloc`s -> `LLSD` binary -> `LLVolumeFace` -> `MikktData` unwelded expansion -> main-thread `copyVolumeFaces`).
  3. **Main-thread I/O, unsliced texture scans & 4-mutex contention:** `LLTextureCache::readFromFastCache` and `LLVOCache::readFromCache`/`writeToCache` run blocking disk I/O on the main thread; `LLVOCache::writeGenericExtrasToCache` ignores its `bool dirty_cache` parameter and rewrites XML extras synchronously on every region disconnect. `LLViewerTexture::updateClass` (`llviewertexture.cpp:508-515`) scans all 5,000–15,000 textures unsliced on the `low_mem` rising edge. `LLMeshRepository::notifyLoadedMeshes` trylocks all 4 mesh mutexes simultaneously across `O(P)` score scans and `partial_sort`, blocking workers or punting delivery on contention.

---

## Section 2 — System RAM & GPU VRAM Waste

### 2.1 GPU VRAM Waste & Budget Accounting Defects

#### M1.1 — 202.6 MiB of `2576×2576` Sun Shadow Buffers on `mAuxillaryRT` and `mHeroProbeRT` (101.3 MiB Never Used)
- **Files & Lines:** `indra/newview/pipeline.cpp:976-988, 1168-1185, 12838` (`allocateScreenBufferInternal`, `allocateShadowBuffer`, `generateSunCascadesStable`).
- **Quantified Waste:** During `gCubeSnapshot`, `allocateShadowBuffer` enforces `base_dim = llmax(sqrt(resX * resY), 2560u)` (`2576×2576` `GL_DEPTH_COMPONENT24` = 25.33 MiB/cascade) on all 4 `mRT->shadow[0..3]` targets for both `mAuxillaryRT` (101.3 MiB) and `mHeroProbeRT` (101.3 MiB) = **202.6 MiB total**. Because `generateSunCascadesStable` (`line 12838`) sets `cascade_count = gCubeSnapshot ? 2u : 4u`, `shadow[2]` and `shadow[3]` on both targets (**101.3 MiB**) are never rendered or sampled; and `mAuxillaryRT` renders a `512×512` face downsampled to `128×128` using `2576×2576` cascades 0–1 (~45 MiB extra VRAM + 6–24× shadow fill cost).

#### M1.2 — 44 MB VRAM Leaked Permanently After Closing Appearance Editor
- **Files & Lines:** `indra/newview/llvoavatarself.cpp:2553-2648`, `indra/llappearance/lltexlayer.cpp:445-452`, `indra/newview/llviewertexlayer.cpp:134-185`.
- **Quantified Waste:** Entering Appearance Editing allocates up to eleven `1024×1024` RGBA `LLViewerTexLayerSetBuffer` FBOs (**44 MB VRAM**), each polled every frame in `LLViewerDynamicTexture::sInstances`. `destroyComposite()` is only called in `~LLTexLayerSet()`, never in `onCustomizeEnd()`.

#### M1.3 — Orphaned VBOs in `LLSpatialGroup::mBufferMap`, Full-Group VBO Clones on Selection & Duplicate Tree VBOs
- **Files & Lines:** `indra/newview/llvovolume.cpp:6229, 7608-7613`, `indra/newview/llspatialpartition.cpp:506, 1574`, `indra/newview/llface.cpp:1369-1384`, `indra/llrender/llvertexbuffer.cpp:1086-1096`, `indra/newview/llvotree.cpp:579-915`.
- **Quantified Waste:**
  1. `LLSpatialGroup::mBufferMap` (read only by debug `renderXRay`) is not cleared by `rebuildGeom` or `removeObject`, pinning orphaned VBOs (up to 512 KB VRAM each) whenever dynamic attribute masks (`MAP_EMISSIVE`, `alpha_extra_mask`) change or groups empty.
  2. Selecting a PBR object in Build mode calls `mVertexBuffer->clone(*mVertexBufferGLTF)` per face, allocating the entire spatial group's shared VBO capacity (up to 512 KB × `N_faces`) per selected face.
  3. Every `LLVOTree` uploads an identical species-template `mReferenceBuffer` VBO to GL VRAM even though GL never draws it.

#### M1.4 — Leaked `mSMAABlendBuffer`, `mSMAASampleMap`, `sFreeQueries`, Unused Blur Depth Targets & Unused Hero Mip FBOs
- **Files & Lines:** `indra/newview/pipeline.cpp:1104-1117, 1384-1402, 1510-1563, 1711`, `indra/newview/llvieweroctree.cpp:795-828, 1265-1293`, `indra/newview/llreflectionmapmanager.cpp:302`, `indra/newview/llheroprobemanager.cpp:89-104, 477`.
- **Quantified Waste:**
  - `mSMAABlendBuffer` (**8.3 MB at 1080p / 33.2 MB at 4K**) is never released on switching `RenderFSAAType` or in `releaseScreenBuffers()` / `releaseGLBuffers()`; `mSMAASampleMap` is omitted from `releaseGLBuffers()`; `LLOcclusionCullingGroup::sFreeQueries` never calls `glDeleteQueries` on shutdown (and `doOcclusion` pops/pushes/re-pops an extra query when `!mOcclusionQuery[id]`).
  - `LLReflectionMapManager::mRenderTarget` and `LLHeroProbeManager::mRenderTarget` allocate unused `GL_DEPTH_COMPONENT24` attachments (**5–20 MiB**) for depth-off 2D Gaussian blurs.
  - `LLHeroProbeManager::mMipChain` allocates 54 FBOs across 9 mip levels at `1024×1024` while `generateRadiance` (`line 477`) only renders `mMipChain.size() / 4`.
  - `gPostScreenSpaceReflectionProgram` (`llviewershadermgr.cpp:3744-3752`) is compiled and linked on every shader load with zero `.bind()` callers.

#### M1.5 — VRAM Budget & Sparse-Page Accounting Defects + Unflushed GL Teardown Pools
- **Files & Lines:** `indra/llrender/llimagegl.cpp:1340-1406, 1553-1575, 2665-2805`, `indra/newview/llviewertexture.cpp:463-475`, `indra/newview/llproxypass.h:118-128`, `indra/newview/lldrawpoolwlsky.cpp:85-108`, `indra/newview/llshadowpages.h:83-111`, `indra/newview/llprojectorshadowpool.h:109`, `indra/llrender/llvertexbuffer.cpp:307-345, 1320-1340`, `indra/llrender/llrender.cpp:885-889`.
- **Quantified Impact:**
  1. `LLImageGL::setManualImage` calls `free_cur_tex_image()` + `alloc_tex_image(..., 1)` per call on `mTexName`: manual mipchains overwrite mip `0` with the `1×1` tail mip (counting a 16 MB texture as 4–16 bytes), cubemaps count 1/6th of actual VRAM, auto-generated mipmaps (+33%) are omitted, and `scaleDown` never updates `this->mTextureMemory` or lowers `GL_TEXTURE_MAX_LEVEL`.
  2. Raw GL textures in `llproxy::Device::init` (**14 MiB**: `512×512×8` MSAA D32F + `512×512×6` `R32UI`) and `upload_night_sky_texture` (**~4.5 MiB**) are untracked by `LLImageGLMemory`.
  3. `LLShadowPages::create` sets `budget = min(mVRAM << 19, 8 GiB)`: when `gGLManager.mVRAM == 0` (unknown on some Linux/Mesa drivers), `budget == 0` disables sparse paging and forces a **384 MiB dense fallback**. `llshadowpages::bytes` charges `24 B/texel` (4 planes) even when `directPages` only commits `12 B/texel` (2 planes), halving sparse slab capacity; and `atlasBytes()` reports `8 B/texel` instead of `24 B/texel` (3× underreport on dense atlases).
  4. `LLVertexBuffer::cleanupClass` and `LLImageGL::cleanupClass` leave 3 of 4 `sFreeList` buckets and `thread_local` name pools unflushed, and `LLRender::init` leaks its dummy core-profile VAO handle `ret` on main and worker contexts.

---

### 2.2 System RAM Duplication, Broken Eviction & Unbounded Caches

#### M2.1 — 250–500 MB Permanent 1:1 CPU Mirror of Every `LLVertexBuffer`
- **Files & Lines:** `indra/llrender/llvertexbuffer.cpp:505, 1690-1719, 2150-2295` (`LLDefaultVBOPool::allocate`, `flush_vbo`, `set*Data`).
- **Quantified Waste:** `LLDefaultVBOPool::allocate` unconditionally allocates a 16-byte-aligned CPU buffer (`ll_aligned_malloc_16(size)`) matching 100% of every GPU VBO and IBO for its entire lifetime plus the 5-second pool reserve, even though `setPositionData`/`setIndexData`/etc. upload directly from caller memory via `glNamedBufferSubData` and never read or write `mMappedData`/`mMappedIndexData` (**250–500 MB RAM**).

#### M2.2 — Broken `destroySavedRawImage()` Timestamp Comparison & Permanent `F32_MAX` Retention of PBR/Sculpt Raw Buffers
- **Files & Lines:** `indra/newview/llviewertexture.cpp:3136-3151, 3181-3226`, `indra/newview/llmaterialeditor.cpp:2540-2576`, `indra/newview/llmodelpreview.cpp:756, 3755`, `indra/newview/llvovolume.cpp:1468`.
- **Quantified Waste:** `destroySavedRawImage()` (`llviewertexture.cpp:3183`) tests `if (mLastReferencedSavedRawImageTime < mKeptSavedRawImageTime)` — comparing an absolute uptime timestamp against a relative duration instead of `getElapsedLastReferencedSavedRawImageTime() < mKeptSavedRawImageTime`. Short retention windows expire immediately after 60s of uptime, while `LLMaterialEditor`, `LLModelPreview`, and `updateSculptTexture` pass `F32_MAX`, pinning uncompressed raw buffers (**up to 64 MB per 4-map 2048² PBR material** plus tens of MB for sculpts) for the entire session.

#### M2.3 — Inverted `!clearAll` Disables `deleteLayerSetCaches(true)` + Retained Bake/Cubemap Raw Buffers
- **Files & Lines:** `indra/newview/llvoavatar.cpp:1085-1098, 11513-11514`, `indra/llappearance/lltexlayerparams.cpp:347-368`, `indra/llappearance/lltexlayer.cpp:1021-1028`, `indra/llrender/llcubemap.cpp:75-95`.
- **Quantified Waste:** `LLVOAvatar::deleteLayerSetCaches(bool clearAll)` (`line 1093`) tests `if ((i != BAKED_HAIR || isSelf()) && !clearAll)`, so `clearAll == true` frees zero caches; `LLTexLayerParamAlpha::render` retains `mStaticImageRaw` forever after GL upload; `LLTexLayer::deleteCaches()` omits freeing 1 MB `mAlphaCache` buffers; and `LLCubeMap::initGL` retains 96 KB of `mRawImages[6]` permanently after upload.

#### M2.4 — Unbounded Session-Long Caches, Duplicate Skin Maps & Verified Direct Heap Leaks
- **Unbounded / Never-Evicted Caches:**
  - `LLMeshRepository::mDecompositionMap` (`llmeshrepository.h:1054`, never evicted and leaked on `shutdown()`), `LLMeshRepoThread::mMeshHeader`, `mGaveUp`, `mAskFailures`, and duplicate deep-copied `LLMeshSkinInfo` maps (`LLMeshRepoThread::mSkinMap` + `LLMeshRepository::mSkinMap`, ~10–25 MB extra for 60 avatars).
  - `LLVolumeLODGroup::derefLOD` (`llvolumemgr.cpp:328-333`): releasing unused `LOD 1..3` `LLVolume`s (and their raycast octrees) is disabled behind `#if 0`; `LLVolume` also permanently retains `mMesh`/`mPathp`/`mProfilep` after `createVolumeFaces()`.
  - `LLAudioEngine::mAllData` (`llaudioengine.h:269`), `LLObjectSignaledAnimationMap` (`llcontrolavatar.h:117`, never erased when objects die), `LLKeyframeDataCache::sKeyframeDataMap` (`clear()` commented out in `flushKeyframeCache()`), and `LLMotionRegistry::markBad` (`llmotioncontroller.cpp:89-115`, permanently leaks `LLUUID -> NULL` entries without blocking re-creation).
- **Direct Heap Leaks:**
  - `LLSculptIDSize::inc` (`llsculptidsize.cpp:70-82`, unique-index insert fails on multi-face/rebuilt drawables while inflating `mSizeSum` forever; `setSize`/`setGeomIndex`/`setIndicesIndex`/`destroy` omit `dec()`).
  - `LLWearable::setLocalTextureObject` (`llwearable.cpp:529-536`, erases without `delete`), `LLInitialWearablesFetch` (`llagentwearablesfetch.cpp:141, 174-250`), `LLKeyframeMotion::onInitialize` (`llkeyframemotion.cpp:649-676`, `anim_data` leaked on error), `LLMultiGesture::deserialize` (`llmultigesture.cpp:166-206`), `LLTexGlobalColor::setInfo` (`lltexglobalcolor.cpp:58-63`), `~LLWebRTCPeerConnectionImpl` (`llwebrtc.cpp:1546`, `mPeerConnectionFactory.release()` leaks refcount), `LLPluginProcessChild::receivePluginMessage` (`llpluginprocesschild.cpp:545`, `shm_remove_response` erases without `delete`), and `LLFontFreetypeSvg` (`llfontfreetypesvg.cpp:69-115`, `pNSvgImage` leaked on transform error / `OnFreeSvgRender`).

---

### 2.3 Per-Instance Structural Bloat

#### M3.1 — `LLFolderViewItem` + `LLViewerInventoryItem` (>300 MB RAM & >1.6M Sentinel Allocations on 200k Inventories)
- **Files & Lines:** `indra/llui/llfolderviewitem.h:98-353`, `indra/llui/llview.h:616-665`, `indra/llrender/llfontvertexbuffer.h:104-135`, `indra/newview/llinventorybridge.h:205-213`, `indra/newview/llviewerinventory.h:50-175`, `indra/llinventory/llinventory.h:116-123`.
- **Quantified Waste:** Every `LLFolderViewItem` (eagerly created even in collapsed folders) inherits full `LLView` (+2 MSVC STL sentinel nodes), embeds two `LLFontVertexBuffer`s (+2 sentinel nodes and never-evicted VBOs), and duplicates 120 B of style constants/colors. `LLInventoryObject::mRuntime` (`std::string`, 32 B) is stored on 100% of items/folders for 3 LSL enum values (**8 MB per 250k items**), and every `LLViewerInventoryItem` inherits `boost::signals2::trackable` (16 B, calling cards only).

#### M3.2 — `LLViewerObject` & `LLFace` (~20–28 MB & 200k Heap Allocations at 40k Objects)
- **Files & Lines:** `indra/newview/llviewerobject.h:138-145, 728, 843-1015`, `indra/newview/llviewerobject.cpp:335`, `indra/newview/llface.h:274-275, 318`.
- **Quantified Waste:** Every `LLViewerObject` heap-allocates a 9-element `mExtraParameterList` (216 B) mirroring its own `unique_ptr` members plus 4 empty MSVC STL sentinel nodes (~192 B/prim) and cold editor/glTF fields. Every `LLFace` carries 40 B of dead/uninitialized fields (`mSpecMapMatrix`, `mNormalMapMatrix`, `mRiggedIndex`, ~2–6 MB for 50k–150k faces).

#### M3.3 — Per-Avatar & Per-Animesh Duplication (>65 MB Across 60 Avatars)
- **Files & Lines:** `indra/llappearance/llpolymesh.cpp:233, 795-804`, `indra/llappearance/llavatarappearance.cpp:121, 911, 1732-1790`, `indra/newview/llphysicsmotion.cpp:215, 281-445`, `indra/llcharacter/llpose.h:114`, `indra/newview/llcontrolavatar.cpp:67-79`, `indra/newview/llvoavatar.cpp:790, 1559-1561`.
- **Quantified Waste:** 229 KB/avatar of dead binormals (~13.7 MB for 60 avatars); per-avatar ~300-node `mJointAliasMap` and 6 `LLPhysicsMotion::mParamControllers` string maps; full ~350 B `LLJoint` embedded in every `LLJointStateBlender::mJointCache`; unused customize motions on non-self avatars; and full system `LLPolyMesh`es, `LLVisualParam`s, `LLTexLayerSet`s, and `LLVoiceVisualizer` allocated on every `LLControlAvatar` (Animesh).

#### M3.4 — 13.5 MB Hardcoded 8192×8192 m Parcel Overlay Buffers
- **Files & Lines:** `indra/newview/llviewerparcelmgr.cpp:151-185`.
- **Quantified Waste:** Allocates `mHighlightSegments`, `mCollisionSegments`, `mAgentParcelOverlay`, `sPackedOverlay`, and `mCollisionBitmap` for `region_size = 8192.f` (`2048×2048` grid = **13.5 MB**), then resets `mParcelsPerEdge = 64` (**13.5 KB** actually used on 256 m SL regions — 99.9% wasted).

---

## Section 3 — Correctness Defects

### 3.1 Memory Safety, Buffer Overflows & Use-After-Free

#### C1.1 — [CRITICAL] Remote Heap Out-of-Bounds Read / Crash in UDP `MVT_VARIABLE` Unpacking
- **Files & Lines:** `indra/llmessage/lltemplatemessagereader.cpp:653-686` (`decodeData`), `indra/llmessage/llmessagetemplate.cpp:33-51` (`LLMsgVarData::addData`).
- **Mechanism:** `decodeData` checks `(decode_pos + data_size) > mReceiveSize` only for the 1-, 2-, or 4-byte length prefix, then passes `&buffer[decode_pos]` and `tsize` to `addData` (`new U8[tsize]` + `memcpy`) **without checking `tsize <= (mReceiveSize - decode_pos)`** — reading up to 65,535 bytes of adjacent heap memory (or crashing on a 4-byte `U32` length).

#### C1.2 — [CRITICAL] Pre-Circuit 1-Byte Overflow & Header Overwrite in `LLMessageSystem::zeroCodeExpand`
- **Files & Lines:** `indra/llmessage/message.cpp:575, 3203-3250`.
- **Mechanism:** Runs before `findCircuit()` validates the sender. When `outptr == &mEncodedRecvBuffer[MAX_BUFFER_SIZE - 1]` on a `0 0` sequence, line 3214 writes 1 byte past `mEncodedRecvBuffer` before line 3215's bounds check. In the `else` overflow branch (`lines 3241-3248`), `outptr` is reset to `mEncodedRecvBuffer` without `break`/`return`, immediately `memset`-zeroing the packet header.

#### C1.3 — [HIGH] Oversized Compressed `ObjectUpdate` Stack OOB Read & `LLDataPackerBinaryBuffer` Bounds Bugs
- **Files & Lines:** `indra/newview/llviewerobjectlist.cpp:529-558`, `indra/llmessage/lldatapacker.h:198, 211-220`, `indra/llmessage/lldatapacker.cpp:240-251, 384-403`.
- **Mechanism:** `processObjectUpdate` clamps `getBinaryDataFast` to 2,048 bytes in stack `compressed_dpbuffer[2048]` but passes unclamped `uncompressed_length` to `compressed_dp.assignBuffer(...)` and `cacheFullUpdate` (reading past the stack buffer and persisting stack memory into `LLVOCache`). `LLDataPackerBinaryBuffer::unpackString` calls `strlen((char*)mCurBufferp)` before `verifyLength`, `verifyLength` is skipped when default-constructed (`mWriteEnabled == false`) and underflows when `data_size > mBufferSize` or `data_size < 0`, and `unpackS16` advances `mCurBufferp += 2` even when `verifyLength` fails.

#### C1.4 — [CRITICAL] Remote `.anim` Constraint Stack & Heap Buffer Overflows + Negative Shift UB
- **Files & Lines:** `indra/llcharacter/llkeyframemotion.h:50`, `indra/llcharacter/llkeyframemotion.cpp:844-894, 948, 976-1046, 1532-1554, 1834-1848`, `indra/llcharacter/llmotion.cpp:114-116`, `indra/llcharacter/llmotioncontroller.cpp:587-615`.
- **Mechanism:** `deserialize()` unpacks `U8 mChainLength` without checking `< MAX_CHAIN_LENGTH (4)`. Even at `mChainLength == 4`, `applyConstraint` loops `joint_num <= mChainLength`, overflowing `old_rots[4]` and `positions[4]` on the stack; `mChainLength > 4` also overflows heap arrays `mJointLengths[4]`, `mJointLengthFractions[4]`, and `mPositions[4]`. Per-joint `joint_priority >= 8` causes negative shift UB `0xff >> (7 - priority)` in `addJointState`. Additionally, `LLMotionController` omits `mJointSignature[2]` (`SCALE`), freezing scale-only animations once `weight == 1.0f`.

#### C1.5 — [CRITICAL] Image & Font Heap Buffer Overflows (`LLPngWrapper`, `LLImageTGA`, `LLImageBMP`, `LLFontFreetype`)
- **Files & Lines:** `indra/llimage/llpngwrapper.cpp:74-85, 178-193`, `indra/llimage/llimagetga.cpp:153-285, 567-609, 824-1187`, `indra/llimage/llimagebmp.cpp:110-333`, `indra/llrender/llfontfreetype.cpp:665-701, 898-965`.
- **Mechanism:**
  1. `LLPngWrapper::readPng` truncates `mWidth`/`mHeight` to `U16` for `rawImage->resize(...)` while computing `offset = mWidth * mChannels` in 32-bit (`mWidth = 65537` allocates 4 bytes and writes 262 KB onto the heap); `isValidPng` reads 8 bytes without checking `dataSize >= 8`.
  2. `LLImageTGA::decodeTruecolorRle*` / `decodeColorMap` / `decodeAndProcess` set `last_src = src + getDataSize()` (`mDataOffset` bytes past end) and write up to 128 RLE pixels (**up to 508 bytes**) past `last_dst_pixel` on the heap. `LLImageBMP::updateData` reads headers/palettes without checking `getDataSize()` (and double-calling `updateData` leaks `mColorMap`/`mColorPalette`).
  3. `LLFontFreetype::addGlyphFromFont` clamps `width`/`height` for GL upload *after* `setSubImageLuminanceAlpha` / `setSubImageBGRA` already wrote unclamped pixels past `image_raw->getData()`.

#### C1.6 — [CRITICAL] Texture Cache Write-Abort Use-After-Free on `mWriteData`
- **Files & Lines:** `indra/newview/lltexturecache.cpp:315-343, 635-652, 777-795`, `indra/newview/lltexturefetch.cpp:2173-2176, 2360-2425`, `indra/newview/lltexturestore.h:372`.
- **Mechanism:** `writeToCache` stores raw unowned `mFormattedImage->getData()` in `mWriteData`. Unlike `readComplete` (`line 673`), `writeComplete` omits `abortRequest(handle, true)` when `abort == true`, letting `LLTextureFetchWorker` free `mFormattedImage` while `LLTextureCacheRemoteWorker` still `memcpy`s from `mWriteData` on the `TextureCache` thread (UAF crash or corrupting `textures.store`). `finishWork()` also calls `checkWork()` off the main thread.

#### C1.7 — [HIGH] Iterator Invalidation & Use-After-Free in `LLHeroProbeManager`, `LLReflectionMap`, and `LLPipeline`
- **Files & Lines:** `indra/newview/llheroprobemanager.cpp:139-185, 683-701`, `indra/newview/llspatialpartition.cpp:118-137`, `indra/newview/llreflectionmapmanager.cpp:419-426, 1468`, `indra/newview/llreflectionmap.cpp:82-86`, `indra/newview/pipeline.cpp:2380-2422, 5563-5578`, `indra/newview/lldrawpoolterrain.cpp:60, 156-170`.
- **Mechanism:**
  1. `LLHeroProbeManager::update()` runs `for (auto vo : mHeroVOList)` and calls `unregisterViewerObject(vo)` -> `mHeroVOList.erase(...)` mid-loop (past-end read / crash on mirror delete or region unload).
  2. `~LLSpatialGroup()` never nulls `mReflectionProbe->mGroup`; when `probe == mUpdatingProbe` (`getNumRefs() == 2`), reaping is skipped and `autoAdjustOrigin()` dereferences freed `LLSpatialGroup` (also dereferenced in debug `renderReflectionProbe`).
  3. `LLPipeline::renderDebug()` calls `mDebugBlips.erase(iter++)` without `continue;`, writing/reading the freed `DebugBlip` node.
  4. `LLPipeline::updateMovedList()` calls `drawablep->updateMove()`, which can invoke `gPipeline.markMoved(...)` -> `mMovedList.push_back(...)` (`LLControlAvatar::matchVolumeTransform` or child marking parent), reallocating `std::vector mMovedList` and invalidating `curiter`/`iter`.
  5. `LLDrawPoolTerrain::endDeferredPass()` unconditionally calls `sShader->unbind()` without checking `if (sShader)` (null deref crash when `mDrawFace.empty()` or terrain rendering is skipped).

#### C1.8 — [HIGH] Avatar, Particle, Coroutine, `FSPosingMotion` & `LLBVHLoader` UAF / UB / Null Derefs
- **Files & Lines:** `indra/newview/llvoavatar.cpp:3700, 7577, 9357, 9553-9557`, `indra/newview/llvoavatarself.cpp:275, 349-372`, `indra/newview/llviewerpartsim.cpp:192-214`, `indra/newview/llappearancemgr.cpp:4215-4452, 5152-5154`, `indra/newview/llcontrolavatar.cpp:183-184`, `indra/newview/llviewerjointattachment.cpp:342`, `indra/newview/llvoicewebrtc.cpp:1172, 1212, 1228`, `indra/newview/fsposingmotion.cpp:85, 122-125, 297-388`, `indra/llappearance/llavatarappearance.cpp:1296-1304`, `indra/llcharacter/llbvhloader.cpp:691-693, 1384, 1397`.
- **Mechanism:**
  - `LLVOAvatar::findAttachmentByID` compares `this->mAttachmentPoints.begin()` against `gAgentAvatarp->mAttachmentPoints.end()`; `LLVOAvatar::getJoint` calls `mJointMap.find(name.data())` (OOB read on non-NUL-terminated `string_view`).
  - `LLViewerPartGroup::cleanup` deletes `LLViewerPartGroup` without nulling `mVOPartGroupp->mViewerPartGroupp`; `LLVOAvatarSelf::checkStuckAppearance` binds raw `this` in a 30s periodic timer; `LLAppearanceMgr` coroutines dereference `gAgentAvatarp` across suspensions and `CallAfterCategoryFetchStage1::done()` dereferences `items` without null check.
  - Missing null checks on `mDrawable` / `childp` / `gAgent.getRegion()` in `sitOnObject`, `idleUpdateMisc`, `LLControlAvatar::matchVolumeTransform`, `LLViewerJointAttachment::removeObject`, and `LLWebRTCVoiceClient::OnConnection*`.
  - `FSPosingMotion` `static_cast`s unrelated `LLKeyframeMotion*` to `FSPosingMotion*` (LTO UB), dereferences null `mCharacter->getJoint(...)`, tests `if (hasRotation)` pointer instead of `*hasRotation`, and copies `FSJointPose` by value in `revertJointsAndCollisionVolumes` (reverting only the temporary).
  - `LLAvatarAppearance::getVolumePos` checks `joint_index > mNumCollisionVolumes` (off-by-one + missing `< 0`); `LLBVHLoader` reads `mKeys[-1]` on 1-frame BVH files and increments `iter++` 3× past `tokens.end()`.

#### C1.9 — [HIGH] Linux Shared-Memory `SIGSEGV` (`MAP_FAILED`) & `beingDebugged` Stack Overflow / 25s D-Bus Freeze
- **Files & Lines:** `indra/llplugin/llpluginsharedmemory.cpp:259-284, 324-331`, `indra/llplugin/llpluginclassmedia.cpp:250, 269`, `indra/newview/llappviewerlinux.cpp:369-381, 445-450, 545-571`.
- **Mechanism:** `LLPluginSharedMemory::map()` checks `mmap(...) == NULL` instead of `MAP_FAILED` (`(void*)-1`), returning `true` with `0xFFFFFFFFFFFFFFFF` so `memset` immediately crashes with `SIGSEGV` (plus `ftruncate` FD leak and 32-bit texture-size overflow). `LLAppViewerLinux::beingDebugged()` runs `strrchr` on uninitialized `buf` and writes `buf[n + 1] = '\0'` (1-byte stack overflow at `n == 1023`), while `DoMethodeCall` omits `g_dbus_method_invocation_return_value` on `"Connect"`, hanging second instances for 25s.

---

### 3.2 Concurrency, Thread-Safety & Shutdown Defects

#### C2.1 — [CRITICAL] Non-`thread_local` `LLImageJPEG::sSetjmpBuffer`, Returning `error_exit`, Double `jpeg_destroy` & Garbage Upload on Error
- **Files & Lines:** `indra/llimage/llimagejpeg.cpp:36, 87-91, 229-355, 430-442`, `indra/llimage/llimagedimensionsinfo.cpp:33, 151-156, 198-215`, `indra/llimage/llimageworker.cpp:277-296`.
- **Mechanism:** `sSetjmpBuffer` is a single process-wide static global shared across the 8-thread `ImageDecode` pool; concurrent `longjmp` corrupts another thread's stack. `errorExit` calls `jpeg_destroy` before `longjmp` and every `setjmp` landing pad calls `jpeg_destroy_*` a second time. Every error path in `LLImageJPEG::decode` returns `true` without freeing `raw_image`, causing `ImageRequest::processRequest` to upload uninitialized heap RAM to OpenGL. `LLImageDimensionsInfo::on_jpeg_error` returns normally to libjpeg, violating libjpeg's contract.

#### C2.2 — [CRITICAL] Cross-Thread Non-Atomic `LLSD::Impl::mUseCount` Copy-on-Write Race
- **Files & Lines:** `indra/llcommon/llsd.cpp:72-75, 106, 811-848, 1020-1021`, `indra/llcorehttp/lljsonrpcws.cpp:192`.
- **Mechanism:** `LLSD::Impl::mUseCount` is a plain non-atomic `U32`. `LLJSONRPCConnection::processRequest` copies sub-`LLSD` handles into a main-thread `WorkQueue` lambda while destroying `request` on the WebSocket thread, racing `claim()`/`release()` (double-free / UAF or leak).

#### C2.3 — [HIGH] `LLVolumeMgr::refVolume` Unlocks `mDataMutex` Before `volgroupp->refLOD(lod)`
- **Files & Lines:** `indra/llmath/llvolumemgr.cpp:93-114, 136-171, 307-318`, `indra/newview/llmeshrepository.cpp:4771-4812`.
- **Mechanism:** `mDataMutex->unlock()` runs before `volgroupp->refLOD(lod)`, allowing concurrent `unrefVolume` to delete `volgroupp` (UAF) and racing non-atomic `mRefs`/`mLODRefs`/`LLPointer<LLVolume>` mutations. `LLMeshRepository::loadMesh` also calls `refLOD`/`derefLOD` outside `mDataMutex`.

#### C2.4 — [HIGH] Mesh Disk Cache Races, Uncached `mPhysicsMesh`, `S32` Overflow & `FILE*` Handle Leak
- **Files & Lines:** `indra/newview/llmeshrepository.cpp:1726-1818, 2286-2412, 4024-4079, 4121-4166, 4253-4297, 4398-4444`, `indra/llfilesystem/llfilesystem.cpp:161-176, 254-266`.
- **Mechanism:**
  1. `processLod` and `processSkin` set `header.mLodInCache[mLOD] = true` / `mSkinInCache = true` and unlock `mHeaderMutex` **before** writing `flags` or payload bytes to disk, allowing `LLMeshRepoThread` to read zeroed/partial bytes (wiping all `InCache` flags on `"cache mismatch"`) or concurrent workers to overwrite each other's preamble flag bits.
  2. `LLMeshHeaderHandler::processData` omits `mPhysicsMeshOffset + mPhysicsMeshSize` from reserved file size (preventing `physics_mesh` caching) and uses unchecked signed `S32` offset+size arithmetic (up to 2 GB zero-fill allocation on malformed headers).
  3. `LLFileSystem::read` and `write` leak `FILE*` if `fseek` fails.

#### C2.5 — [HIGH] `llwebrtc`, `LLThread`/`LLSharedMutex`, `WSServer`, `HTTPStats`, `LLPluginProcessParent` & Counter Races
- **Locations & Mechanisms:**
  - **`llwebrtc.cpp:655-689, 759, 983, 1300, 1397-1425, 1769-1957, 2266`:** Unsynchronized main-thread mutation vs. worker/signaling-thread iteration of `mPeerConnections`, `mRecordingDevice`/`mPlayoutDevice`, and `mVoiceDevicesObserverList`; raw `[this]` capture in 10-second delayed disconnect task (`line 1957`) and network tasks (UAF); `mPendingJobs` leak in `setMute()`.
  - **`llmutex.cpp:283-290` & `llthread.cpp:472`:** `LLSharedMutex::trylockExclusive()` upgrades a sole shared reader to fake exclusive ownership without locking `mSharedMutex`; `LLThread::checkPause()` has a lost-wakeup window between `mDataLock` unlock and `mRunCondition->wait()`; `LLMutex::isSelfLocked()` reads non-atomic `mLockingThread`.
  - **`llwebsocketmgr.cpp:487-526`:** `WSServer::stop()` returns early when `!isRunning()` without joining `mServerThread` (`std::terminate()` on destruction).
  - **`httpstats.cpp:52-62` & `llpluginprocessparent.cpp:191, 1020-1064`:** `HTTPStats` mutates `std::map mResutCodes` across 4 threads unlocked; `LLPluginProcessParent` zeroes `mOwner` without `mIncomingQueueMutex` (UAF in `receivePluginMessageEarly`) and calls `setSocketTimeout` concurrently on one `apr_socket_t`.
  - **Cache/image/UI/shutdown races:** `LLTextureCache::getNumReads/Writes` read `mReaders`/`mWriters` unlocked on `Tmain` during `Ttf` rehash; `LLTextureFetch` / `LLMeshRepository` stats and queue `empty()` checks race without atomics/locks; `LLImageRaw` 4-arg constructor (`llimage.cpp:908-915`) omits `++sRawImageCount` (driving `NUM_RAW_IMAGES` permanently negative) and `sRawImageCount`/`sGlobalFormattedMemory` are non-atomic; `LLConsole` binds raw `LLConsole*` into async URL callbacks (`llconsole.cpp:902`); `startCachePurge` (`llappviewerwin32.cpp:1783-1866`) leaks `hThread`, calls `SetThreadPriority(hThread, THREAD_MODE_BACKGROUND_BEGIN)` (always fails off-thread), has `!= '\\' || != '/'` tautologies, and leaves `hThread` unjoined on fast exit; `FSCefCachePurgeThread` hardcodes `"\\"` and is deleted without stopping.

---

### 3.3 Visibility, Culling, Attachment & Scene-Graph Defects

#### C3.1 — [HIGH] Negative Half-Extents (`min - max`) in `LLSpatialGroup::expandExtents` Cull Animesh Prematurely
- **Files & Lines:** `indra/newview/llspatialpartition.cpp:300-304, 860-895`, `indra/llmath/llcamera.cpp:225-230`.
- **Mechanism:** `expandExtents` computes `mBounds[1].setSub(mExtents[0], mExtents[1]); mBounds[1].mul(0.5f);` — all 3 half-extents are **negative**. In `AABBInFrustum`, negative `radius` swaps the inner and outer plane test corners so Animesh is culled the instant any single AABB corner crosses a screen or shadow-cascade plane.

#### C3.2 — [HIGH] Missing `AttachItemID` Null Check in `LLViewerJointAttachment::addObject` Kills Live Attachments
- **Files & Lines:** `indra/newview/llviewerjointattachment.cpp:191-207, 484-512`.
- **Mechanism:** `addObject` calls non-`const` `getAttachedObject(object->getAttachmentItemID())` without guarding `notNull()` and without filtering `!attached_object->isDead()` (unlike the `const` overload). Two attachments on the same bone missing `"AttachItemID"` (`LLUUID::null`) match and kill the existing live attachment via `pAttachObj->markDead()`.

#### C3.3 — [HIGH] Wrong Rotation (`~mat->getRotation()`) in `LLSpatialBridge::transformCamera`
- **Files & Lines:** `indra/newview/lldrawable.cpp:1419-1446`, `indra/newview/llviewerjointattachment.cpp:118`.
- **Mechanism:** Uses `mat->getWorldMatrix()` for `center` but rotates world-space camera origin/axes by bone-local `~mat->getRotation()` instead of `~mat->getWorldRotation()`, omitting the parent joint's world rotation and corrupting attachment alpha sorting whenever the avatar turns or animates.

#### C3.4 — [MEDIUM] Shadow Polygon Offset Clobber, Missing Mesh UV Extents, Intel Morph-Mask Stride & Multi-Wearable Drops
- **`LLDrawPoolTree::endShadowPass` (`indra/newview/lldrawpooltree.cpp:137-147`):** Unconditionally sets spotlight `RenderDeferredSpotShadowOffset`/`Bias`, clobbering sun-cascade and projector-pool polygon offset for all avatars, Animesh, and alpha-masked casters drawn after `POOL_TREE`.
- **`LLVolumeFace::operator=` (`indra/llmath/llvolume.cpp:5055-5162`):** Omits `mTexCoordExtents[0..1]`, zeroing `mTexExtents` on faces 0, 5, 6, 7 of every mesh asset and miscomputing `getTextureVirtualSize()`.
- **Intel morph-mask readback row-stride bug (`indra/llappearance/lltexlayer.cpp:1500-1515`):** Copies `height × width` pixels from a `textureW × textureH` `glGetTexImage` buffer without adding `(textureW - width) * 4` per row (and caches `nullptr` under `sNsightDebugSupport`, triggering infinite re-renders).
- **Multi-wearable load callback drop (`indra/newview/llvoavatarself.cpp:1887-1934, 2322-2355`):** `localTextureLoaded` hardcodes `wearable_index = 0`, dropping texture-load updates for stacked secondary wearables (`>= 1`).
- **Stale tree face counts & rigged CPU skinning/BBox bugs:** `LLVOTree::updateMesh` (`llvotree.cpp:971-998`) never updates `facep->setSize(vert_count, index_count)` (leaving `(1, 3)`); `LLVOVolume::genTriangles` (`llvovolume.cpp:5588-5629`) initializes `max = pos[1]` (OOB if `mNumVertices == 1`), leaves `box_min`/`box_max` uninitialized when `face_index > 0`, and formats debug text in Release builds; `FSSkinningUtil::getPerVertexSkinMatrixSSE` (`llskinningutil.cpp:462-477`) lacks negative-index clamping and zero-weight division guard; `LLMotionController::deactivateAllMotions` (`llmotioncontroller.cpp:1066-1073`) misses `mDeprecatedMotions`.

---

### 3.4 OpenGL State Cache, Texture Unit, Shader Manager & FBO Bugs

#### C4.1 — `LLTexUnit::setTextureFilteringOption` Missing `activate()`, `bindFast` Mutating `sDefaultImagep`, and Stale Deleted Texture IDs
- **Files & Lines:** `indra/llrender/llrender.cpp:216-236, 422, 521-528`, `indra/llrender/llimagegl.cpp:1381-1386`.
- **Mechanism:**
  1. `setTextureFilteringOption` omits `activate()`, so after any cache-hit `bindManual`/`bindFast`, `glTexParameteri` mutates whichever texture happens to be bound on `GL_ACTIVE_TEXTURE` (`bindManual` also skips updating `mHasMipMaps` on cache hit).
  2. In `bindFast`, when `texname == 0`, `bindDefaultImage(mIndex)` binds shared `sDefaultImagep`, and lines 227–235 then apply `gl_tex`'s address/filter modes onto `sDefaultImagep` while clearing `gl_tex->mTexOptionsDirty = false`.
  3. `LLImageGL::updateClass` deletes textures via `glDeleteTextures` (which unbinds them to `0` in GL) without clearing `gGL.mTexUnits[u].mCurrTexture`; when GL recycles a deleted ID, `mCurrTexture == texname` skips `glBindTexture`, sampling texture `0`.

#### C4.2 — 24-Bit `F32` Truncation of 32-Bit Integer Uniforms in `LLGLSLShader` Cache
- **Files & Lines:** `indra/llrender/llglslshader.cpp:1310-1330, 1446, 1481, 1649, 2058`, `indra/newview/lldrawpoolalpha.cpp:1290`, `indra/newview/pipeline.cpp:9237-9238`.
- **Mechanism:** `uniform1i` and single-element `uniform*iv`/`uniform4uiv` cast 32-bit `GLint`/`GLuint` values to `F32` inside `LLVector4`, losing up to 8 low bits and silently dropping updates to `ALPHA_ST_SEED` (correlating stochastic alpha masks) and bit-packed FidelityFX CAS `cas_param_0`/`cas_param_1`.

#### C4.3 — `LLGLSLShader` & `LLViewerShaderMgr` Lifecycle, Binding & Feature Bugs
- **Files & Lines:** `indra/llrender/llglslshader.cpp:379-396, 1129-1206, 1350-1358, 2131-2140`, `indra/newview/llviewershadermgr.cpp:3301-3316`.
- **Mechanism:**
  1. `unloadInternal()` calls `glDeleteShader` on all attached shader objects, including shared feature shaders still stored in `LLShaderMgr::mVertexShaderObjects`/`mFragmentShaderObjects` (breaking `mShaderLevel - 1` link retries), and leaves `sCurBoundShaderPtr`/`sCurBoundShader` dangling if unloaded while bound.
  2. `bindTexture(const std::string&, ...)` and `unbindTexture(const std::string&, ...)` pass `getUniformLocation(uniform)` into `mTexture[reserved_enum]` (and `unbindTexture` drops `mode`).
  3. `gDeferredPostTonemapLegacyGammaCorrectProgram` (`llviewershadermgr.cpp:3303`) sets `gDeferredPostTonemapProgram.mFeatures.isDeferred = true` instead of its own `isDeferred`.
  4. `LLGLSLShader::hash()` hashes 2 uninitialized trailing padding bytes in `LLShaderFeatures` (spurious binary cache misses), and `fastUniform1f` bypasses `mValue` without invalidating it.

#### C4.4 — `LLCubeMap`, `LLRenderTarget`, `LLVertexBuffer`, `LLRenderSphere` & `LLFontGL` Defects
- **`LLCubeMap` (`indra/llrender/llcubemap.cpp:75-96, 189-226`):** 6 `LLImageGL`s share one `texname`, pushing it into `sFreeList` 6 times on destroy; `initEnvironmentMap` calls `glGenerateMipmap(GL_TEXTURE_CUBE_MAP_NEGATIVE_X..)` (`GL_INVALID_ENUM` × 12) and uploads all 6 faces twice.
- **`LLRenderTarget` (`indra/llrender/llrendertarget.h:187-188`, `llrendertarget.cpp:62-70, 106-120`):** `mGenerateMipMaps` and `mMipLevels` are uninitialized (read in `flush()` by `LLStandardBumpmap::addstandard` and in `allocate()`); `allocate()` early-outs without checking `color_fmt` and before clamping to `mGLMaxTextureSize`.
- **`LLVertexBuffer` (`indra/llrender/llvertexbuffer.h:71-78`, `llvertexbuffer.cpp:904-914, 1303-1316, 1397-1402, 1805-1862, 2046-2051`):** `~LLVertexBuffer()` on a mapped buffer calls `flushBuffers()`, prematurely uploading all *other* mapped VBOs; `_unmapBuffer()` double-uploads overlapping regions (`mStart == end + 1` instead of `<= end + 1`); `LLVertexBufferData` swaps `mProjection(model_view), mModelView(projection)`; GL 4.6 VAO `unbind()`/`setBuffer()` can leave a stale `ELEMENT_ARRAY_BUFFER` bound on an unindexed VBO.
- **`LLRenderSphere` (`indra/llrender/llrendersphere.cpp:40, 109`):** `drawRange(..., getNumVerts(), ...)` is off-by-one (crashes under `gDebugGL`); static `gSphere` destroys its VBO after `cleanupClass()`.
- **`LLFontGL` / `LLFontFreetype` (`indra/llrender/llfontgl.cpp:212-215, 411-466`, `llfontvertexbuffer.cpp:225-240`, `llfontfreetype.cpp:198, 898-924`):** Kerning lookahead can bind a new font atlas page before flushing character `i`; `sCurDepth != 0` leaks `MM_MODELVIEW` Z-translations; `loadFace` hardcodes `face_index = 0` in `FT_Open_Face` (loading `.ttc` CJK face 0 ten times and dropping faces 1..9); `setSubImageBGRA` ignores `stride`.

#### C4.5 — Pipeline GL State, Mask, Matrix & Error-Recovery Bugs
- **`setRenderDebugFeatureControl` (`indra/newview/pipeline.cpp:7238`):** Uses logical NOT `&= !bit` (`&= 0`, wiping all debug feature flags); `llviewermenu.cpp:1240` passes `RENDER_DEBUG_TEXEL_DENSITY` into `mRenderDebugFeatureMask`.
- **`LLDrawPoolBump::endFullbrightShiny` (`indra/newview/lldrawpoolbump.cpp:391-398`):** Checks `!LLPipeline::sReflectionProbesEnabled` (inverted), leaking bound reflection probes and shader when probes are enabled; `LLBumpImageList::onSourceUpdated` (`line 937`) clobbers `setColorMask(true, false)` mid-pass.
- **DoF alpha depth pass & `RenderDepthPrePass`:** `LLDrawPoolAlpha::renderAlpha(..., depth_only=true)` (`lldrawpoolalpha.cpp:250-269, 1117-1316`) still binds full-lighting PBR/material shaders (`minimum_alpha = 0.004f`) and clobbers `0.33f` back to `0.004f` after custom-blend batches; `llviewerdisplay.cpp:1193` passes `LLVertexBuffer::MAP_VERTEX` (`1` -> `texture = true`) into `renderObjects` during untextured `gOcclusionProgram` depth pre-pass.
- **Matrix leaks, unchecked `getTexUnit(-1)`, raw `glBlendFunc` & backoff bugs:** `renderOctree` (`llspatialpartition.cpp:1736-1826`) skips `popMatrix()` when `uploadMatrixPalette` fails; `LLRenderPass::pushBatch` (`lldrawpool.cpp:756-789`) leaks `MM_TEXTURE` on null VBO; `applyFXAA`, `generateSMAABuffers`, `applySMAA`, `doAtmospherics`, and `doWaterHaze` dereference `gGL.getTexUnit(-1)` without `channel > -1` checks (`combineGlow` never unbinds `gGlowCombineProgram`); `renderSnapshotFrame` (`pipeline.cpp:9719-9779`) has unchecked `dynamic_cast`, zero-height division, and missing `else` breaking `KeepAspectForSnapshot`; raw `glBlendFunc` calls in `pipeline.cpp:7876, 7932` and `lldrawpoolwlsky.cpp:480-782` desync `gGL` blend cache; `LLImageGL::createGLTexture`/`setImage` with `data_hasmips` overwrites `mPickMask` with the `1×1` mip; `gl_segmented_rect_2d_fragment_tex` (`llrender2dutils.cpp:1383, 1431`) has wrong UV and tautological `||`; `LLProjectorShadows::ensureAllocated` (`llprojectorshadows.cpp:483-530`) skips backoff and leaks `LLShadowDirtyFeed` tracking when `llproxy::pass.startup()` fails; and `calcNearbyLights` (`pipeline.cpp:6413-6417`) leaves stale `mNearbyLights` when `RenderLocalLightCount == 0`.

---

### 3.5 Lighting, Reflections, Mirrors, Atmosphere & GLSL Shader Bugs

#### C5.1 — Out-of-Bounds `probeIndex[REF_SAMPLE_COUNT]` Writes/Reads & Broken `swap()` in `reflectionProbeF.glsl`
- **Files & Lines:** `indra/newview/app_settings/shaders/class3/deferred/reflectionProbeF.glsl:89-93, 168-246, 288, 307-312, 351-355, 583, 646, 785-794`.
- **Mechanism:**
  1. When an overlapping probe has `neighborIdx == -1`, the outer `for` loop increments `++probeInfluences` with **no bounds check** against `REF_SAMPLE_COUNT`.
  2. Even when `while (count < neighborCount)` breaks at `probeInfluences == REF_SAMPLE_COUNT`, line 244 (`if (sample_automatic)`) and `sampleReflectionProbesWater` (`line 791`) execute `probeIndex[probeInfluences++] = 0;` — writing `probeIndex[REF_SAMPLE_COUNT]` out-of-bounds, and `sampleProbes`/`sampleProbeAmbient` read past the array end.
  3. `swap(inout float a, inout float b)` (`lines 307-312`) writes `float t = a; a = b; b = a;` instead of `b = t;`. `boxIntersect` divides by unguarded `RayLS == 0.0` (`0/0 = NaN`) and `sphereIntersect` calls `sqrt(radius2 - d2)` without `max(..., 0.0)`.

#### C5.2 — Reflection Probe Slot Starvation (Levels 1 & 2) & Sort-Before-Distance Thrashing
- **Files & Lines:** `indra/newview/llreflectionmap.h:90`, `indra/newview/llreflectionmapmanager.cpp:234-254, 378-448, 741-764, 1427, 1528, 1605-1615`.
- **Mechanism:**
  1. Spatial-group auto-probes initialize with `mDistance = -1.f`. At `MANUAL_ONLY` (1) and `MANUAL_AND_TERRAIN` (2), `if (!probe->isRelevant()) continue;` skips updating their `mDistance`, so thousands of `-1.f` irrelevant probes sort ahead of real manual/terrain probes (`mDistance > -1.f`) and take all 255 cubemap slots (`lines 405-415` omit `isRelevant()`).
  2. Even at level 3 (`ALL`), sorting and slot eviction run *before* `mDistance` is updated, allowing newly loaded distant probes (`-1.f`) to evict nearby complete probes for 1 frame and force 12-pass rebakes.
  3. Dynamic probe allocation rounds `((count + N/2) / N) * 16` instead of `* N`; teleport can violate `mProbes[0] == mDefaultProbe`; and debug `locCount` keys by pointer `F32*` instead of coordinates.

#### C5.3 — Five Compounding Hero Probe / Mirror Bugs
- **Files & Lines:** `indra/newview/llheroprobemanager.h:44-51`, `indra/newview/llheroprobemanager.cpp:133, 185, 247, 350-351, 477, 505-549`, `indra/newview/app_settings/shaders/class3/deferred/reflectionProbeF.glsl:707-741`.
- **Mechanism:** (1) `HeroProbeData` ints are uninitialized when `!RenderMirrors` and uploaded in `LLReflectionMapManager::updateUniforms`; (2) `heroProbeCount = 1` stays set with stale mirror matrices when `mNearestHero == nullptr`; (3) `renderProbes()` calls `mProbes[0]->autoAdjustOrigin()` at line 351, overwriting the reflected virtual camera origin with the mirror prim center right before `updateUniforms()`; (4) `generateRadiance()` only generates `mMipChain.size() / 4` mips (`0..1`) while `heroMipCount = mMipChain.size()` (`10`) causes `tapHeroProbe` to sample uninitialized mips `2..3` (`NaN` hazard even when `w == 0`); and (5) `cameraDirection` uses `LLVector3::z_axis * cameraOrientation` (camera up) instead of forward X-axis, with a non-transitive greedy candidate filter.

#### C5.4 — `LLAtmosphereLUTs::build` Mixes Linear `3.0 * scale * E_sun` with sRGB `1.0 * scale * pl.color`
- **Files & Lines:** `indra/newview/llatmosphereluts.cpp:465-476`, `indra/newview/llatmosphericlight.h:1199, 1553`, `indra/newview/llenvironment.cpp:2022`.
- **Mechanism:** `I_base` uses linear `E_sun` (which includes `3.0 * scale`), whereas `I_at1` multiplies sRGB `pl.color` by `1.0 * scale` (missing `srgb_to_linear` and `3.0`), injecting ~63% bogus `haze_extra_irr` on clear daytime skies and over-brightening physical probe cast-light scale `k`.

#### C5.5 — Permanent `exposureMap` `NaN` Blackout & GLSL Math / Color-Space / Coordinate Bugs
- **Permanent `exposureMap` `NaN` feedback (`luminanceF.glsl:65`, `exposureF.glsl:58-65`):** Neither shader guards `isnan`/`isinf` before blending into the persistent `1×1` `exposureMap`. A single `NaN` pixel from:
  - `aoUtil.glsl:109-112` (`0.0 / 0.0` -> `0.0 * NaN = NaN` when all 8 SSAO taps are foreground-blocked),
  - `objectSkinV.glsl:52` (`1.0 / (w.x+w.y+w.z+w.w)` on a zero-weight rigged vertex),
  - `radianceGenF.glsl:128, 159` (`color / totalWeight` when `totalWeight == 0.0`),
  - `softenLightF.glsl:147`, `atmosphericsFuncs.glsl:168`, `skyFilterF.glsl:132`, `cloudsVolFuncsF.glsl:329` (`pow(0.0, negative)` when Sun Glow Size = `2.0`),
  - `deferredUtil.glsl:143, 521` & `materialF.glsl:159` (`normalize(l + v)` when `l == -v`), or
  - `reflectionProbeF.glsl:875-881` (uninitialized `glossenv`/`legacyenv` mixed with SSR/Hero probes)
  permanently poisons `exposureMap` and turns the 3D viewport solid black for the rest of the session.
- **Other verified shader bugs:**
  - `irradianceGenF.glsl:72-95, 209`: Passes unnormalized `vary_dir` (`length` up to `1.732`) into `generateTBN`, warping irradiance hemispheres toward all 8 cube corners (and `+Y`/`-Y` pole guard is commented out).
  - `pbrterrainF.glsl:408`: Reads `baseColorFactors[i].z` (Blue) instead of `.w` (Alpha) for `base_color_factor_alpha`.
  - `waterF.glsl:345-348`: `min(max(max(punctual.r, punctual.g), punctual.b), 0)` forces water specular glow alpha to `0.0` always and clamps HDR water color to `1.0`.
  - `pbrShadowAlphaTransF.glsl:20-28`: Omits `srgb_to_linear` on `tex.rgb` before Beer-Lambert transmittance.
  - Wrong coordinate space for `tc` / `pos_screen`: `pbralphaF.glsl:199`, `pbrmetallicroughnessF.glsl:341`, and `materialF.glsl:348, 404` pass eye-space meters (`pos.xy * 0.5 + 0.5`); `materialF.glsl:326` passes diffuse UV `vary_texcoord0.xy` to `sampleDirectionalShadow`; `shadowUtil.glsl:448, 453` passes `spos.xy` to `pcfSpotShadow`; and `screenSpaceReflUtil.glsl:335-371` uses `abs(screenpos)`, strictly positive diagonal jitter `coeffs in [0, 2]`, passes `depth` as both `out hitDepth` and `depth`, and `screenSpaceReflPostF.glsl:86` passes `glossiness = 0.f`.

---

### 3.6 Cache, Upload, Raycast, Networking & Audio Logic Bugs

- **`LLVOCache` disk slot overwrites & false corruption aborts (`indra/newview/llvocache.cpp:1427, 1503-1510, 1611-1620, 1794, 1826, 1874-1884`):** Skipping empty slots in `readCacheHeader` without incrementing `mNumEntries` and resetting `mNumEntries = mHandleEntryMap.size()` on eviction assigns `mIndex = 127` to new regions, overwriting the live region at disk slot 127. When `removal_enabled == true`, `writeToCache` writes `cache_entry_map.size()` before skipping `!isValid()` entries, causing `readFromCache` to hit EOF early and abort with `"cache file corruption!"`.
- **Duplicate texture uploads & fees on multi-part mesh upload (`indra/newview/llmeshrepository.h:901`, `llmeshrepository.cpp:3023`):** `LLMeshUploadThread::packModelIntance` passes `std::unordered_map<LLViewerTexture*, S32> texture_index` **by value** (missing `&`), re-encoding and re-uploading shared textures for every linkset part.
- **`LLGLTFMaterialList` marks failed deserializations as loaded (`indra/newview/llgltfmateriallist.cpp:636-648`):** Calls `materialComplete(true)` unconditionally even when `result == false`.
- **Swapped object motion interpolation settings (`indra/newview/llviewerobjectlist.cpp:1056-1057`):** Passes `InterpolationTime` (`3.0s`) to `setPhaseOutUpdateInterpolationTime` and `InterpolationPhaseOut` (`1.0s`) to `setMaxUpdateInterpolationTime`, clamping extrapolation to 1.0s and breaking velocity damping.
- **Inverted `HttpRetryQueue` & heap corruption on cancel (`indra/llcorehttp/_httpretryqueue.h:50-56`, `_httppolicy.cpp:277-281, 395-408`):** `<` comparator builds a max-heap, stalling all 1s retries behind any 30s retry; `cancel()` erases directly from the underlying container without `std::make_heap`. Also `HttpOpRequest::visitNotifier` (`_httplibcurl.cpp:544-563`) reads `NULL` `mCurlHandle`, and `HttpLibcurl::addOp` drops failed setups without `addAsReply()` (hanging awaiting coroutines).
- **Infinite loops & raycast / `NaN` bugs:** `LLOctreeIntersect::visit` (`llspatialpartition.cpp:3876-3892`) loops forever if `mNodeDataChanged` becomes `true` (never cleared); `LLOctreeRoot::insert` (`lloctree.h:768-785`) loops until OOM if `mBinRadius` is `NaN`; `LLVOGrass::lineSegmentIntersect` (`llvograss.cpp:918-922`) shortens `dir` in place without resetting `closest_t = 1.f`; `LLVOSurfacePatch::lineSegmentIntersect` (`llvosurfacepatch.cpp:879-969`) misses purely vertical rays (`plength == 0 -> +Inf`); `LLGrassPartition`/`LLParticlePartition::addGeometryCount` divide `mDepth` by `0`; `LLViewerPartGroup::updateParticles` (`llviewerpartsim.cpp:314, 344-350`) divides by `remaining == 0.f` or `mMaxAge == 0.f`; and `LLPhysicsMotion` (`llphysicsmotion.cpp:124-137`) leaves `mAccelerationJoint_local`/`mVelocity_local` uninitialized.
- **Audio, `LLSD`, UI, Plugin & World logic bugs:** `LLVorbisDecodeState::finishDecode` (`llaudiodecodemgr.cpp:480-495`) guards its anti-pop tail fade with `near_end + 2*fade_length < size` (`size < size`, always false) and hardcodes 44.1 kHz mono WAV headers; `LLAudioEngine_OpenAL` (`llaudioengine_openal.cpp:64-171, 594-649`) opens two devices/contexts and leaks `mCurrentContext`, `mCurrentDevice`, and `alcEventCallbackSOFT` on shutdown; `LLWebRTCAudioTransport::NeedMorePlayData` (`llwebrtc.cpp:158`) returns `bytes_per_frame` instead of sample count; `LLSD::ImplArray::insert` (`llsd.cpp:741-764`) appends an extra trailing `Undefined`; `LLInventoryFilter::isSinceLogoff()` (`llinventoryfilter.cpp:1352`) reads `gSavedSettings` instead of `gSavedPerAccountSettings`; `LLScrollListText::draw` (`llscrolllistcell.cpp:439`) shifts highlight rects left by char 0; `LLPluginMessagePipe::pumpOutput` (`llpluginmessagepipe.cpp:192-193`) wedges on empty messages; and `LLWorld::removeRegion` (`llworld.cpp:747-750`) clears map objects before `delete regionp` (false warning every disconnect) while `LLWorld::getInfo` (`line 1525`) reuses `LLSD region_info` without clearing it.
