# Offline mesh store: plan and cost

This is the plan for the first stage of the [mesh pipeline](35-mesh-pipeline.md#stages). See the [part 1 results](37-mesh-vertex.md) and [part 2 store and real-face results](39-mesh-store.md). This stage changes nothing in the viewer.

## The question it answers

Can the new data and one shared vertex function reproduce every number the old code writes for a face, bit for bit? If not, which faces are exceptions?

Today [`LLFace::getGeometryVolume`](../../indra/newview/llface.cpp#L1298) computes positions, normals, texture coordinates and colours on the CPU and stores the results. The new design keeps the creator's mesh untouched and does that work in the vertex shader. A single different rounding can make a face flicker or vanish, so the stage compares bits, not pictures.

The risky part comes first. The work has two parts, with a stop between them.

## Part 1: can the shader match?

**Run the old function unchanged.** A script copies the function's text from the source at a fixed commit and compiles it against small stand-ins for the objects it reads: face, drawable, texture entry, sky and vertex buffer. No viewer, login or window is needed. The script records the commit and a hash of the text, and refuses to run if the function has changed.

The function's only change in vertex data since Firestorm 7.2.5 is how the last few colours of a buffer are written, so it can stand in for 7.2.5. Compile it with the viewer's own settings, `/fp:precise` and AVX2. The existing [volume probe](proof/volume_probe.py) uses `/fp:fast`, which changes the rounding, so its flags must not be reused.

**Write the new vertex function** in Slang, with one path for each calculation below.

**Compare on the graphics card.** Draw both versions into a transform feedback buffer and compare every float. The inputs are generated prims, sculpts and small meshes, with ordinary, extreme, mirrored and very distant transforms.

| Data | Old calculation | New place | Expected |
|---|---|---|---|
| Indices | Source index plus the face's offset | Source index, `baseVertex` | Same vertices |
| Position, normal, tangent | Object transform on the CPU | Shader | Exact on NVIDIA, as in November |
| Rigged position, normal, tangent | The skin's bind shape on the CPU | Applied once at decode, by the same CPU code | Exact |
| Skinning | [`objectSkinV.glsl`](../../indra/newview/app_settings/shaders/class1/avatar/objectSkinV.glsl) | The same steps in Slang | To be tested |
| Joint weights, untransformed texture coordinates | Copied | Copied | Exact |
| Texture coordinates with repeat, offset and rotation | Two versions, for plain faces and for faces with materials. Both do the same steps in the same order | Shader, sine and cosine from the CPU | Likely exact, to be tested |
| Small animated textures | 4×4 texture matrix | Shader | To be tested |
| Planar mapping | Projection, then the transform | Shader | Most doubtful. The fallback is private coordinates |
| Legacy bump offset | Uses the sun or moon direction | Shader, same direction as input | Doubtful, same fallback |
| Colour, shininess, glow | Stored as bytes | The same bytes in the record | Exact, if the shader uses the card's own byte-to-float values |

Three differences are known and harmless: the old padding vertices, the texture slot hidden in the position's fourth value, and the duplicate buffer for selected glTF faces. They go on the exception list by name.

**Compare final screen positions too**, for the main view and for shadow views. These use [different matrix steps](35-mesh-pipeline.md#positions).

**Prove the test can fail.** Each of these changes must be reported as a difference: `precise` removed, matrices combined on the card, one rotation sign flipped, the wrong normal transform, and the old function compiled with `/fp:fast`.

**Stop and report** the result for each row. If something common cannot match, the design changes before more is written.

## Part 2: the store and real meshes

* **Mesh store:** pages, separate streams, identity by asset, LOD, face and revision, and safe removal after the last reader. It starts from the existing [static arena](core/mesh_arena.h) and [upload ring](gl46/upload_ring.h).
* **Records:** one row for placement and one for look, with a fixed layout checked in C++ and in Slang.
* **Small and large meshes:** instancing from 256 vertices up, vertex pulling below. Both must give the same bits.
* **Real content:** a fixed random sample of 2,000 faces from the mesh files saved for the November decode study. These files stay local and are never committed.
* **Memory check:** adding, replacing and removing meshes leaves no leaked range and never overwrites one in use.

The stage passes when every attribute of every face kind is exact or a named exception, on generated and real meshes, in two runs.

## What it will not prove

* **That the viewer feeds the right values in.** The stand-ins supply the old function's inputs. The next stage checks this in the viewer with live objects.
* **Speed.** No timing is claimed. That belongs to the stage that draws sun shadows.
* **AMD.** The test runs on the built-in Radeon if Windows offers it for OpenGL. If not, AMD stays an open item and blocks nothing until a stage draws on screen.
* **Linux.** The comparison runs on Windows. The viewer's GCC settings also round each operation separately, but this stage does not test them.

## Where it runs

On the owner's PC, like the other tests here. It is a small compile and a short run in a hidden window, with no viewer build, no viewer start and no timing. No CI workflow runs the tests in this folder today, and this plan adds none.

The work happens in its own worktree under `work/` and touches only new files, plus links in this folder's documents. Codex's files stay as they are.

## Size and cost

About 2,000 lines, mostly tests. For scale, the static arena and its test are 394 lines.

The token figures come from 494 coder, 567 auditor and 215 checker runs recorded in this project. They count new text read and written. Rereading its own context comes on top: about 20 million cached tokens for a large coder run, charged at a much lower rate.

| Step | Who | Basis | Tokens |
|---|---|---|---|
| Part 1 | Coder (Sonnet) | A large run: 3 in 4 were smaller | 0.55 million |
| Part 2 | The same coder | The same | 0.55 million |
| Review of both parts | Auditor (Sonnet) | A large run | 0.2 million |
| Fixes after review | Coder | A typical run | 0.2 million |
| Final check | Checker (Haiku) | A typical run | 0.1 million |
| **Total** | | | **1.6 million** |

Earlier estimates in this project ran about 1.8 times too low. So part 1 stops at 0.9 million tokens, finished or not, and reports. Part 2 gets a new figure based on what part 1 really cost, and its own approval.

## Decision

Parts 1 and 2 are complete offline. The store preserves private bump UV1 and the split position calculation. The [real comparison](39-mesh-store.md) names the undefined tangent exception. The next mesh stage compares live records without drawing from them.
