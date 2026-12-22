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

## Current scope

The OpenGL 4.6 core viewer selects Slang-generated GLSL for the primary
programs. A device can reject a variant, fall back during startup or reuse
a cached binary. Inspect the startup log as well as the table. The viewer
continues to ship the approved GLSL references for recovery.

The ledger counts files, named embedded units and source assembly sites.
Its 666 entries include 245 complete outputs, 58 linked objects or outputs
that require a preamble, 108 Slang sources, three C++ adapters and 252
handwritten GLSL units. Of the 303 generated units, 298 have primary viewer
roles, three serve fallback roles and two are offline. The generator
checks 300 published artifacts. A file can contain multiple named units.
These counts measure different things and give no measure of GPU cost.

| Handwritten GLSL role | Count | When it matters |
| --- | ---: | --- |
| Fallback | 196 | Program retry, incompatible contexts or a specific feature failing admission |
| Preloaded library | 44 | The loader compiles the reference and the generated companion. A missing companion can leave a reference helper linked. |
| CPU and fallback | 1 | CAS constants are also consumed by the CPU. |
| Reference, offline or disabled | 11 | Offline tools, historical sources, inactive eyeball entries and disabled error programs |

The checker rejects a new unassigned route, handwritten active stage,
mixed GLSL body, injected shader or GLSL-derived generated program. Only
the three named host adapters can claim the adapter role. File discovery
and matching a source reference cannot prove that a driver accepted a
program. The loader still handles program assembly, uniform names,
permutations, class selection and varying interfaces. M9 retirement has to
account for the remaining preloads and retries.

## Producer ownership

Sources live under `indra/newview/slang`. The descriptions below name
modules in [scripts/shaders](../scripts/shaders). Use the ledger's input
column to locate the primary Slang file and follow its imports.

| Family | Build modules | Runtime checks |
| --- | --- | --- |
| Screen, UI, post and AA | `build`, `user_interface`, `post`, `post_aa`, `extras` | Copy with and without depth, glow, UI clipping, selections, FXAA, SMAA and CAS |
| World geometry and materials | `world_vertices`, `world_geometry`, `world_helpers`, `materials`, `unlit`, `terrain` | Static and rigged transforms, material permutations, three and four attachments, HUD, skin palettes and terrain |
| Transparent materials | `legacy_alpha`, `material_blend`, `pbr_alpha`, `unlit`, `build` | Sorted and stochastic alpha, opacity, motion collection, history and MSAA lanes |
| Sky, water and clouds | `world_air`, `world_helpers` | Atmospheric helpers shared between stages, water, fog and cloud shadow |
| Local lights | `lamps`, `lamp_programs`, `scalar_lamps`, `caster_coverage` | Fixed and posed casters, worn cutouts, original lens plane, ordered packets, scalar fallback and depth-ordered transmission |
| Deferred and directional light | `lamp_directional`, `lamp_sun`, `lamp_deferred` | Sun and moon, Legacy and Stochastic, SSAO, reflection probes and screen-space reflection |
| Shared shader code | `texture_lookup`, `world_helpers`, `routes` | Generated texture lookup, library handles, palette access and class-specific routes |

`llslangroutes.inl` records 232 stage and library routes in addition
to the existing typed screen, surface and embedded entry points. The
loader resolves the requested class before choosing a diagnostic fallback.
It restores the requested level, features and defines before retrying an
original program. Binary cache keys include the set of available generated
companions. A transient compilation failure must not make a mixed program
look like a successful all-generated link after reload.

## Precision and evidence

Keep the separate model-view and projection operations on both fixed and
skinned positions. The classic avatar also requires precise row products
for its eye-space transform. For the OpenGL UV helper, preserve the
materialized matrix and both products in the established evaluation order.
The offline portable target checks its own precision decorations. Generated
linked GLSL still requires image and transform feedback checks on real
drivers.

Compare generated stages against the approved viewer on each driver.
Firestorm 7.2.5 supplies the inherited scene reference. Local extensions
such as coloured shadows use independent controls. The fixtures cover WGL,
Mesa D3D12 under WSL and software Mesa. WSL D3D12 exercises Microsoft's
translation layer on the host GPU. It leaves native Linux hardware drivers
and cross-vendor qualification open.

The full raw lighting reference has one known undefined read. In
`class3/deferred/screenSpaceReflUtil.glsl` the first reflection ray step
can leave the viewport before assigning `delta`. The software Mesa test
reported one different water pixel. The test records the raw result and
compares separately against a copy initialized to zero in memory. The
shipping reference stays unchanged.

## Linux startup check

Use the packaged viewer and the driver reported by the running GL
context. For the isolated Ubuntu check, the viewer ran on an Xvfb screen
with no TCP listener. A fresh `VULKANSTORM_X64_USER_DIR` and
`VULKANSTORM_USER_DIR` kept the Linux viewer data separate. Setting
`HOME` alone is insufficient on systems where the viewer gets the home
directory from the account database.

The Mesa 26.2.4 D3D12 run on an RTX 5070 Ti initially stopped in
`LLFontFreetype::addGlyphFromFont`. Each new glyph caused a full texture
redefinition followed by a series of strip uploads. The thread waited
inside the driver during `glTexSubImage2D`. An isolated texture test
reproduced the wait. The direct full upload and subrectangle update
returned the expected bytes for RG8 and RGBA8 from 256 to 2048 pixels
per side. The workaround keys on both the D3D12 renderer name and the
Mesa version string. It leaves the native driver policy in place.

At `62113be6d5c`, the default High profile selected shadow detail 1.
The second run used Stochastic with detail 2 and admitted ordered lamps.
The same binary loaded 35 G-buffer programs and showed a visible login
form in both tests. Neither run logged in. Native Linux graphics and an
in-world Linux session remain unqualified. The paired Windows sessions
exercise a different part of the test plan.

`python3 scripts/tests/sdl_renderer.py --packages build-linux-x86_64/packages --require-device`
exercises the device and transfer checks with the packaged SDL libraries.
`python scripts/tests/vertex_upload.py` runs the shared format checks
with WGL on Windows. The context fixtures do not load a viewer profile.

## Before retiring the references

* Check startup, cache hits, reload and failed driver admission. Count
  original program retries separately from compulsory helper preloads.
* Compare movement, avatar attachments, transparent ordering, hair,
  stochastic clouds and the original high-altitude floor on a combined
  build. Keep Legacy modes, frame budgets, lamp controls and batching.
* Continue the object-space mesh work separately. The offline draw-record
  test does not replace the viewer's geometry owner.
* Validate native Linux and device-specific resource limits. Offline
  SPIR-V validation cannot qualify a Vulkan backend.
