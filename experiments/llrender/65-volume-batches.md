<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 65 · Volume arenas and ordered indirect draws

Run **`build-vc180-m1/newview/M5Batches/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. [M5Shared](62-shared-publication.md) remains the separately staged control.

## Publish into the final buffer

[Volume construction](../../indra/newview/llvovolume.cpp) requests storage for a new group when both sizes are known. The [publisher](../../indra/llrender/llvertexbuffer.cpp) keeps the CPU arrays, dirty regions and rigged-mesh verification local. On the active M5 window thread a [page](gl46/geometry_arena.h) supplies one immutable vertex buffer and one immutable index buffer for multiple volumes of the same layout. Other clients and rejected allocations keep their original path. This includes the separate host machinery for dynamic proxy outputs and the M5 pose ring.

A simple concatenation would put each volume's normal and UV planes at different strides relative to its positions. Instead, the GPU holds one plane per attribute across the entire page. Each plane starts at the offset calculated for the page capacity. Every volume has one base vertex valid for all planes, including the texture index alias in position.w. Uploads intersect the requested local byte range with each plane and skip alignment padding. A direct upload can leave the CPU mirror stale, so the uploader never fills holes between dirty ranges. The shared index offset is stored in bytes. Scalar GL draws use bytes and the indirect commands use elements. Base vertex and index offset are applied once. No arena-to-arena copy is required.

* Both suballocations must fit before publication. Power-of-two ranges split and coalesce independently. A page starts at 32,768 vertices and 512 KiB of indices. The allocator limits total residency to half of the 1 GiB device budget and at most 192 page pairs. It can evict an empty page under pressure. The viewer's vertex memory estimate includes page residency.
* Returning a volume retires the pair together, including references from host draws. Up to 4,096 completed releases are drained per display without a wait. The host can still allocate a standalone buffer if capacity is unavailable. A release cannot be recycled using a different device epoch. Late host destructors release only the CPU storage, and late uploads cannot write through a deleted GL name.
* Content revisions belong to an individual publication. A second volume using the same two names may have an older revision. The alpha device tracks revision by allocation token and caches one VAO per page and required attribute mask. Eviction removes device VAOs and detaches matching host references. Individual VAO hits count logical uses of the same layout. Rebinding a cached VAO and rebinding the source buffer planes are different operations.

## Where a batch may end

The [transparent loop](../../indra/newview/lldrawpoolalpha.cpp) inspects consecutive entries in the current group after the first entry's state is bound. [Compatibility checks](../../indra/newview/render_extract/m5_alpha.cpp) require a shared page, index type, model matrix, shader family, material values, sidedness, blend state, texture units including holes, avatar and skin, and polygon offset rank. Depth additionally requires the exact 32-bit seed. Animated texture matrices, glow redraws, residual blends, particles and private wearer replay do not join runs. Every member is recorded in its original phase and order. The run is flushed before the caller can change state. Distinct indices remain distinct commands so primitive numbering restarts.

[Untextured solids](../../indra/newview/lldrawpool.cpp) use the existing render-map order and respect earlier sun claims. Only compatible unrigged volumes with a shared page and model matrix can cross source boundaries. The [coherent command ring](gl46/alpha_indirect.h) has three 16,384-command slices (960 KiB). Runs are limited to 32 alpha or 64 untextured commands. Each command has one instance. The batch-local base instance does not change current shader behavior. No GPU compute dispatch is required. The previous indirect binding and VAO must be restored. Pressure falls back to ordered direct draws before any indirect issue.

## Qualification

The [WGL page tests](proof/geometry_arena_test.cpp) include 537 fragmented allocations, stale releases, partial updates, pressure, aliasing and 256 pixel comparisons. The [real vertex upload fixture](proof/vertex_upload.cpp) extracts the viewer methods and checks byte coverage, neighboring slices, stale mirror holes, wrong and absent epochs, both index widths and 192 pixels. The [indirect test](proof/alpha_indirect_test.cpp) compares 256 pixels, including primitive IDs, nonzero base vertices, base instances, large first indices, wrapping and busy slots. The [combined alpha test](proof/alpha_owned_test.cpp) draws two independently revised volumes with one pair of names, checks all 64 pixels and rejects indices outside the second local range.

## Live validation

The [Windows viewer receipt](evidence/m5-batches-viewer.json) pins the staged executable, inputs and runtime. All 24,571 runtime files match M5Shared. Cold and cached starts, Legacy bypass, record probes, resize and shutdown passed. Two of the three signed-out screenshots differed by 50 caret pixels, the third by zero. The existing stochastic suite passed all 88 cases. Depth history matched the Slang controls. Cloud masks matched for 2,484 synthetic frames. No production shader changed.

[London City](evidence/m5-batches-city.json) had 2,205 accepted world frames. All 2,894,019 ordinary alpha draws were issued. There were no rejected frames, geometry declines, stale revisions or sampled binding differences. Of those draws, 2,536,776 used arena storage and 2,524,503 had a nonzero base vertex or index relocation. The session included 2,535 blended PBR draws, 240,363 with UV animation and 153,393 nonzero local index offsets. Only three sun cascades had covered samples. The 16 covered depth comparisons agreed. This is supplemental evidence, separate from the complete world gate.

| London City submission | Logical commands in successful multi-draws | Physical multi-draw calls | Commands beyond the first in each call |
|---|---:|---:|---:|
| Transparent | 255,020 | 68,368 | 186,652 |
| Untextured solids | 3,165,107 | 1,129,089 | 2,036,018 |
| Combined | 3,420,127 | 1,197,457 | 2,222,670 |

All 68,368 alpha groups crossed volume boundaries. Only 8.8% of ordinary alpha commands joined a multi-draw. Other commands can still reuse the cached layout. The alpha backend rebound its source planes 325,777 times (11.26% of logical draws). The previous [M5Shared London run](evidence/m5-shared-city.json) rebound them 4,116,730 times in 4,354,077 draws (94.55%). The two sessions differ in population, rigged draw mix and streaming. These counts describe the submission path, not a controlled performance comparison. The older untextured path already used multi-draw within one vertex buffer. The last column therefore does not measure savings over the previous executable.

The London run reached 192 resident page pairs and a peak 452 MiB of page storage. Of 141,770 requests, 115,273 used pages and 26,497 went to standalone storage (18.7%). Reuse of a previously retired base vertex occurred 91,716 times. Every admitted lease retired, with zero allocator errors. The command ring was never busy. It filled on 189 attempted runs, 30 of them transparent. Ordered direct submission carried that work. Profile occupancy by layout and demand for the largest meshes before changing these budgets.

### Timing and scope

The [earlier](evidence/m5-batches-city-profile.json) and [later](evidence/m5-batches-city-late-profile.json) 14-second Tracy samples came from the same process. The later workload had much less rigged alpha geometry. Between accepted frames 300 and 600 the log counted 239,760 rigged draws over all three phases. Between frames 1,500 and 1,800 it counted 8,100. No conclusion about remote avatar visibility follows from those counts alone.

| Stationary London sample | Complete GPU sequences | Mean frame / p95 (ms) | FPS from mean frame | Mean outer stochastic GPU / p95 (ms) |
|---|---:|---:|---:|---:|
| Earlier | 176 | 77.93 / 150.94 | 12.83 | 4.01 / 8.80 |
| Later | 333 | 42.14 / 51.60 | 23.73 | 3.18 / 3.50 |

CPU frame time includes waits. The GPU sum includes each outer stochastic scope once. These samples do not establish the crowded moving-avatar floor, an FPS gain or pixel parity in the venue. The [temporal reconstruction proof](66-temporal-reconstruction.md) runs separately. The viewer keeps the existing temporal resolve, 512 × 512 shadows, eight samples, four reads and avatar self-shadowing.

The [home run](evidence/m5-batches-world.json) passed the complete gate. All 250 covered directional comparisons across the four cascades had zero differing pixels. All 557,742 transparent commands in 19,097 accepted frames used page storage. Eight layout bindings sufficed. This exposed an outdated validator assumption that every session must clear at least one transient layout. The [updated check](proof/shared_handoff.py) permits zero clears only if every draw uses pages, the sampled buffers are immutable, each layout was bound once and there were no standalone releases. Five new negative controls cover this condition. The [wearer checks](evidence/m5-batches-appearance-world.json) record the configured proxy path.

The home run combined 218,472 transparent commands into 109,236 groups and 654,074 untextured commands into 143,567 groups. There were 6,970 attempts while the selected command slice was still busy, including 2,700 transparent runs. Those took the ordered direct path. There were no capacity declines. All 12,576 leases retired. Both sessions closed normally. Each confirmed 96 sampled matching immutable buffer pairs, zero geometry mismatches and zero shared-path declines. Neither exercised 32-bit indices in-world.

The [home Tracy sample](evidence/m5-batches-profile.json) measured 2,261 complete GPU sequences. The CPU frame mean / p95 was 6.21 / 7.46 ms and stochastic GPU mean / p95 was 1.01 / 1.28 ms. This light workload cannot qualify a crowded venue.

## Reproduction

In the configured Windows checkout run `python -B experiments/llrender/proof/m5_core.py --batches` with each of `stage`, `build`, `contracts`, `probe`, `shadow-modes`, `smoke` and `record`. [The log validator](proof/batch_handoff.py) checks counters with 19 negative controls. Use `--world <closed-log>` for the four-cascade gate or `--city <closed-log>` for additional material and batching coverage. The latter requires live multi-draw submission and reports the solid and transparent counts separately. Only aggregate counts and hashes are retained here. The private sessions and raw captures stay local.
