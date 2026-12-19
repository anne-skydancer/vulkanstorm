<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 7 · What ran and what it establishes

[Design index](README.md) · [Acceptance plan](06-migration.md)

## Result

**Pass for the standalone contracts on Windows x64.** The fixture contains no viewer code and needs no logged-in session. Its graphics target was NVIDIA GeForce RTX 5070 Ti, GL 4.6.0 NVIDIA 621.47 in a core debug context. The same GPU model executed a Vulkan 1.2 compute pipeline. Tools were Slang `2026.17-25-gc7954ebd1`, glslang `16.6.0`, SPIRV-Tools `v2026.4-0-gef96ed76`, MSVC x64 and Python 3.15.2. The [run record](evidence/result.json) includes ABI, artifact hashes and result hashes. A full rerun verifies correctness anew. Timing samples are expected to vary.

| Contract | Observed evidence | Limit |
|---|---|---|
| Scene scheduling and lifetime | Seven CPU tests cover graph order, visibility bits, reuse, rejected graphs, late publication, invalidation of both footprints, blend ordering and cluster overflow. | Simplified Python models with fixed accesses and synthetic inputs. |
| Native frame plan | The C++ tests passed for requested outputs, typed dependencies, explicit ordering, pruning and invalid graphs. The GPU produced byte-identical depth with and without visibility resolution. | Whole resources and a single submission owner. Only the point-shadow workload executes through this compiler. |
| Oracle guard | Three tests cover malformed or substituted pairs, one changed alpha byte and rejection of enabled or undeclared shadow extensions. | Synthetic pairs. Actual matched Firestorm and candidate captures remain outstanding. |
| Independent shadow extensions | [Transmission tests](evidence/transmission.json) exercise the plant edge, hidden pane and a bulb inside a shade. The [representation checks](evidence/opacity-models.json) run with the CPU contracts. | Theory and synthetic GL fixtures. Firestorm has no reference image for either extension. |
| Shader source | Four Slang entries emitted GLSL 460 and direct SPIR-V 1.5. Both targets' reflection passed. A deliberately broken command offset was rejected. glslang, spirv-val and real GL compile/link passed. | Small supported subset. No general shader translator, production variants or matrix-layout proof. |
| Compute → raster | 360 indirect records across 30 pages, 168 accepted with nonzero instances, signed base vertex and per-instance page selector. | Conservative quad-plane test. No production spatial index, dynamic allocator or material system. |
| D32F raster | 122,880/122,880 texels within absolute tolerance 10⁻⁷. Worst error 1.969 × 10⁻⁹. | Analytic planar walls with a procedural asymmetric cutout. |
| Visibility | 17,506/17,506 CPU and GPU query tuples identical. Includes 18,768 cross-face taps, 27,375 parent taps, 11,511 missing taps, 75,832 occluded taps and 3,346 fractional filter results. | Counts overlap. Fixed 3×3 PCF and deterministic table. No claim for production bias or complex animated geometry. |
| Draw equivalence | Both indirect paths produced byte-identical commands, depths and results. The output digests remained stable across five launches. | One driver, one fixed data set, comparison readbacks after the timed region. |
| Portable command ABI | Vulkan's direct SPIR-V implementation generated all 7,200 command bytes identically to GL. All four Vulkan modules passed validation. | Only command preparation executed on Vulkan. No Vulkan rasterization, sampling, presentation or ash integration. |

### How the independent check works

[The fixture generator](proof/vectors.py) constructs twelve indexed half-walls against six planes at distances 2, 2.5, 3, 3.5, 4 and 4.5 from the light. The asymmetric hole crosses a page boundary. It uses a basis table, dot products and ray/plane distance for the CPU answer. The shader uses signed dominant axes, homogeneous clipping, projected reverse depth and actual texture loads. Each face has four 64² fine pages forming 128² and one 64² root. A permutation scrambles all 30 storage layers. Poisoned entries include a bad layer, wrong owner, obsolete light or caster revision and bad parent.

[GL execution](proof/probe.cpp) uses DSA, immutable buffers, vertex binding divisors, compute-written indexed draws, a command barrier, page-local depth attachments, generated vertex and fragment shaders, and a compute lookup pass. The verifier checks the entire physical depth array and each tuple of face, blocked, coarse and absent tap counts. Near, far, tie and seam cases are included. A buffer-update barrier and fence precede CPU readback. The debug callback fails on API errors, undefined behavior or high-severity reports.

[The Vulkan test](proof/compute_vk.cpp) consumes the same vertex bytes, binds the two used storage buffers at set zero, dispatches identical work, issues a compute-write to host-read dependency and waits for completion before reading coherent memory. Its output SHA-256 equals the GL command digest `7e9f381ad51c4e796ebf4e87df21f6073ff8a3c219cd279c6bc7c89730cf99af`.

## Deferred local lighting on the new device

Run from the checkout root on Windows x64 with Python and NumPy, MSVC, the Vulkan SDK, Slang and the Khronos GL headers. The page comparison additionally uses clang++. The pinned Git objects must be available locally. These runs need no account or viewer. The first command writes `.fixture-tmp/m01/deferred.json`. The second prints its results. Recording new checked-in evidence is a separate operation.

```powershell
python -B experiments/llrender/proof/deferred_test.py
python -B experiments/llrender/proof/page_fbo.py
```

### Reference boundary

The [adapter](proof/light_subjects.py) assembles the class 3 fragments, class 1 support functions and injected G-buffer definitions from Firestorm 7.2.5.81788 at `4ac201fdc56127de27de34567286885f4e75d194`. The test uses a synthetic fullscreen triangle, coalesces shared declarations and omits the unused atmosphere and water tail. No upstream shader text is checked in by this test. The [manifest](evidence/deferred.json) identifies 19 fragment variants, compiler outputs, inputs, readbacks and driver.

The [replacement](shaders/deferred.slang) imports a [material module](shaders/local_response.slang). Generic dispatch specializes the surface response for PBR and legacy inputs. A single uniform block selects the light mode and active count. Slang generates GLSL 460 and SPIR-V from the same entry points. For the non-indexed triangle with first vertex zero, the GL adapter translates the emitted vertex-index expression to `gl_VertexID` before validation. Check both targets' binding lists, run glslang and spirv-val, then validate the live GL block size, slot and seven distinct sampler bindings before publishing the program. SPIR-V validation here does not execute the lighting pass on Vulkan.

The [native harness](proof/deferred.cpp) supplies identical eye-space transforms, conventional GL depth, surface channels, highlight table, projected RGBA image and two scalar shadow channels. It poisons state on alternating draws. Use an RGBA32F clear of −1 to distinguish a discarded fragment from zero radiance. Check every channel and every pixel, including black, discarded, near-plane, grazing, glossy and mixed-material cases. Both independent shadow extensions stay disabled.

| Family | 64 × 48 images | Largest absolute linear RGB error |
|---|---:|---:|
| Single point | 23 | 0.00003326 |
| Batched point, including 1 through 16 | 57 | 0.00003326 |
| Projector | 47 | 0.00009692 |
| Fullscreen projector | 47 | 0.00009692 |

**534,528 pixels, 52,032 discards, zero coverage or colour failures.** Three reference runs had identical bytes. Coherent and explicitly flushed candidate outputs also agreed byte for byte. Repeat noise was zero. For independent arithmetic the test allows `2^-16 + 2^-13 × abs(reference)` per colour channel. This engineering allowance covers floating-point expression order and filtered texture coordinates. It is separate from noise and applies only to this fixture. The 99th percentile absolute error was 0.000000358. The largest error was red at (46,31) in the bright legacy projector. Eight held-out cases with rotated projection, changed depth and an offset light passed the frozen bound with a maximum of 0.000000596. Deliberately changing attenuation, shadow slot, projection, the last light or clipping broke 1,766 to 3,072 pixels per control.

**Composition.** Upload the seven inputs once. Accumulate a point, a 16-light batch and two differently projected spots on the same mixed-material target. Only the last draw packs a readback. The reference matched the ordered sum of its isolated fragment outputs exactly after zeroing discarded contributions. Peak radiance was 1.611676. The candidate's maximum absolute error was 0.00000811. The device tracked three cross-submission dependencies on the destination.

All projector textures here have one level. Variable mip selection, focus blur, actual geometry coverage, eligibility and slot history, the G-buffer producer, scene presentation and in-world frame time remain open.

### Lifetime, transfer and dependency tests

The [device tests](proof/device_test.cpp) exercise both mapping modes, program interface rejection with the prior program retained, wrong thread and epoch, duplicate retirement, feedback, uninitialized data, rejected bindings, slot exhaustion, resize during use, pack tickets, teardown and an injected reset. An injected pending fence proves one zero-timeout call returns pending with no progress. The [physical planner](core/resource_plan.h) is exercised by live uploads, sampling, destination writes and pack copies. Each candidate comparison run retired 183 objects and recorded 2,768 cross-submission edges. Requested storage peaked at 25,706,496 bytes, including three 8 MiB upload slots.

The [Vulkan test](proof/vk_sync_test.cpp) used two submissions to update four D32 layers, rewrite two, reuse transfer storage and verify 512 depth values per adapter. Both the RTX 5070 Ti and AMD Radeon Graphics passed with Khronos synchronization validation enabled. The sampled-to-depth transition, shader storage, indirect consumption and colour accumulation masks have metadata tests. That test uses dynamic rendering clears and copies. The separate replay below executes the lighting shaders.

### Headless lighting on the two local GPUs

The [runner](proof/headless_test.py) keeps reference capture separate from replay. On the original machine, `--capture` builds the pinned Firestorm subjects in scratch space with WGL and checks the renderer, driver, assembly, inputs and output digest against [the original measurement](evidence/deferred.json). It stores 8,552,448 bytes of synthetic linear RGBA32F under `.fixture-tmp/m01/headless-lights/firestorm.rgba32f`. An unrecognized reference fails before replacing this file.

```powershell
python -B experiments/llrender/proof/headless_test.py --capture
python -B experiments/llrender/proof/headless_test.py
```

The second command requires no GL context, window, presentation surface, display change or viewer login. The [Vulkan 1.3 runner](proof/headless.cpp) uses the same Slang entry points, the physical planner and synchronization2. It creates a separate process and private output directory per repetition. The selected adapter reports its vendor, device, type, name and driver again after rendering. Requesting `--gpu amd` or `--gpu nvidia` fails if that vendor is absent. The unfiltered run reports the available adapters from these two vendors. Results and raw images remain under `.fixture-tmp/m01/headless-lights`.

The [first comparison](evidence/headless-before.json) found 14 Radeon colour failures across three pixel locations. Four smooth PBR highlights and two bright projector samples changed with the interpolation of screen coordinates. The remaining eight cases shared the ninth light in batches of 9 through 16. Its legacy lookup landed within a few millionths of a texel boundary. The experimental shader now derives the screen coordinates from the fragment centre and computes the legacy lookup projection before dividing by the half-vector length. Both devices use the same code. The reference bytes and comparison thresholds stayed fixed.

| Backend and device | Coverage failures | Colour failures | Largest absolute error |
|---|---:|---:|---:|
| Vulkan, RTX 5070 Ti | 0 | 0 | 0.000931 |
| Vulkan, integrated Radeon Graphics | 0 | 0 | 0.000270 |
| OpenGL 4.6, RTX 5070 Ti | 0 | 0 | 0.00009692 |

Each route compared 174 images and 534,528 pixels. [Both Vulkan outputs](evidence/headless.json) repeated exactly on their respective devices with Khronos synchronization validation enabled. The [new OpenGL run](evidence/headless-gl.json) also retained the accumulation result and passed all controls. The largest Vulkan differences were in HDR highlights, where the relative component of the original bound matters. The replay waits for each image to verify output and provides no performance estimate.

Only the NVIDIA display was attached. The active WGL implementation exposed no AMD GPU association extension. This qualifies the Radeon Vulkan path for the tested lighting inputs. Native Radeon OpenGL, full scene coverage and in-world behaviour remain unmeasured.

### Three-slot ring

The [benchmark](proof/ring_bench.cpp) uses 512 submissions per mode, 256 indirect indexed commands, four instances per command and nonzero base instances. Each command reads a new uniform record and an instanced integer attribute. The framebuffer retains a different row for every submission, including the 64 warmups. There is one final validation read. Four trials reverse mode order in pairs.

| Publication | Validated pixels per trial | Median CPU per submission | Median GPU per submission |
|---|---:|---:|---:|
| Persistent coherent | 524,288 | 8.5–9.0 µs | 3.616 µs |
| Explicit flush and uniform barrier | 524,288 | 8.7–9.2 µs | 4.832 µs |

The flush-only control failed every expected pixel in the four recorded trials. Rows retained stale or unwritten values. The observed correction is a consumer barrier after the explicit flush. This is a driver and workload observation. Keep the control even if another driver passes without it. Both protected modes validated all 4,194,304 pixels combined.

Zero-timeout polls returned both ready and pending. The longest recorded poll group was 31.5 µs including deletion of completed fences. Only a full ring waited for reuse. Maximum pressure wait in these four trials was 214.9 µs. An earlier run during development showed individual waits near 15 ms. The median misses this tail. Retain the distribution and measure under streaming load before choosing a viewer-sized ring. GPU timestamps include publication, binding and the draw. CPU times include polls, waits, submission and flush. Neither measures viewer FPS.

### Physical page targets

The [native comparison](proof/page_fbo.cpp) times the complete resident page workload including reset, raster, publication, barriers and 262,144 receiver lookups. The [paired trials](proof/page_fbo.py) test reattaching a depth layer, binding an existing per-layer FBO and selecting the layer in the vertex stage. Each workload uses 96 balanced rounds after warmup and 16 submissions per timer. Setup, planning, uploads, draining before a block and readback are excluded.

| Pages rewritten | Reattach median | Precreated median | Layered median |
|---|---:|---:|---:|
| 30 | 152.203 µs | 153.616 µs | 81.867 µs |
| 5 | 93.217 µs | 93.032 µs | 80.564 µs |

The [page writer](proof/page_build.py) already owned one FBO per physical layer. Its automatic mode now chooses layered submission when supported and otherwise uses those targets. Explicit routes remain available. [Results](evidence/page-fbo.json) agree exactly on depth, table, counts, receiver output and sorted depth/tint pairs. Two atomic writes may exchange raw slot order. Single-sheet bytes matched. Rotating the physical FBO mapping changed depth while leaving the table intact. These timings support the layered path on this GPU. Precreation alone showed no consistent GPU advantage.

## Depth agreement at high altitude

**The floor wedge can be produced with every light and shadow pass absent.** The [GL test](proof/floor.cpp) draws an opaque floor of 20 × 25 tiles and one 30.5 × 49 m tint quad. White means the sheet was rejected. Half intensity means the sheet passed. Both surfaces cover the central 128 × 80 measurement area in a 384 × 256 target. There is no texture, temporal history, polygon offset or multisampling. The sheet attenuates destination color with alpha 0.5 and depth writes disabled. A separate unconditional draw reads its depth. The actual blend outcome and independently read depth order agreed at every sampled pixel.

The synthetic camera orbits a point 7.25 m away with a 60° vertical field of view and 0.1–256 m clip range. Use 20°, 35°, 45°, 55°, 58°, 68°, 75° and 85° inclinations at azimuths 0°, 23° and 61°. These angles test a hypothesis. They are not a reconstruction of club cameras. The synthetic floor height is 3576.234375 m. The separations are multiples of 1/4096 m, representable at this height. The object's reported height interval cannot determine the separation between the actual surfaces.

### Independent geometry control

[Slang](proof/floor.slang) emits GLSL 460 for [precombined](evidence/glsl/combined.glsl) and [two-step](evidence/glsl/separated.glsl) vertices plus a [constant fragment](evidence/glsl/overlay.glsl). GL renders the trials. The runner also validates SPIR-V, reflection and binding layout. Each table entry below is a **rejection count out of 245,760**. A hidden sheet should be rejected everywhere. A front sheet should be rejected nowhere.

| Transform and depth | 0.977 mm behind | Coincident | 0.244 mm in front | 0.977 mm in front | 3.906 mm in front |
|---|---:|---:|---:|---:|---:|
| Precombined, Z = 0, D24 | 245,760 | 76,334 | 219 | 0 | 0 |
| Precombined, high, D24 | 179,599 | 130,793 | 117,927 | 98,614 | 22,333 |
| View then projection, high, D24 | 245,760 | 56,189 | 126 | 0 | 0 |
| Nearby origin, view then projection, D24 | 245,760 | 42,848 | 0 | 0 | 0 |
| Nearby origin, view then projection, reversed D32F | 245,760 | 149,075 | 0 | 0 | 0 |

The [600 trials](evidence/floor.json) and [per-view rows](evidence/floor.csv) isolate the effect of translation, operation order and depth format. The absolute trials use horizontal centre (128,128). Rebased geometry and the camera use the same local origin at the target. D24 uses forward depth and LEQUAL. Reversed D32F uses zero-to-one clip depth and GEQUAL. Positive deltas denote rejection. D24 deltas are depth codes and reversed D32F deltas count adjacent positive float representations. Their magnitudes are not comparable. No method establishes ordering for exactly coincident surfaces with different triangulations.

### Isolated viewer vertex programs

With `--check-inventory`, the [test harness](proof/floor.py) also feeds the pinned Firestorm and current M1 vertex files to a separate comparison invocation. It supplies a GLSL version directive, the corresponding texture utility functions where needed, a position attribute, matrix uniforms and the same test fragment. It loads external code only as test inputs in the temporary directory. The clean-room Slang paths above use no viewer shader code. The compared input hashes also matched the extracted signed distribution and staged M1 files after newline normalization.

Each run pairs `pbropaqueV` with `pbralphaV`, `alphaV` or `materialV`. All three pairings gave the same counts within each build. The [720 comparisons](evidence/floor-vertices.json) and [per-view rows](evidence/floor-vertices.csv) cover the default static vertex branches. At the 0.977 mm front gap, each original pair lost **99,289** samples and each corrected pair lost **zero**. At the same separation behind the floor, the original pairs leaked **64,813** samples each and M1 leaked zero. At 0.244 mm in front, M1 lost **127** samples in one of 24 views. The remaining M1 paths still use absolute input positions. The redesign should preserve a nearby origin from extraction onward.

For a concrete sign change, at 23° azimuth and 0.977 mm front separation the Firestorm stages rejected 6,122, 0 and 2,776 of 10,240 samples at 55°, 58° and 68°. M1 rejected zero at all three angles. A pose label in the reported dump does not identify a pose in this synthetic experiment. The trial does not recreate material shading, camera jitter, stochastic alpha, the draw pool or the full viewer. No frame-rate or in-world parity conclusion follows.

## Fixed receivers during camera motion

The [09:26:21 video analysis](08-observations.md) motivated an independent test of the proposed virtual shadow maps. The existing viewer did not run either shader below. The test asks whether **reconstructing a fixed point from different views can change its shadow visibility while the light and shadow depth stay fixed**.

The [generator](proof/receiver.py) uses 24 azimuths, with synthetic inclinations of 10°, 30°, 50°, 70°, a hold and the reverse sequence for each of the six face-local planes. For each pose it projects four receiver positions, rounds the normalized screen coordinates and reversed depth to binary32, and reconstructs the light-relative position. The host models selected rounding steps. It does not rasterize camera pixels or replay measured poses. Only the point-shadow raster and lookup execute on GL.

Both programs received byte-identical input queries, page tables and D32F depth on the RTX 5070 Ti. Each ran 4,608 reconstructed queries, 14,418 corner queries and a deliberately stale owner. The [record](evidence/receiver.json) includes the hashes. Every repeated pose gave the same output in its own filter. The maximum reconstruction error was 0.00001090 face texels on either axis.

| Result | Discrete 3 × 3 control | Fractionally weighted control |
|---|---|---|
| Range of visibility at a fixed opening edge, maximum minus minimum | 0.333333 | 0.00000510 |
| Depth comparisons per valid query | 9 | 9, 12 or 16 |
| GPU median / p95, µs for 19,027 queries | 7.136 / 7.680 | 8.896 / 9.312 |
| Invalid owner | Nine missing taps | All 16 taps rejected before texture load |

The discrete control gave the expected result in 3,456 wall, opening and partially covered samples. On the exact boundary, 828 queries blocked three taps and 324 blocked six. Both answers obey its integer addressing rules. A tiny change in the reconstructed position can move an entire column of taps. The previous integer correctness test therefore missed a stability problem.

The new [Slang kernel](proof/weighted.slang) runs as [GLSL 460](evidence/glsl/weighted.glsl). It integrates the visible fraction over the shifted footprint as described in [chapter 5](05-point-shadows.md). An independent check computes the area of intersection between the 3 × 3 footprint and the rectangular opening. The worst absolute error across 19,026 valid queries was 0.00000110. This includes sweeps at eighth-texel spacing through opening corners, a page boundary and the vicinity of cube corners. The first implementation subtracted a rounded blocked fraction from one, giving values down to −0.0000001134. Direct accumulation of visible weights and a final clamp passed the range check.

These are separate processes with 96 GPU resolve samples each on the multi-draw path. The 1.760 µs difference between medians applies to this fixture only. Each program also reproduced its own results on the single-draw path. Reflection, GLSL and direct SPIR-V validation passed for the new entry. Only GL executed the weighted lookup. Its diagnostic result is face, float visibility bits, texture loads and rejected taps. Reject any result with missing support. This test assumes fully resident fine pages and a constant receiver radius. It leaves fallback transitions, sloped receivers, arbitrary geometry and production cost open. The ray directions near cube corners encounter solid walls on both sides. A silhouette spanning a face seam still needs a separate control.

## Paired performance experiment

Each trial forces all 30 pages to redraw. The single path issues 360 `glDrawElementsIndirect` calls. The multi path issues 30 `glMultiDrawElementsIndirect` calls with 12 records each. Both include the same preparation, clears, FBO changes and resolve. Each process runs 12 warm-ups per mode, then 96 pairs alternating order. CPU wall time surrounds submission, including instrumentation and possible driver waits. GL timestamps bracket each pass. Readbacks, uploads of initial inputs, compilation and presentation are outside the timed interval.

**All times below are microseconds.** Values shown as single / multi. Paired saving is the median of single minus multi within each pair, measured separately from the per-mode medians.

| Process and raw samples | CPU median | GPU median | GPU p95 | Paired CPU saving | Paired GPU saving |
|---|---:|---:|---:|---:|---:|
| [1](evidence/times.csv) | 88.45 / 54.80 | 84.080 / 81.808 | 91.040 / 87.328 | 33.55 | 2.208 |
| [2](evidence/times-2.csv) | 89.10 / 55.45 | 84.432 / 82.176 | 92.000 / 87.936 | 33.80 | 1.872 |
| [3](evidence/times-3.csv) | 89.55 / 55.40 | 84.912 / 82.144 | 114.464 / 88.992 | 34.10 | 2.384 |
| [4](evidence/times-4.csv) | 89.10 / 54.95 | 84.560 / 82.096 | 91.648 / 87.840 | 33.85 | 2.400 |
| [5](evidence/times-5.csv) | 90.75 / 55.75 | 84.144 / 82.144 | 93.824 / 90.976 | 34.60 | 2.064 |

The [series](evidence/series.json) shows lower CPU submission time in 456/480 and lower GPU time in 363/480 pairs. **The CPU result supports grouping eligible commands.** Both modes use the native compiler. The comparison measures submission strategy, not the compiler's cost. The earlier fixed-sequence prototype had inconsistent GPU tails. These five launches favor batching at p95 but do not explain the earlier variability. Repeat with randomized balanced blocks and frame limits before attributing tail cost. The shadow controller must also budget caster discovery, state changes, real geometry, invalidation and filtering.

These are isolated fixture costs. A reciprocal fps conversion would misrepresent them as complete frames. This study changes zero viewer passes and has no viewer frame-rate delta or in-world qualification.

## Reproduce

From the checkout root in PowerShell, the base run builds a native plan test and two standalone GPU fixtures. It also checks the deterministic many-light scheduling results. No saved credentials, profile, installer or admin step is needed.

```powershell
python -B experiments/llrender/proof/run.py
```

The runner requires Python 3.10+, MSVC x64 with Windows SDK, Khronos GL extension headers including KHR dependencies, and the Vulkan SDK with `slangc`, `glslangValidator`, `spirv-val` and `spirv-dis` on PATH. The GPU must support GL 4.6 core debug and Vulkan 1.2 compute with a host-coherent test allocation. The tested include root is `build-vc180-64\packages\include`. Override it with `RENDER_GL_INCLUDE` and the Visual Studio environment script with `RENDER_VCVARS` if necessary. Add `--check-inventory` to rescan the reference and development trees when the pinned Git objects and Firestorm tag are available. The [distribution check](01-oracle.md) independently verifies the signed package identity.

The full run creates a fresh `.fixture-tmp\render46-*` directory and prints it. Default runs preserve the delivered evidence. `--record` explicitly replaces measurement and generated shader artifacts after success. Update the narrative if recording new measurements. The historical shader labels are included in the bundle and the runner never opens the user's logs. To run the models and comparator tests alone, use `python -B proof/run.py --models-only` from the experiment directory.

The independent lamp and point-light extensions use NumPy and the repository's Windows WGL helper. All three commands compile Slang to GLSL 460 and SPIR-V, validate bindings and execute on GL. Both page tests run the core paths on every device and also exercise vertex-selected layers when supported.

```powershell
python -B experiments/llrender/proof/transmission_test.py
python -B experiments/llrender/proof/page_build_test.py
python -B experiments/llrender/proof/page_split_test.py
```

The [motion test](proof/page_build_test.py) separates attachment validation, receiver results and timing. It checks both against an analytic reference and against a complete redraw. `--record` on this script replaces [page-build.json](evidence/page-build.json) only after success. The [session analysis](proof/motion_cost.py) is separate. Its positional argument is the local folder containing the original closed four-site observation. It verifies the executable, shader identifiers and packet hashes before checking the anonymous summary. It requires the private recording and never runs as part of the portable tests.

The [split test](proof/page_split_test.py) compares independent static and moving pages to the combined walk, rerunning the full-redraw checks before timing. The [room replay](proof/page_replay.py) requires three private packet directories in capture order, the two floor sessions followed by the avatar session. It checks all 51 packets including startup. Only aggregate values and digests belong in the repository.

### Reproduce room extraction and playback

These tests need the existing M1 build and its local avatar assets, Python with NumPy, Pillow and Tk, and the same compiler and GPU tools as the page tests. The native [producer test](proof/volume_probe.py) uses the configured viewer libraries. The subsequent [renderer](proof/room_gpu.py) uses its own GL context. Run from the checkout root in PowerShell.

```powershell
$proof = 'experiments/llrender/proof'
& "$proof/room_fixture.cmd"
& "$proof/mesh_order.cmd"
& "$proof/swatch_test.cmd"
python -B "$proof/whole_compile.py"
& "$proof/whole_mask_test.cmd"
python -B "$proof/whole_report_test.py"
python -B "$proof/whole_events_test.py"
python -B "$proof/whole_report.py" .fixture-tmp/m01/whole-mask/whole.bin .fixture-tmp/m01/whole-mask/fixture-report
$env:TEMP = (Resolve-Path .fixture-tmp/m01).Path
$env:TMP = $env:TEMP
python -B "$proof/room_test.py" --pressure
& "$proof/volume_probe.cmd"
python -B "$proof/room_bench.py"
python -B "$proof/room_replay.py" .fixture-tmp/m01/room-proof .fixture-tmp/m01/room-sequence --width 960 --height 540 --yaw 0 -12 12 --pivot 4
& "$proof/room-view.cmd" --demo
```

The [nine-sample test](proof/room_test.py) writes private local fixtures under `.fixture-tmp/m01/room-proof`. The optional `--pressure` case needs about 425 MB of additional temporary space. The sequence command makes three views per pose. For a captured room supply its folder and a different private output folder. Use `--sample` to hold one pose, `--no-points` for a lighting control, and `--offset` in metres forward, left and up. Yaw and pitch are degrees. The pivot distance is in metres. Only explicit `--record` runs of the three tests replace the aggregate evidence.

The following build uses [room.targets](proof/room.targets) with an already built and staged M1 dependency tree. Verify the two isolated starts before pinning another binary. The last command checks the launch identities without signing in.

```powershell
$props = (Resolve-Path "$proof/room.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$proof/observe.py" --room --avatar --runs 2 --burst 2
$starts = Get-ChildItem reports/llrender/observations -Directory -Filter '*-room-login' | Sort-Object Name | Select-Object -Last 1
python -B "$proof/room_capture.py" --qualify-starts $starts.FullName
& "$proof/room-capture.cmd" --check-only
```

Keep the [attended room session](08-observations.md#room-capture-and-independent-replay) separate from the automatic login-screen tests. After shutdown the launcher calls the same analysis available through `room_capture.py --analyse <private-session-folder>`.

For the first attended series use `python -B "$proof/room_study.py" $session` and `python -B "$proof/room_lighting.py" $session` with the private session folder. The latter requires the old joint trace. For a full-avatar session, `python -B "$proof/whole_report.py" "$session/packets/whole.bin" "$session/whole"` regenerates the private per-display report and maps without replaying geometry.

The [upload comparison](evidence/room-uploads.json) reads the original and shared replays of the first series. The [walk summary](evidence/whole-avatar.json) uses the later full-avatar session. The last command draws a private map of the widest same-pose difference and both time series. It needs Segoe UI or DejaVu Sans. No owner sign-in is required for these checks.

```powershell
python -B "$proof/room_study.py" --uploads
$walk = 'reports/llrender/observations/20261218-183044-room'
python -B "$proof/whole_events.py" $walk
python -B "$proof/whole_study.py" $walk
python -B "$proof/whole_plot.py" $walk
```

### Reproduce current-pose scheduling

The bounded and exhaustive viewer build instructions in this section describe the archived diagnostics. Their launch flags apply to those pinned binaries. Preserve those binaries when building a new candidate. The [current quality viewer](09-point-quality.md#ordinary-launch-and-shadow-coverage) selects full current-pose shadows on OpenGL 4.6 even on a direct launch.

Use the [native scheduler](proof/schedule_test.cpp) for publication and rollback under pressure. The [demand replay](proof/schedule_demand.py) infers the camera-followed avatar from captured bounds. Results for its nine late censuses describe estimated incident energy. Actual shading, caster loads from other avatars and the time cap are outside that proxy. The [Slang root-face probe](proof/schedule_gpu.py) uses GL 4.6 and GL_ARB_shader_viewport_layer_array. The staged scheduler target has a separate executable and symbols.

```powershell
$proof = 'experiments/llrender/proof'
$walk = 'reports/llrender/observations/20261218-183044-room'
& "$proof/schedule_test.cmd"
python -B "$proof/schedule_walk_test.py"
python -B "$proof/schedule_demand.py" $walk
python -B "$proof/schedule_triangles.py" $walk
python -B "$proof/triangle_replay.py" $walk
python -B "$proof/schedule_gpu.py"
python -B "$proof/triangle_cost.py"
$props = (Resolve-Path "$proof/schedule.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$proof/observe.py" --pose --runs 2 --burst 2
$starts = Get-ChildItem reports/llrender/observations -Directory -Filter '*-pose-login' | Sort-Object Name | Select-Object -Last 1
python -B "$proof/schedule_capture.py" --qualify-starts $starts.FullName
& "$proof/schedule-capture.cmd" --check-only
```

The [attended launcher](proof/schedule-capture.cmd) sets `VKSTORM_SCHEDULE=1` on the isolated GL 4.6 viewer with a fresh profile and manual sign-in. The archived pose executable required that flag to enable the bounded scheduler. For the first 100 seconds from the first main display, it compares the complete visible silhouette against private redraws, including admitted faces. It then drains the readback ring and releases the private targets. The timing phase retains per-display counters, camera clocks, light layouts and asynchronous GPU timestamps. There are no geometry snapshots in either phase. The [walk analysis](proof/schedule_walk.py) validates the streams, separates timing and measurement, and excludes the first five timing displays. Its moving subset uses a camera translation rate of at least 0.30 m/s. Keep the profile, exact frame logs, maps and raw pixels in the ignored local session directory.

### Reproduce exhaustive shadow coverage

The second executable keeps the entire walk in measurement mode. The [qualification reader](proof/complete_walk.py) checks raw per-display visibility against the scheduler ledger. It reports empty startup displays separately and fails on missing coverage, stale flags, timed or count-based omissions, a failed group, inconsistent caster counts, a skipped lamp or a paired opaque difference greater than 0.01 linear luminance. Exact half-precision differences are reported separately. A usable observation must include visible, moving and rear comparisons. Different routes in a busy region are expected. Pairing is by display within the same walk.

```powershell
$proof = 'experiments/llrender/proof'
& "$proof/schedule_test.cmd"
python -B "$proof/complete_walk_test.py"
$props = (Resolve-Path "$proof/complete.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
python -B "$proof/observe.py" --complete --runs 2 --burst 2
$starts = Get-ChildItem reports/llrender/observations -Directory -Filter '*-complete-login' | Sort-Object Name | Select-Object -Last 1
python -B "$proof/schedule_capture.py" --complete --qualify-starts $starts.FullName
& "$proof/complete-capture.cmd" --check-only
```

The [attended wrapper](proof/complete-capture.cmd) sets `VKSTORM_SCHEDULE=2` in the child environment. The [startup record](evidence/complete-startup.json) binds it to the prior viewer, source and staged shaders and both isolated starts. Allow the avatar and room to finish loading, then walk any available route with the avatar visible from behind. The capture has no time-based switch. It retains up to 32,768 main displays. Aggregate counts in 30-second windows from the first main cull keep loading, travel and occlusion visible without assuming a fixed loading time. Exit normally to drain the GPU queries and save the comparison. Automatic analysis and the full-body map stay in the local session folder. Treat this as a correctness run only.

For the [recorded walk](08-observations.md#exhaustive-avatar-walk), the first command below writes its full report and returns failure for the unpaired final repeat. The second checks the stable-mask motion counts and compares the two final masks by pixel address. It uses the saved report under the same private session. Leave the failure visible.

```powershell
$walk = 'reports/llrender/observations/20261218-190745-complete'
python -B experiments/llrender/proof/complete_walk.py $walk --output "$walk/comparison.json"
python -B experiments/llrender/proof/complete_motion.py $walk
```

### Reproduce the venue shadow tests

The [layout audit](proof/venue_layouts.py) checks the light submissions against the main display clocks. The [seam test](proof/venue_seam.py) uses the viewer's filter in a standalone GL context and retains the original Firestorm projection checks. The [publication model](proof/venue_publication.py) tests missing and stale faces independently of the GL results. These commands use the closed capture with no sign-in.

```powershell
$walk = 'reports/llrender/observations/20261218-190745-complete'
$proof = 'experiments/llrender/proof'
python -B "$proof/venue_layouts.py" $walk
python -B "$proof/venue_seam.py" "$walk/packets/layouts.bin"
python -B "$proof/venue_publication.py" $walk
```

## Cutout shadow pass

The [offscreen comparison](proof/shadow_mask_test.py) loads the unmodified fragment files from the exact Firestorm 7.2.5.81788 Git commit. It provides a version header, a single-image implementation of the generated classic lookup and the original fullbright permutation. The test vertex stage links Firestorm varyings by name and the [Slang fragment](proof/shadow_mask.slang) by location. Both see identical UVs, vertex colours, cutoff and depth. Only a D32F attachment is active. No viewer shaders are installed or edited.

The fixture uses 256 × 64 RGBA8 inputs, every 8-bit alpha value, nearest and bilinear sampling, two depths, constant and interpolated opacity, seven cutoffs and values immediately below and at the observed 0.88 boundary. Recompile and run the reference three times first. Reject unstable output, trivial coverage or nonfinite depth. Require exact bytes for each candidate and require a one-code cutoff shift to produce a difference. All three [measured cases](evidence/shadow-mask.json) passed on the RTX 5070 Ti.

| Fragment variant | Depth samples | Writes | Different | Changed by cutoff shift |
|---|---:|---:|---:|---:|
| PBR | 1,376,256 | 411,477 | 0 | 4,354 |
| Classic | 1,376,256 | 15,473 | 0 | 372 |
| Classic fullbright | 1,376,256 | 71,424 | 0 | 1,392 |

The outputs distinguish three policies. PBR compares combined alpha to the supplied cutoff. Classic requires texture alpha at the cutoff and combined coverage at least 0.88. Fullbright retains the coverage threshold while ignoring vertex alpha. Applying the PBR result to the classic draws would change 397,290 samples. The result qualifies only this fragment-stage input domain. It leaves geometry, indexed texture selection, blend shadows, lighting, post and whole-frame comparison open.

Run these checks at the checkout root. The mask test needs the pinned tag. The [room analysis](proof/room_overflow.py) uses a local C++17 compiler (`g++`) and NumPy. Without a folder it runs synthetic controls. With the private folder it checks the saved anonymous measurements. Neither command starts a viewer.

```powershell
python -B experiments/llrender/proof/shadow_mask_test.py
python -B experiments/llrender/proof/sheet_geometry_test.py
python -B experiments/llrender/proof/room_overflow.py reports/llrender/observations/20261218-183044-room
```

The baseline point proof now imports the shared projection and query layout. Its GLSL and SPIR-V stage hashes, command buffers, depth and visibility outputs and both camera sweeps reproduced the original hashes. The [run record](evidence/result.json) and [receiver record](evidence/receiver.json) retain the original timing series with separate source digests for the rerun.

## Future paired capture

[parity.py](proof/parity.py) accepts two capture directories. Each contains `manifest.json` and tightly packed, straight-alpha, top-left RGBA8 `image.rgba`. Run `python -B proof/parity.py path/to/reference path/to/candidate` from the experiment directory. Exit 0 means exact agreement, 1 means invalid input and 2 means a valid pair has differing pixels. It reports changed pixel count, maximum per-channel code differences and the first coordinate. This is a strict deterministic smoke check. It cannot authenticate provenance or replace linear HDR, temporal, policy and interaction checks.

| Manifest fields | Contract |
|---|---|
| `product`, `build`, `source`, `binary_sha256` | Reference requires Firestorm, the exact release tag and commit from [chapter 1](01-oracle.md). The reference binary digest must match the [Windows pin](evidence/firestorm-windows.json). Candidate requires Vulkanstorm, a build ID, another 40-hex commit and distinct binary digest. |
| `coloured_lamp_shadows`, `point_shadows` | Candidate must record the effective runtime values `false` and `"off"`. These are a JSON boolean and a string. The pinned Firestorm manifest may omit them. An enabled, unknown or missing candidate mode invalidates the pair even when the bytes match. Do not infer the modes from filenames or edit old evidence to force a pass. |
| `scene_sha256`, `settings_sha256`, `camera_sha256`, `time_tick`, `sample`, `seed` | Identical canonical input hashes and matching nonnegative integer tick, sample and seed. |
| `device`, `driver`, `surface`, `width`, `height`, `stage`, `components` | Identical. Positive integer dimensions. Components must be `sRGB8_RGB_A8_straight_top_left`. |
| `bytes_sha256` | Lowercase SHA-256 of that capture's raw bytes. All SHA-256 fields use 64 lowercase hex characters. |

The [first signed viewer observations](08-observations.md) use the compositor's RGB surface. Keep these records separate from pairs with proven scene, camera, tick and framebuffer identity.
