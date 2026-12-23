<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Bringing the llrender viewer into release

## Acceptance reference

The visual reference is **1.0.1.82579 Resident**, explicitly recorded in
[chapter 24](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3/experiments/llrender/24-residency.md)
and [chapter 25](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3/experiments/llrender/25-world.md).
The staged reference executable matches SHA-256
`dbceb722d77c3f01cad31150801dea25d7659677b163f14f21189a5cb01a5c1e`.
The 256 shader assets match the [startup record](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3/experiments/llrender/evidence/resident-startup.json).
The four pinned source files match `e8089c8df3f`. A version number alone
cannot select the renderer. The original executable name gates the resident path.

## Later implementation work

The later source for the device and geometry work is [the last M5 viewer](https://github.com/anne-skydancer/vulkanstorm/tree/4d99fb833b3ab2ea650d91d5649fe18e08e54387).
The release comparison starts at `7f325e29193`, with the viewer from #709.
The 77 commits from `0fae08008da8` to `4d99fb833b3` changed 899 experiment paths,
169 paths under `indra` and one standalone test path. These counts describe the
search area. Runtime selection and the images determine which results transfer.

## Which shadow renderer was running?

The final viewer selected M5 by executable name in
[`m5_display.cpp`](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3/indra/newview/render_extract/m5_display.cpp).
On that build [`llproxy::enabled()`](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3/indra/newview/llprojectorshadows.cpp#L72-L80)
accepts M5. The earlier [composite pass](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3/indra/newview/llcompositepass.h#L454-L462)
requires [a different executable](https://github.com/anne-skydancer/vulkanstorm/blob/4d99fb833b3/indra/newview/llshadowdemandmode.h).
Copying both sets of files would bring back a second way to process detailed avatar geometry.
The release viewer selects the moving layer through device, shader and lamp readiness.
It needs no launcher, executable alias or experiment setting.

| Original work | Live destination in this integration |
| --- | --- |
| M1 observations, full-avatar tests, floor precision, Firestorm comparisons | Keep the capture harness and recorded scene data on the experiment branch. Keep separate view and projection transforms in the production Slang routes. Use full-body and ground images to check both kinds of occlusion. |
| Fixed room depth, lamp grids, backing pages and reuse | `llprojectorshadows.cpp`, `llprojectorgrid.h`, `llpointshadowcache.h` and `llshadowpagetable.h` retain the production sparse and dense backing, complete generations, guard texels and wide projector grids. Point edits now compete with projectors in one frame ledger. |
| Posed caster separation and own-avatar service | `llshadowownership.h`, `llshadowdirtyfeed.cpp`, `llproxygeometry.h`, `llproxyskin.h` and `llproxypass.h` separate fixed objects from current poses, including rigid children of worn linksets. The joint decoder now agrees with visible skinning at the palette limit. The current pose is prepared once per display across lamps. |
| Earlier demand mode, full rigged range copies, per-owner time slices and capture meters | The M5 selection bypassed this path. Preserve the current simplified caster, self-shadowing, whole-body baked visibility and worn alpha masks. Use 512 by 512 faces, eight coverage samples and four filtered reads. No second detailed rigged pass. |
| Receiver-relative transmission, packet submission and seams | Retain the later four-layer lamp transmission with solid-depth fallback, clipped projector lens and packet paths. Keep directional filters separate from local lamps. The older single-depth filter cannot order several sheets relative to a receiver. |
| Clustered lighting and context admission | `llgeometrydevice.cpp` checks WGL and SDL display surfaces. `llslangcluster.cpp` and `slang/cluster` restore the fenced point-light batch. Direct lighting serves shadowed lamps, projectors, overflow, busy slots and unsupported views. |
| Live display, solid sun, main G-buffer and ordered alpha | Production `llgeometrydevice`, `llgeometryarena`, `llgeometrygl`, `llgeometrypalette`, `llgeometrydraw`, `llsurfacebindings` and draw pools handle upload, draw range, indirect submission, textures, material and pose state. Keep the existing current-pose fallback, order refresh, frame pins and upload budgets. |
| Mesh and material records, first reveal, late glTF, tangent repair and stream delivery | Keep production face publication, `llfetchedgltfmaterial`, `llvolume`, `llfirstmesh`, wearer readiness and the streaming changes. The observer, record comparison and stall probes in `render_extract` are development tools. The offline object-space mesh store was never the producer of all M5 draws. |
| Stochastic alpha, surface motion, clouds and daylight | Keep live motion and history rejection, including empty intervals and skipped rays. Restore M5 cloud coverage, density and the direct and diffuse channels of the cloud map in Slang. Frozen GLSL inputs under `scripts/tests/fixtures/llrender-m5` are comparison subjects only. |

## Frame and image guarantees under test

* Pose-only movement must leave fixed room tiles alone. An ambiguous change,
  edit, detach or reparent must still invalidate the affected fixed footprint.
* A visible point light with no matching base needs a complete current cube
  before lighting. Charge these first fills and pose repairs before choosing
  optional updates. They can exceed the nominal 1 ms slice. The budget limits
  deferrable work, and cannot guarantee a 1 ms bound on arrival. Ordinary
  edits retain the last complete generation until service.
* A busy lighting ring must fall back without waiting or drawing a light twice.
  Restore the caller's indexed buffer ranges and generic bindings on exit.
* Cloud cover still shades direct sunlight. Removing attenuation was a diagnostic
  control only. With it disabled the washed-out noon silhouette returned on the
  release comparison. With it enabled the port restores the silhouette in both
  scenes. The original viewer also inherited an earlier physical sky model that
  predates the 77 commits. Whole-scene colour and exposure still differ.

## Evidence and limits

The M5 and #709 runs below are engineering controls. Neither is the owner-approved
Resident baseline. The M5 columns cannot establish acceptance against 82579.

Windows GL 4.6 checks include dense and sparse lifetime, six faces, worn masks,
tint overflow, lens clipping, lamp packets, clustered fences and GL state,
directional silhouettes and 600 simulated idle displays. The air comparison
matched 124 raster pairs across 3,967,380 pixels. The two lamp packet runs
matched scalar output across 2,949,120 pixels each. The 303 generated viewer
artifacts passed the Slang build check. Windows and Ubuntu under WSL ran
the renderer logic tests. All five modified translation units compiled with
the Ubuntu viewer's GCC 15 flags. Mesa llvmpipe 4.6 in WSL passed the SDL
device and compatibility checks, dense six-face, worn and packet tests and
the same 124 air comparisons. This driver does not expose sparse backing.

The original clustered decoder raised sampled roughness to 0.04 before the
BRDF applied its own 8/255 floor. At zero roughness one tilted metallic
surface read 0.078369 instead of the direct path's 0.029679. After removing
the early clamp, `scripts/tests/cluster_fence.py` matched all 24 cases
against the direct BRDF within 0.00000048 on NVIDIA and exactly on Mesa.

The staged Windows Release viewer reached the world in both a build scene and
a populated city. The comparison used five noon views per scene per viewer,
with the earlier M5 executable and #709 as separate controls. The original
and port profiling builds ran in separate standing visits on an RTX 5070 Ti.

| Viewer | Frames | Mean ms | Median ms | p95 ms | Maximum ms | FPS from mean |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| M5 at `4d99fb833b3` | 305 | 45.06 | 44.37 | 55.58 | 71.44 | 22.20 |
| Port at `e9af3fb6d33` | 312 | 45.10 | 44.53 | 54.57 | 61.86 | 22.17 |

On the port, the GPU render zone averaged 42.99 ms. Sun shadow generation
averaged 19.52 ms including 14.53 ms in shadow alpha. Clustered lighting
averaged 0.10 ms. Nested zones overlap. Population and light sets vary across
visits. This comparison supports no speedup claim. An earlier loading sample
at `e33a0f57ac3` averaged 106.06 ms (9.43 FPS) across 123 frames. It does
not isolate first-fill cost or measure the final build while moving.

The owner rejected the first candidate's image and performance. The polished
material correction covers a particular routing difference and does not
supersede that result. Keep the visual gate open. Sustained movement,
crowded-room targets, native Linux and other drivers remain qualification work.
The [original charter](renderer-charter-status.md)
extends beyond what was live in the source viewer, including universal
object-space submission, a combined memory ceiling and final fallback removal.
Neither of the closed mesh-store prototypes is part of this port.
