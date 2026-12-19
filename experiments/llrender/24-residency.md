<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 24 · Shadow storage and the 1.63 FPS run

Launch **`build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-resident.exe`** directly. Keep the filename. This experiment runs when Stochastic shadows and projector detail are active. It uses the grid viewer's unchanged receiver, simplified current-pose casters, full avatar receivers, 512×512 virtual interiors, eight coverage samples and four filtered reads. No launcher or changes to the saved graphics preset are required for an existing grid session with those options. The previous grid and proxy binaries stay separate.

**Status** — The resident build passed isolated startup and synthetic storage checks. The [resident visit](#resident-visit) did not reproduce the grid viewer's 457 ms sun lighting pass. The owner accepted this visual quality at Monarch’s as the baseline for continuing the [renderer redesign](25-world.md) and reported about 20 FPS. The frame budget still fails. Preserve the staged executable and fixed shaders for visual comparisons. Individual artifact checks remain separate.

## Where the frame went

The viewer log fell from 23.4 to 12.3 to 1.7 FPS by 10:58:11 UTC, before either recorder started. The [Tracy analysis](evidence/grid-profile.json) gives 129 complete frame timer intervals averaging 614.42 ms, with a 595.39 ms median and a 1,406.00 ms p95. None met 40 ms. The GPU analysis joins displays separately and requires both CPU and GPU scope containment. The run at home later showed 45.3, 67.5 and 65.1 FPS in the same process under a much lighter workload.

| Disjoint GPU time per matched display | Earlier proxy, 1,168 displays | Grid, 128 displays |
|---|---:|---:|
| Main sun lighting including SSAO | 0.977 ms | 457.209 ms |
| Main atmospherics | 0.414 ms | 45.335 ms |
| Main stochastic alpha accumulation | 2.980 ms | 62.711 ms |
| Cube sun lighting and atmospherics | 0.028 ms | 5.739 ms |
| All other work | 59.809 ms | 35.080 ms |
| Total | 64.207 ms | 606.074 ms |

These were different visits. The main sun lighting minimum was 448.77 ms across the entire matched population. Its median CPU submission bracket was 0.008 ms. Cube sun lighting also had spikes without SSAO. The shared directional shadow inputs merit inspection. GPU timestamps include waits and cannot identify which allocation, texture lookup or driver decision caused a delay.

The last row of work includes 0.639 ms for 7.41 fixed local shadow draws per display, 7.917 ms for other shadow draws and 2.604 ms for proxy depth and coverage. These are separate from computing the sun's lighting on the screen. The large CPU times around local lights and upload may include back pressure. Do not add them to the GPU row.

The [two complete counter blocks](evidence/grid-memory.json) cover 128 updates. They report 118,200 requested faces, zero missing faces, 16,512 complete point cubes, zero stale or missed publications and zero detailed rigged submissions. The wearer contributed 42,803 fitted triangles per update on average. These blocks and the frame timestamps have different boundaries. Whole-avatar coverage, including the back, still needs a moving visual test. The local recording contains only 160 frames in about 95 seconds with part of the view covered by timers. It cannot resolve temporal continuity.

## What changed

A 512×512 face with 16 texels of guard on each side fits in a 544×544 cell. Sixteen cells form a 2,176×2,176 slab. The old detailed avatar pass needed a fixed copy (S) to restore the lamp image (L) after each overlay. Proxy coverage already has its own scratch storage. The new path draws fixed depth and tint directly into L outside the dense square. It neither commits nor copies the corresponding S pages. The dense repacker retains both pairs. Placement, lifetime, group admission and capacity are unchanged.

| Fully committed payload | Grid | Resident |
|---|---:|---:|
| Dense 8,192² square alone | 1,536 MiB | 1,536 MiB |
| Per extra slab | 108.375 MiB | 54.1875 MiB |
| Square plus 59 slabs, peak in both trace blocks | 7,930.125 MiB | 4,733.0625 MiB |
| Square plus all 61 slabs, 976 addresses | 8,146.875 MiB | 4,841.4375 MiB |

D32F and RGBA16 cost 4 and 8 bytes per pixel respectively. Exact accounting tracks each successfully mapped plane, including failed rollbacks. A slab with any failed release remains quarantined until teardown. Logical capacity deliberately retains the original two-pair budget calculation. The saved bytes stay available to the rest of the viewer.

Four Windows process samples during the slow interval showed about 13,340–13,346 MiB dedicated, 1,974 MiB shared and 16,077–16,093 MiB committed. The 3,197.0625 MiB difference above is a shadow payload saving at equal occupancy. Streaming can consume freed memory. Driver overhead and actual physical placement remain unknown. A block peaking at 61 slabs coexisted with 23.4 FPS earlier in the session. Slab count alone cannot explain the collapse.

The optional detailed replay previously called a draw disabled by proxy admission. This could have compared the fixed map to itself. Proxy mode now explicitly skips the unavailable comparison, leaves the whole-avatar geometry capture intact and logs the limitation. This replay was off during the ordinary grid profile.

## Checks and next observation

* The [native allocator test](proof/shadow_backing_test.cpp) checks identical addresses, six-face groups, all 976 slots, exact bytes, failure rollback, quarantine and release. It passed under GCC and MSVC.
* The [GL test](proof/sparse_direct_test.cpp) checks D32F and RGBA16 and two existing filtered viewer lookups at two receiver depths. [RTX 5070 Ti results](evidence/sparse-direct.json) show zero differences across 7,759,872 comparisons including 878,592 guard texels. The direct path removed all 14 paired slab copies. The small synthetic scene exercises neighbors, repacking, release and reuse. It does not cover every material, the whole filter or temporal behavior.
* The [signed-out receipt](evidence/resident-startup.json) pins the staged shader inventory and both binaries. A clean first launch under GPU load selected Class3 and bypassed the lamp path. The fixture therefore uses an isolated hardware bootstrap, selects method 2 and detail 2 only in a new scratch profile, checks cold and warm starts and runs a separate Legacy control. No saved user settings are changed.
* The [reader](proof/grid_profile.py) accepts two private export directories prepared as in [the previous reader](proof/proxy_profile.py). Recording the checked evidence requires the original trace hashes. The local video, raw traces, scene and account data stay out of version control.

Reproduction from the repository root with the existing configured Windows build and toolchain uses the following commands.

```powershell
$env:TMP = $env:TEMP = (Resolve-Path .fixture-tmp/m01).Path
$proof = 'experiments/llrender/proof'
$props = (Resolve-Path "$proof/resident.targets").Path
cmake --build build-vc180-m1 --config RelWithDebInfo --target vulkanstorm-bin --parallel 1 -- /nodeReuse:false /p:BuildProjectReferences=false "/p:ForceImportBeforeCppTargets=$props"
g++ -std=c++20 -O2 -Wall -Wextra -Werror "$proof/shadow_backing_test.cpp" -o "$env:TEMP/backing-check.exe"
& "$env:TEMP/backing-check.exe"
python -B "$proof/grid_profile.py" --test
python -B "$proof/proxy_admission.py" --test
python -B "$proof/sparse_direct_test.py" --verify
python -B "$proof/resident_startup.py" --prelogin
```

Each 64-update `ResidentPagesV1` line reports end-of-block slabs, committed bytes and raw NVIDIA availability and eviction counters where exposed. A value of −1 denotes an unavailable reading. Use counter deltas only within a continuous run. These counters can include other allocations.

## Resident visit

The [reader](proof/resident_profile.py) reproduced the [anonymous measurements](evidence/resident-profile.json) from a 35-second Tracy capture on 19 December and a later interval in the same process. Startup initially logged the Legacy bypass. All three grid receiver programs, the 512×512 proxy with eight samples and four reads, and direct backing became active at 11:18:31 UTC, over a minute before Tracy. The earlier Legacy interval is excluded.

Tracy supplied 546 complete frame timer intervals averaging **62.81 ms (15.92 FPS)**. Median was 61.18 ms, p95 was 83.81 ms and the best was 41.34 ms. Zero met 40 ms. Independently, 546 of 547 displays matched complete GPU frames. The main sun lighting pass averaged **0.958 ms** with p95 of 1.025 ms. Atmospherics averaged 0.691 ms. The Windows process commitment ranged from 13,815 to 13,967 MiB. The room and views differed from the grid visit, so this cannot establish the cause of the earlier slowdown.

| Disjoint GPU work across the matched displays | Mean ms |
|---|---:|
| Stochastic transparency, all three stages | 15.456 |
| Local lights and projectors excluding proxy raster | 11.516 |
| Other shadow draws, including directional | 10.514 |
| Fixed local shadow draws | 7.815 |
| Other work outside lighting, shadow draws and deferred geometry | 5.630 |
| Other lighting | 4.408 |
| Deferred geometry | 3.778 |
| Proxy depth and coverage | 3.747 |
| Total | 62.864 |

The three transparency scopes consume 3.339, 2.845 and 9.272 ms for total alpha, depth and accumulation. The proxy CPU scopes measured 6.399 ms for pose and upload and 8.079 ms for lamp submission. Upload alone was 0.423 ms. Saving and setting GL state accounted for 3.130 ms across about 128 nonempty publications per display. These timings overlap GPU work. The light scopes include all views. The 285.8 CPU lamp visits per display include empty visits.

### Same storage, different demand

For each counter type the reader requires both block boundaries within the interval. It excludes the first report per type and the trace save time. The later interval has only viewer counters. Its four consecutive ten-second FPS reports were 27.8, 28.1, 30.2 and 27.9. They cannot establish a minimum moving FPS.

| Counter per update unless specified | During trace | Later interval |
|---|---:|---:|
| Complete proxy updates | 448 | 1,024 |
| Complete coverage updates | 448 | 1,088 |
| Slabs at block boundaries | 57 | 57 |
| Shadow payload in MiB | 4,624.69 | 4,624.69 |
| Point cubes | 120.23 | 120.06 |
| Wide projector fixed draws | 31.63 | 31.28 |
| Nonempty proxy lamp publications across views | 129.30 | 48.15 |
| Proxy faces | 302.12 | 129.50 |
| Faces including the wearer | 6.77 | 24.39 |
| CPU proxy draw time in ms | 8.03 | 4.17 |

Both intervals had zero missing faces, incomplete point cubes or proxy misses across 1,338,110 requested face updates. Detailed local rigged work stayed off. The wearer participated in more faces during the faster stretch. The saved log cannot identify which view consumed a publication or prove per-pixel correctness. No new video was collected.

Wide projectors accounted for 14,172 of 14,672 fixed draws during the complete trace blocks. Lamp changes accounted for 12,576 draws across all types. These counts overlap. A changed light can require new depth for stationary furniture. The roughly 30 consecutive-frame redraws per update persisted during the faster interval.

### Implications for the redesign

Moving from 62.8 to 40 ms needs about 22.8 ms of frame-time savings. Eliminating the 3.75 ms proxy raster alone would leave most of this gap. Next, measure per-view lamp demand and retain the current pose once per display. Group the work for lights with visible receivers and audit how many face submissions repeat for the same pose and projection. Test the grouped route against the current per-light output before changing scheduling. Keep the transparency passes in the budget. Examine wide lamp transform changes independently before allowing reuse. The remaining visual checks cover the whole wearer, attachments, ground contact, seams and cones during ordinary movement.
