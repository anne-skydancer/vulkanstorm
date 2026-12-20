<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 67 · Opaque geometry in the main G-buffer

Run **`build-vc180-m1/newview/M5Opaque/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. [M5Batches](65-volume-batches.md) stays separately staged. This candidate also includes [first appearance at the requested mesh detail](69-first-appearance.md).

## Ownership

The [main display](../../indra/newview/llviewerdisplay.cpp) lends the active deferred target to [M5](../../indra/newview/render_extract/m5_display.cpp) for the duration of the ordinary world geometry call. The scope starts after the optional depth prepass. A nested call cannot replace that loan. The [pass](../../indra/newview/render_extract/m5_gbuffer.h) checks the active framebuffer, extent, depth name and three or four ordered colour outputs. It never reallocates the viewer's attachments. The original lighting pass consumes the same textures.

The simple, plain cutout, PBR (including cutout), legacy material and bump paths now use the same [geometry description](../../indra/newview/render_extract/m5_mesh.h) and device VAOs as transparency. Each occurrence uses the actual published revision and live shader input mask, including the texture index and emissive aliases. Index offsets are local elements plus the arena offset in bytes divided by element width. The arena contributes the base vertex. Dedicated pairs retain a zero base. No second upload is made for this pass.

The viewer still determines visibility, order, texture matrices, shader, uniforms, skin palette, sidedness and owner stencil. M5 issues each eligible textured draw immediately under that state. It restores the previous VAO. A valid but unavailable publication can fall back before issue. Malformed bounds are rejected on both paths and fail qualification. The existing transparent and untextured multi-draw paths continue independently. The new textured opaque calls have no cross-material batching yet.

Body-pool geometry, terrain, trees, water, separate glTF scenes, HUDs, captures, shadow views, probes and impostor generation retain their own paths. A private whole-avatar redraw keeps its original owner. The new renderer has not taken over every G-buffer producer, attachment lifetime or the lighting resolve.

## Results

The [Windows receipt](evidence/m5-opaque-viewer.json) pins the staged RelWithDebInfo build and 24,571 runtime files. Cold and cached startup, Legacy bypass, OpenGL admission, resize and normal shutdown passed. At all three signed-out sizes the differences from the control were confined to the web panel and caret. All 256 resident shader files passed their pins.

| Recorded measure | [London City](evidence/m5-opaque-city.json) | [Home](evidence/m5-opaque-world.json) |
| --- | ---: | ---: |
| Main deferred frames | 2,447 | 15,664 |
| Opaque device draws | 4,516,979 | 1,226,472 |
| Rigged subset | 1,004,193 | 446,550 |
| Relocated subset | 2,897,726 | 1,026,197 |
| Fallback / invalid / differing | 0 / 0 / 0 | 0 / 0 / 0 |
| Arena leases returned / acquired | 66,068 / 66,068 | 28,265 / 28,265 |
| Matching sampled opaque bindings | 96 | 79 |
| Draws replayed on each path | 5,140 | 65 |
| Covered depth pixels in paired displays | 171,129 | 166,933 |
| Different colour or depth pixels | 0 | 0 |

The opt-in [paired replay](../../indra/newview/render_extract/m5_opaque_compare.h) drew the migrated set twice on independent 320 × 180 private targets on main frames 121, 291 and 531. One used the issued VAO and relocated element range. The other used the viewer's setBuffer and drawRange. All four colour attachments and D24 were compared under the same live shaders and matrices. Both visits used plain depth. The [GPU fixture](proof/opaque_gbuffer_test.cpp) adds packed D24S8, three outputs, HDR and LDR, U16 and U32, clipping, masks and two-sided coverage. Neither visit exercised U32 in world. The comparison excludes unmigrated draws and cannot establish full-resolution scene equivalence.

The [home check](evidence/m5-opaque-appearance-world.json) covered all four sun cascades with 254 comparisons and no differing pixels. The proxy had zero empty self submissions, with hidden and unfitted faces still recorded. Its counters describe caster selection and cannot prove that every attachment casts a visually correct shadow.

| Tracy interval | Frames | Mean / p95 CPU frame, ms | FPS from mean | Deferred CPU / GPU ms per frame |
| --- | ---: | ---: | ---: | ---: |
| [London City](evidence/m5-opaque-city-profile.json) | 322 | 43.09 / 53.04 | 23.2 | 1.92 / 4.49 |
| [Home](evidence/m5-opaque-profile.json) | 1,569 | 8.90 / 12.51 | 112.4 | 0.17 / 0.70 |

Deferred timing includes auxiliary views. The full-session stall monitor also caught two intervals exceeding a second in each visit before world entry. The largest logged in-world intervals were 394 ms in the city and 103 ms at home. No controlled speedup or crowded-room floor follows from these stationary, separately populated visits. The home indirect ring took the ordered fallback on 8,306 busy attempts. That counter is independent of the zero opaque fallbacks above.

## Reproduction

In the configured Windows checkout run `python -B experiments/llrender/proof/m5_core.py --opaque` with each of `stage`, `build`, `contracts`, `probe`, `shadow-modes`, `smoke` and `record`. Keep the prior control. The [validator](proof/opaque_handoff.py) exercises 51 negative cases. The signed-in comparison sets `VKSTORM_TEST_TEXTURES=1` and `VKSTORM_TEST_GBUFFER=1` only in the child process. The latter enables synchronous readback for the three diagnostic displays. Leave it unset for normal use.

Use `opaque_handoff.py --world <closed-log> --record` for the four-cascade run and `--city <closed-log> --record` for the additional material and batching coverage. Run `opaque_profile.py <session-directory> --record` with `--city` for the city trace. Keep the private logs and Tracy files local. Only aggregate counts and hashes are checked in.
