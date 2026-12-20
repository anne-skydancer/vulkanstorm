<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 37 · Which vertex calculations can move to the GPU?

[Mesh design](35-mesh-pipeline.md) · [Part 1 plan](36-mesh-store-plan.md) · [Machine results](evidence/mesh-vertex.json) · [Runner](proof/mesh_vertex/probe.py)

**The generated geometry passes with two conditions.** Legacy bump needs a private UV1 stream. Draws that share a depth result must also share the same position arithmetic. The existing viewer and the proposed precise vertex function produce different final positions if those policies are mixed. This experiment stops before the mesh store, real content and viewer cutover.

## Comparison

The [CPU harness](proof/mesh_vertex/oracle.py) extracts the complete face writer and its three helpers from Firestorm 7.2.5.81788 (`4ac201fdc56`) and the M5 LOD checkpoint (`1bb36b08dc4`). Both are built with MSVC AVX2 and `/fp:precise`, the configured viewer's math headers and libraries, and the same small [stand-ins](proof/mesh_vertex/oracle.cpp). The script checks source hashes, the working face writer and the configured compiler options. Both writers produced identical logical vertices and indices. Differences in the tail writes to padded storage have no effect on these results.

The configured LLVolume library generates 16 complete faces with 364 vertices and 458 triangles. A box, a twisted hollow tube, two sculpts including a mirror, and four quantized mesh faces exercise all vertex-count remainders modulo four. [The cases](proof/mesh_vertex/cases.py) cross 19 looks with four static placements and two bind shapes. They include a thin 30.5 × 49 × 0.01 m placement at 3,576.234 m, signed nonuniform scales and a deliberately extreme 63.5 km translation. The rigged tests use one to four packed influences and a 110-joint synthetic pose.

[Transform feedback](proof/mesh_vertex/driver.py) on an RTX 5070 Ti, NVIDIA 621.47, used a hidden OpenGL 4.6 core debug context and rasterizer discard. Each path submitted 1,824 commands with one indexed multi-draw. Each index emits a point so the result includes repeated vertices in submission order. A draw record starts at a nonzero base instance. The comparison covers 41,496 logical vertices, 156,636 indexed points and 8,771,616 float lanes per comparison, including structural lanes. Two fresh GL contexts returned identical hashes and counts. Comparisons use the bits, including the sign of zero. Unwritten and non-finite results fail.

| Calculation | Result for these inputs |
|---|---|
| Indices | CPU-rebased indices matched local 16-bit indices plus base vertex. The reference attribute fetch was also checked back against CPU bytes. |
| Static positions, normals, tangents | Exact. Preserve the pairwise sum of the affine transform, the different order of the three direction products and the tangent sign. Both directions use the normal transform. |
| Rigged bind shape | Exact with a separate CPU bind step using the source attributes, bind shape and inverse transpose. |
| Skinning, packed weights | Exact under matching arithmetic across 52,212 indexed rigged points. Both pinned skin functions were exercised with shared palette transport. Checks include displaced normal and tangent endpoints before material normalization. |
| Raw UV, repeat, offset, rotation | Exact. The candidate uses CPU sine and cosine, tests the transform mask per channel and leaves ordinary PBR coordinates for later material transforms. |
| Small animated textures | Exact with the per-face matrix, including material, planar and bump cases. |
| Planar mapping | Exact after spelling out the three products and the two ordered sums. A built-in dot product had changed the low bits. Use the original object attributes even on bind-shaped meshes. |
| Legacy bump | Direct GPU math changed 32,389 of 41,220 indexed UV1.y values. Largest absolute error 0.000003814697265625. An independently computed CPU UV1 restored exact equality. UV0 and the other fields stayed exact. |
| Tint, shine, glow | Both packed values and normalized input attributes matched. The reference reads per-vertex bytes. The candidate reads the placement record through an instanced normalized-byte binding. |
| Main and shadow clip | Exact within each arithmetic policy for both position routes through `gl_Position`. The current split static main path and the 7.2.5 combined main control intentionally differed on all 104,424 static points. Unrigged shadows use CPU-composed matrices. |

Legacy bump uses the CPU's approximate reciprocal square root. A private UV1 costs eight bytes per affected vertex with this layout. It depends on the original tangent frame, scale, texture transform, bump mode, image dimensions and discard, day or night light direction, and any animation. A store must refresh that stream when these inputs change. The instrumentation row, original attributes used for comparisons, and capture stride are fixture layouts. They are unsuitable as production memory budgets.

## Why the passes must change together

The original GLSL permits contraction. [The program builder](proof/mesh_vertex/programs.py) tests that policy separately by retaining precise CPU emulation and relaxing only the former shader steps in a diagnostic copy. The proposed [Slang vertex](proof/mesh_vertex/vertex.slang) and [skin module](proof/mesh_vertex/skin.slang) use precise operations. Their GLSL output gets explicit invariant and precise position declarations. OpenGL and Vulkan SPIR-V validation checks the invariant and NoContraction decorations. Keeping the full four-component product before taking xyz is necessary to protect three of the skinning products in this toolchain.

Comparing the two rounding policies directly changed at least one clip component at 122,374 main and 121,412 shadow points. The largest difference on one eye-space axis was about 0.488 mm for rigged placements and 15.625 mm in the extreme 63.5 km case. These are arithmetic differences. Transform feedback alone cannot establish visible flicker or lost fragments.

**Migration rule.** Keep the approved split world transform. Move every pass that compares against the same depth, including repeated alpha passes, to a shared calculation together. Keep the existing paths intact until a mixed draw can demonstrate equal depth and coverage. For the next offline stage, store bind-shaped vertices once, retain object-space inputs for planar mapping, and make private bump coordinates a versioned exception.

## Failure controls

| Injected fault | Changed lanes |
|---|---|
| Remove precise, keep invariant | Source gate rejected it. A deliberate driver run changed 127,572 UV lanes. |
| Compose the original combined matrix on the GPU | 309,682 combined clip lanes |
| Reverse the sine sign | 138,786 UV lanes |
| Use the position transform for directions | 313,272 normal and 313,272 tangent lanes before view transformation |
| Compile the face writer with /fp:fast | 3,412 position, 23,768 normal, 20,882 tangent and 40,566 UV lanes before indexing |

## Reproduce

From the repository root on Windows run `experiments\llrender\proof\mesh_vertex\probe.cmd`. Use `--record` to replace the checked-in JSON only after both runs agree. The runner needs the existing RelWithDebInfo M1 libraries, VS C++ tools, Python with NumPy, slangc, glslangValidator, spirv-val and spirv-dis. Scratch files stay in `.fixture-tmp/m01`. No viewer, account or captured asset is used.

Three representation differences are deliberate. The old padding vertices are excluded. The texture slot in position.w is no longer a geometric coordinate. The extra selection-only glTF buffer is outside the visible face comparison. The tests cover complete rebuilds with precomputed tangents. [Part 2](39-mesh-store.md) extends the comparison to 2,000 real faces. Partial updates, selection rendering, active-drawable bump rotation, live feed correctness, raster coverage and performance remain open. The two WGL routes tried on this machine both selected NVIDIA. Native Radeon GL and Linux remain untested.
