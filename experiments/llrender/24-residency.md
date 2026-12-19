<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 24 · Shadow storage and the 1.63 FPS run

Launch **`build-vc180-m1/newview/RelWithDebInfo/vulkanstorm-resident.exe`** directly. Keep the filename. This experiment runs when Stochastic shadows and projector detail are active. It uses the grid viewer's unchanged receiver, simplified current-pose casters, full avatar receivers, 512×512 virtual interiors, eight coverage samples and four filtered reads. No launcher or changes to the saved graphics preset are required for an existing grid session with those options. The previous grid and proxy binaries stay separate.

**Status** — The grid viewer failed the live frame budget. The resident build passed isolated startup and synthetic storage checks. Its effect on frame time and the remaining visual defects is unknown.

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

For the next live observation, start stationary after loading at the venue. Compare frame times and the affected GPU intervals with similar point counts and slab occupancy. Each 64-update `ResidentPagesV1` line reports end-of-block slabs, committed bytes and raw NVIDIA availability and eviction counters where exposed. A value of −1 denotes an unavailable reading. Use counter deltas only within a continuous run. These counters can include other allocations. If the collapse persists, stop the movement test and isolate directional texture reads and waits. Only after pacing recovers should an ordinary walk check the full wearer, fitted attachments, ground contact, seams and cones. The moving target is at least 25 FPS, ideally 30–35 FPS. No repeated route is required.
