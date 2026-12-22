<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Slang migration ledger

The viewer consumes GLSL. To identify which code to edit, run these from the
repository root. The first command checks the inventory. The second prints
CSV with a source path, provenance, usage, primary input and evidence for
each asset. The final column locates literal references in the viewer's
shader managers, opacity loader and generated tables. Computed paths can
have no literal reference. Both commands use the Python standard library.

```text
python scripts/shaders/coverage_inventory.py --check
python scripts/shaders/coverage_inventory.py
python scripts/tests/test_slang_inventory.py
```

The [source ledger](../scripts/shaders/coverage_inventory.csv) records a
file, a named embedded unit (`file#symbol`) or a runtime injection site.
The [checker](../scripts/shaders/coverage_inventory.py) matches the ledger
against shader files in `indra/` and `scripts/`, all files under the viewer
shader and Slang trees, and shader literals in C/C++ sources under `indra/`.
It recognizes standard GLSL markers in quoted and raw strings. Fragments
assembled at runtime are grouped by adapter file. Generator code, loader
tables containing only paths and strings in offline Python fixtures are
outside the asset counts. New assembly mechanisms need an explicit check.

`active` identifies a viewer path under its admission conditions.
`fallback-only` describes draw selection. A fallback can still compile at
startup and be required for admission. `registered` means a logical filename
appears in the loader or a generated selection table. The highest available
class depends on the requested level and retry path in
`indra/llrender/llshadermgr.cpp` (`LLShaderMgr::loadShaderFile`). These are
static observations. They cannot establish runtime frequency, GPU cost,
permutation coverage or the fraction of a frame running Slang.

## What owns each path

Paths below are relative to `indra/newview/` unless stated. The viewer loader
is [llviewershadermgr.cpp](../indra/newview/llviewershadermgr.cpp).
Generation functions live in [scripts/shaders](../scripts/shaders).

| Family | Authored source and generation | Viewer selection and retained code |
| --- | --- | --- |
| Screen | `slang/copy.slang`, `slang/post/glow.slang` and `fullscreen.slang` feed `build.screen_outputs`. | `loadScreenShader` tries generated stages first. The original interface copy, glow combine and glow luma pairs are fallback-only. FXAA itself remains GLSL. |
| World G-buffer | `slang/world/{pbr,legacy,simple}.slang` share `gbuffer.slang`. `materials.viewer_source` adapts names and bindings. | `loadSurface` admits fragments by attachment count and texture layout. Original simple fragments remain fallbacks. Blended materials still use `materialF.glsl`. The HUD still uses both `pbropaque` stages. |
| World PBR vertices | `slang/world/pbrVertex.slang` imports `position` and `skin`. `world_vertices.py` produces the static and rigged entries. | `loadWorldVertex` handles non-HUD opaque and mask programs. Both use the viewer's UV and tangent helpers. Rigged draws also use its palette helper. Failure retries the original vertex with the generated fragment, then the original pair. |
| Fixed and posed lamps | `lamps.local_outputs` adapts `world/localShadow.slang` and supplies layout-specific varyings. `lamps.caster` and `lamps.outputs` embed `lamp.slang` and `lampWorn.slang` in `llproxyslang.inl` and `llwornslang.inl`. | `loadLampCasters` and `llproxypass.h` (`Device::init`) select these. The sun, moon and detailed fallback retain their own paths. |
| Lamp bridges | `lamps.receiver`, `lamps.contact`, `lamp_packets.outputs` and `lamp_transmission.stages_for_packets` splice Slang functions into GLSL. The packet receiver combines proxy, packet and transmission math with the existing shadow filter and cube adapter. | `loadDirect` tries ordered packets, scalar proxy and standard lighting. `loadTintCasters` handles the two tint writers. `proxyPointV/F` and `packetPointF`, `packetSpotF` are generated **from GLSL**. Their separately linked helpers have different provenance. |
| Stochastic alpha | `build.measure_outputs` embeds the generated pair in `llslangmeasure.inl`. `build.motion_outputs` joins Slang motion math to `slang/world/alphaMotionF.glsl`. | `llalphameasure.cpp` links the pair. `pipeline.cpp` (`resolveAlphaStochasticTemporal`) retains the original current pass. `llstochasticmotion.cpp` (`Opacity::link`) attaches the motion bridge to an existing surface. The original material, coverage and resolve paths still matter. |

`slang-output` means Slang supplies the entry point, including cases with a
viewer adapter. **The inventory counts generated outputs separately from
the helpers and stages that form a complete linked program.**
`mixed-bridge` means the generator combines Slang helpers
with GLSL bodies. `glsl-output` means the generator specializes GLSL. The
`input` column gives one starting point for the generator. See the functions
above for all dependencies. The handwritten adapters under `indra/llrender/`
are `llshadermgr.cpp` (indexed textures), `llpaletteshader.h` (palette
selection) and `lllampclip.h` (original projector plane).

### PBR vertex ownership by target

* **OpenGL viewer.** `pbrStatic.glsl` and `pbrRigged.glsl` retain the
  approved arithmetic for animated texture coordinates and normal-map
  tangents by calling `texture_transform` and `tangent_space_transform` in
  [textureUtilV.glsl](../indra/newview/app_settings/shaders/class1/deferred/textureUtilV.glsl).
  Rigged draws also call `getObjectSkinnedTransform` in
  [objectSkinV.glsl](../indra/newview/app_settings/shaders/class1/avatar/objectSkinV.glsl)
  with the existing pose ring or uniform palette. These handwritten helpers
  are linked by `LLShaderMgr::attachShaderFeatures` even when the generated
  vertex and fragment are admitted. Keeping them preserves the arithmetic
  used for image comparisons with the approved viewer.
* **Vulkan target.** The offline build uses Slang for the UV and tangent
  calculations in `world/pbrVertex.slang` and the palette calculation in
  `world/skin.slang`. Validation of that target covers the compiled shader
  contract. Running the program on a Vulkan device remains separate work.

## Remaining work and acceptance

* Keep the legacy, diffuse, bump and eye vertices separate from the PBR
  migration. The offline `world/geometry.slang` test in
  `scripts/perf/slang_world.py` draws coverage tags from indexed records.
  It does not own world submission.
* Audit shared helpers before converting forward alpha, avatar, HUD, glTF,
  terrain, water, sky, clouds, directional shadows, lighting and post
  passes. The two WindLight atmosphere files marked offline are consumed by
  `scripts/light/gen_atmosphere_scatter_vectors.py`. The `errorV/F` loader
  is disabled. The avatar `eyeballV/F` pair has no identified registration.
  None of these observations justifies deleting a file.
* Add each new asset to the CSV with a reviewed route. Run the inventory,
  the [pinned build and contract checks](slang-renderer.md#generation-and-ci)
  and the affected GPU comparisons. Check the optimized position data flow
  on both targets and the final GLSL adapter. Require separate eye and
  projection products, invariant position and `NoContraction` where the
  precision contract applies. Include high-altitude and oblique views,
  rigged and static poses, coverage, depth and all active attachments.
  For this PBR handoff use `python scripts/tests/renderer_pbr_vertex_gl.py`.
  For portable PBR keep the final KHR texture matrix precise before
  applying it to the UV. The compiler check requires both matrix products
  for each of the four maps to retain `NoContraction` in both targets.
  The linked OpenGL path still uses the original texture helper.
* Exercise failed admission, reload and cache hits. Keep approved shaders,
  batching, budgets and Legacy behavior intact. Compare the integrated
  viewer with its predecessor in a crowd and a build scene, including owner
  inspection. Firestorm 7.2.5 is the inherited visual reference. Use the
  approved viewer for extensions such as coloured lamp shadows. Record CPU
  and GPU timings separately. Inventory checks alone confer no visual or
  performance qualification.
