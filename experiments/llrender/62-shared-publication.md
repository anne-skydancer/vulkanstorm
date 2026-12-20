<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# 62 · Publish transparent geometry once

Run **`build-vc180-m1/newview/M5Shared/RelWithDebInfo/vulkanstorm-m5-lod.exe`** directly. [M5Owned](59-transparent-ownership.md) remains available as the previous control. The Windows RelWithDebInfo build includes CPU and GPU Tracy instrumentation.

M5 now draws ordinary stochastic transparency from the same vertex and index storage the viewer publishes. The old second mesh cache had a 128 MiB limit. It held 17,839,216 bytes at peak in the earlier run and copied 35,429,094 bytes over that run. Removing the cache eliminates those copies by construction. The old limit was never a measurement of memory saved. This change keeps the host CPU mirror, the three transparency passes, the pose ring and the current shaders.

## Ownership from allocation to reuse

1. The [display owner](../../indra/newview/render_extract/m5_display.cpp) installs a [thread-local allocator](../../indra/llrender/llmeshsupply.h) while its GL 4.6 window context is active. On misses in the [viewer pool](../../indra/llrender/llvertexbuffer.cpp), it supplies immutable storage allowing subdata updates. Direct state access leaves the host binding caches alone. The pool owns accounting, recycling and deletion. This covers other display-thread pool clients too. Pre-existing buffers remain usable. Other threads, inactive M5 and failed allocations retain the original route.
2. [The draw adapter](../../indra/newview/render_extract/m5_alpha.cpp) reads the published names, byte ranges, formats and revision directly. It validates the revision again before submission. The ordered records include that revision across opacity, stochastic depth and accumulation. An in-place upload changes the revision even when the names stay the same. A mapped or invalid source goes back to the host before issue. The host sets up its buffers on that path.
3. [The GL implementation](gl46/alpha_owned.h) keeps a VAO per format mask. It binds the original streams with a single vertex multi-bind plus an element binding, issues the indexed draw and restores the viewer VAO. It rejects a descriptor older than a known publication on either name. One display's coherent pose slice is reusable across draws when the actual packed joints agree. The three 2 MiB slices stay separate from the mesh pool.
4. Returning a name detaches referencing VAOs and tags the pool entry with the device epoch and last submission serial. Reuse skips outstanding entries without blocking or disturbing the pool's ageing order. The display publishes completed serials and drains its last receipt before shutdown. Same-context writes are ordered by GL. The borrowed descriptors do not authorize replay after a host mutation or a return to the pool.

## Two live sessions

Both logs contain one signed-in session and a normal shutdown. The [home run](evidence/m5-shared-world.json) passed the full existing gate, including 245 covered comparisons across all four sun cascades with zero differing depth pixels. The [appearance report](evidence/m5-shared-appearance-world.json) also checks the configured 512 × 512 proxy caster with eight samples and four reads. [London City](evidence/m5-shared-city.json) exercises more material and geometry paths. It is supplemental only. Thirteen covered comparisons had zero differing pixels there, but coverage mask 11 missed cascade 2. The full sun gate still requires mask 15.

| Count | Home | London City |
|---|---:|---:|
| Accepted frames | 15,045 | 1,883 |
| Commands per phase, summed across frames | 146,519 | 1,451,359 |
| Ordinary draws across three phases | 439,557 | 4,354,077 |
| Rigid / rigged draws | 45,114 / 394,443 | 2,178,432 / 2,175,645 |
| Blended PBR / animated texture draws | 0 / 0 | 12,882 / 120,096 |
| Nonzero index offsets | 0 | 266,130 |
| Draw declines / stale revisions | 0 / 0 | 0 / 0 |
| Driver checks with both buffers immutable and matching | 96 / 96 | 96 / 96 |
| Palette / material checks | 48 / 96 | 48 / 84 |
| Texture commands using viewer defaults / blocked | 0 / 0 | 9,924 / 0 |
| Allocations supplied across the pool | 4,930 | 35,558 |
| Cumulative bytes supplied across the pool | 154,169,536 | 1,336,881,760 |
| VAOs / source rebinds / direct hits | 6 / 424,519 / 15,038 | 15 / 4,116,730 / 237,347 |

No sampled binding differed. Texture defaults preserved the existing viewer response during streaming. Allocation bytes include all pool clients and cannot establish peak residency. The driver sample checks names, bindings and storage flags. It cannot certify every pixel. Neither run exercised 32-bit indices. [The WGL fixture](proof/alpha_owned_test.cpp) covers both widths, offsets, packed fields, same-name replacement, stale submission, palette mutation, ring pressure and wrap, wrong context and shutdown. It compared 384 rendered pixels over six draws. [The pool fixture](proof/mesh_supply_test.cpp) checks completion and reuse. [The log validator](proof/shared_handoff.py) includes 22 negative controls.

[Home Tracy](evidence/m5-shared-profile.json) captured 1,915 complete CPU frames and 1,914 ordered stochastic GPU sequences in 14 seconds. CPU frame mean / p95 was 7.344 / 10.671 ms. The GPU sum of outer stochastic scopes was 1.174 / 1.622 ms. One CPU frame lacked a complete stochastic sequence. The profile covers one stationary home workload. There is no matched before/after timing or crowd performance claim.

The next integration problem is binding frequency. In London City, 94.5% of the draws rebound the source. Measure compatible consecutive ranges, offsets, material changes and upload lifetimes before pooling long-lived streams into arenas. Preserve ordering, including sparse texture slots and the host's residual and glow paths. A single publication still permits separate draws. It does not batch them automatically.

## Reproduction and safeguards

Use `python -B experiments/llrender/proof/m5_core.py --shared` with each of `stage`, `build`, `contracts`, `probe`, `shadow-modes`, `smoke` and `record` in the configured Windows checkout. The [viewer receipt](evidence/m5-shared-viewer.json) pins inputs, executable and runtime, including cold and cached starts, Legacy and resize. Compare a closed instrumented session using `python -B experiments/llrender/proof/shared_handoff.py --world <log>`. Use `--city <log>` separately for extended alpha coverage. Only the former qualifies the complete world gate. Keep raw logs, video and profiler captures local.

The 24,571 staged runtime files match the prior control. Three signed-out comparisons differed only around the caret and embedded page. No production shader changed. The [stochastic suite](../../scripts/perf/test_alpha_stochastic.py) passed 88 cases. [Depth history](proof/alpha_history_edge.py) matched its Slang controls. [Cloud silhouettes](proof/cloud_edge.py) had zero mask errors over 2,484 frames. These tests do not settle the [glass and hair findings](64-glass-hair.md).

## Design references

[GPU Gems, chapter 28](https://developer.nvidia.com/gpugems/gpugems/part-v-performance-and-practicalities/chapter-28-graphics-pipeline-performance) motivates separating submission, vertex work and bandwidth measurements. The [third-edition companion to Real-Time Rendering](https://www.realtimerendering.com/index_rtr3.html) collects material on compositing and order-independent transparency. The fourth edition, §5.5, pp. 154–159, describes the storage implications of retaining individual fragments and the alternatives when memory is limited. [Wyman's survey](https://research.nvidia.com/sites/default/files/pubs/2016-06_Exploring-and-Expanding/hpg16_oitContinuum.pdf) places stochastic sampling among the bounded approaches.

These distinctions matter for the [opacity trial](63-opacity-atomics.md). A per-pixel linked list stores a sequence of fragments and needs a policy for overflow. Two atomic motion ranges occupy fixed storage independent of depth complexity. They tell the temporal filter how far contributing surfaces moved. They cannot reconstruct their order or establish which surface was visible last frame. Test identity and disocclusion separately before enabling a viewer path.
