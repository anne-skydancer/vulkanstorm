<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 70 · Keeping stationary hair stable beside moving hair

[Pose-aware reconstruction](68-posed-reconstruction.md) · [GPU proof](proof/local_hair.py) · [Slang](shaders/local_hair.slang) · [Image metrics](evidence/local-hair.json) · [Whole-pass timings](evidence/local-hair-time.json)

**The stationary lock recovered its original stability while the neighbouring lock animated.** Its frame-to-frame error fell from 0.02719 with Chapter 68’s global history guard to 0.00262 with a local guard, matching the viewer control. The narrow moving strips and the boundary still showed more temporal error than the control. Keep the experiment out of the viewer until those regressions and the cost of computing conservative bounds are addressed.

## A local proof of stability

For each display, compare all transparent draws with the previous published set. The test checks layer identity, geometry, material values, pose bytes and transforms. Mark the 8 × 8 tiles touched by the **old and new** projected bounds of every changed draw. Include arrivals and departures. A missing bound vetoes local reuse. The fixture compares by list position, so reordering or insertion can veto extra tiles safely.

The geometry consists of long tilted strips spanning the viewport height. The test derives a conservative horizontal interval from strip centres, widths and tilt, adds a pixel of padding and expands it for motion. Under the two-joint shear the horizontal displacement is `t (2 y / height − 1)`. Its maximum magnitude inside the viewport is `abs(t)`. Rigid motion shifts the entire interval. This proof marks every tile row in each affected column. General meshes would need conservative two-dimensional bounds for both poses, including clipping and deformation.

The measurement shader uses the existing R8 mask to signal the history decision. The composite still distinguishes zero from nonzero.

* A dirty tile uses Chapter 68's normal three-slot checks. Failure to establish the previous contributors forces the current measurement. The test retains Chapter 68’s pose-aware reconstruction and partial-coverage correction.
* A clean tile requires exact equality of the current and previous sampled opaque depth at the pixel. Unequal depth writes a 0.875 tag to reject history. Equal depth writes 0.75 to read the same pixel without interpolation. The existing alpha, parallax, finite-value and neighbourhood checks remain active.
* An empty pixel remains empty. A complete current reconstruction can skip history as before. No extra geometry pass or compute dispatch is required.

The tile grid uses 32,400 bytes at 1920 × 1080. The proof saves an additional D24 depth image with `glCopyImageSubData`. Budgeting four bytes per stored depth gives about 7.94 MiB including the tiles, beyond Chapter 68’s 31.6 MiB of motion and coverage data. Reusing an existing matching prior depth would avoid this copy. The test uses a single opaque depth per pixel.

## Side-by-side exercise

Two neighbouring locks each contain ten translucent sheets of narrow strips. The left stays still. The right deforms under two moving joints. The same geometry drives sorted eight-sample RGBA32F and all stochastic variants. The sequence holds 24 frames, moves for 16 and holds for 16. Metrics use the last eight frames of each hold and all 16 moving frames. On average, 57.81% of tiles were marked during motion.

Step RMS measures changes in the linear RGB error relative to sorted rendering. Lower is better. The camera column uses M5 measurement and viewer history. The closed column always uses Chapter 68's strict three-slot guard. The global column permits ordinary history only if the entire scene is unchanged. The local column uses the tile and depth checks.

| Step RMS | Camera | Closed | Global | Local |
|---|---:|---:|---:|---:|
| Stationary lock beside moving lock | 0.00262 | 0.02719 | 0.02719 | **0.00262** |
| Moving lock | 0.02760 | 0.02820 | 0.02820 | 0.02820 |
| Boundary during motion | 0.01591 | 0.02160 | 0.02160 | 0.01784 |
| Whole image during motion | 0.02060 | 0.02689 | 0.02689 | 0.01987 |
| Whole image after stopping | 0.00285 | 0.02721 | 0.00290 | 0.00286 |

During motion the whole-image RGB RMSE was 0.01925 for the camera control, 0.01901 globally and 0.01443 locally. The moving lock’s RMSE fell from 0.02732 to 0.02001, yet its step RMS rose by 2.2%. The boundary's step RMS rose by 12.1%. A metric over the whole image alone would hide both regressions.

The 128 × 32 fixture reports all pixels plus three interior crops on rows 3–28. Columns 8–35 cover the stationary lock, 92–119 the moving one and 44–83 their boundary. The moving lock still exhausts the three slots and frequently receives no useful history. Its grain requires separate work.

## Changes and disocclusion

The controls use four full sheets plus a narrow fifth at 0.001 opacity. This makes changes difficult to detect with a total-opacity threshold and exhausts all three coverage slots. Each check inspects the actual history rejection channel and verifies that rejected output exactly matches the current measurement.

* With all contributors stationary, all 4,096 pixels retained history. Arrival, departure, a texture-phase edit or a replacement ID each vetoed 512 pixels in eight affected tiles. Moving the strip 24 pixels vetoed 1,024 pixels in the two disjoint regions while the intervening tiles retained history.
* A deliberately broken departure test supplied only current bounds. All 256 pixels under the missing strip retained stale history. Including its old bounds reduced that count to zero.
* Moving an opaque edge from column 65 to 82 exposed 544 pixels. Each rejected the old measurement. Another 1,472 remained empty behind the occluder. The boundary fell within a tile and the unaffected pixels in that tile retained history. A depth-only change behind the strips also vetoed all 2,016 changed pixels, even though the layer opacities were unchanged.
* Unbounded geometry or explicit invalidation denied local reuse across the entire image. These tests exercise the dense path. In a sparse scene Chapter 68's ordinary guard still decides whether motion-based reuse is safe.

## Timing and limitations

OpenGL 4.6 on an NVIDIA RTX 5070 Ti, driver 621.47. Twenty sheets of 160 narrow quads each at 1920 × 1080, eight samples. The locks are centred at one quarter and three quarters of the screen width. The moving lock dirtied 59.38% of the tiles on average. A single GPU elapsed query encloses the transparency sequence, including the tile upload and previous-depth copy in the local variant. Mode order rotates across 12 warm-up and 36 measured frames.

| GPU milliseconds | Camera | Global | Local |
|---|---:|---:|---:|
| Median | 6.255 | 6.200 | 5.814 |
| 95th percentile | 7.554 | 7.149 | 7.551 |

The camera and local 95th percentiles are nearly equal. CPU work to identify changed draws, compute bounds, prepare skin palettes and publish geometry is outside the timer. These results establish neither a viewer speedup nor production memory usage. The setup is synthetic and uses no captured avatar assets.

A live implementation would need stable identities and revisions covering alpha textures, texture residency, UV animation, shading and lighting changes, palette updates, visibility, sample pattern and camera state. Unknown inputs must veto the shortcut. Before integration, measure those changes and conservative bounds in a real draw list. Compare moving and boundary pixels separately and examine whether narrower bounds or a better estimator for dense moving surfaces removes the remaining step error.

Run from the repository root with the Chapter 68 Python, Slang, validation tools and OpenGL setup.

~~~powershell
python -B experiments/llrender/proof/local_hair.py
python -B experiments/llrender/proof/local_hair.py --time
~~~

Add `--record` to the respective command to regenerate its evidence. The new Slang entry point produces GLSL 460 and SPIR-V validated by glslang and spirv-val. OpenGL executes the GLSL. The harness compiles the resolve variant in memory without editing viewer code, fixed shaders or the earlier experiments.
